#include "omega/content/model_member_source.h"
#include "omega/content/retail_level_table.h"

#include "omega/retail/ska_container_descriptor.h"
#include "omega/retail/skl_container_descriptor.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <initializer_list>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace
{
using omega::content::DiscoverModelMembers;
using omega::content::InspectMountedModels;
using omega::content::kMaximumModelMemberCandidates;
using omega::content::ModelMemberDiscoveryLimits;
using omega::content::ModelMemberErrorCode;
using omega::content::ModelMemberResult;
using omega::content::SkaMemberSummary;
using omega::content::SkasMemberSummary;
using omega::content::SkmMemberSummary;
using omega::content::SklMemberSummary;

static_assert(std::is_same_v<std::variant_alternative_t<0, omega::content::ModelMemberSummary>,
    SkmMemberSummary>);
static_assert(std::is_same_v<std::variant_alternative_t<1, omega::content::ModelMemberSummary>,
    SkaMemberSummary>);
static_assert(std::is_same_v<std::variant_alternative_t<2, omega::content::ModelMemberSummary>,
    SkasMemberSummary>);
static_assert(std::is_same_v<std::variant_alternative_t<3, omega::content::ModelMemberSummary>,
    SklMemberSummary>);

int failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

void WriteFile(const std::filesystem::path& path, const std::span<const std::byte> bytes)
{
    std::ofstream output(path, std::ios::binary);
    if (!bytes.empty())
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void WriteU8(std::vector<std::byte>& bytes, const std::size_t offset, const std::uint8_t value)
{
    bytes[offset] = static_cast<std::byte>(value);
}

[[nodiscard]] std::vector<std::byte> MakeValidSkm()
{
    constexpr std::uint8_t chunk_count = 2;
    constexpr std::size_t header_bytes = 16;
    constexpr std::size_t logical_bytes = header_bytes + 16 * (4 + 5);
    std::vector<std::byte> bytes(logical_bytes, std::byte{0});
    WriteU8(bytes, 0, chunk_count);
    WriteU8(bytes, 1, 3);
    WriteU8(bytes, 2, 4);
    WriteU8(bytes, 3, 1);
    WriteU8(bytes, 4, 5);
    WriteU8(bytes, 5, 2);
    return bytes;
}

void WriteU32(std::vector<std::byte>& bytes, const std::size_t offset, const std::uint32_t value)
{
    for (unsigned shift = 0; shift < 32; shift += 8)
        bytes[offset + shift / 8U] = static_cast<std::byte>((value >> shift) & 0xFFU);
}

[[nodiscard]] std::vector<std::byte> MakeValidSka()
{
    constexpr std::uint32_t word_0x04 = 1;
    constexpr std::uint32_t word_0x08 = 88;
    const std::size_t logical_bytes = 112U + 4ULL * word_0x08 * word_0x04;
    std::vector<std::byte> bytes(logical_bytes, std::byte{0});
    WriteU32(bytes, 0, 3);
    WriteU32(bytes, 4, word_0x04);
    WriteU32(bytes, 8, word_0x08);
    WriteU32(bytes, 16, 1);
    for (std::size_t offset = 112; offset < logical_bytes; ++offset)
        bytes[offset] = static_cast<std::byte>((offset * 29U + 7U) & 0xFFU);
    return bytes;
}

[[nodiscard]] std::vector<std::byte> MakeValidSkas()
{
    constexpr std::size_t nonblank_lines = 67;
    constexpr std::size_t blank_lines = 5;
    constexpr std::size_t logical_bytes = 5129;
    constexpr std::size_t padding_bytes = 3;
    constexpr std::size_t base_bytes = nonblank_lines * 5U + blank_lines * 2U;

    std::string logical;
    logical.reserve(logical_bytes);
    logical.append("K:V");
    logical.append(logical_bytes - base_bytes, 'X');
    logical.append("\r\n");
    for (std::size_t line = 1; line < nonblank_lines; ++line)
        logical.append("K:V\r\n");
    for (std::size_t line = 0; line < blank_lines; ++line)
        logical.append("\r\n");

    std::vector<std::byte> physical(logical.size() + padding_bytes, std::byte{0});
    for (std::size_t index = 0; index < logical.size(); ++index)
        physical[index] = static_cast<std::byte>(static_cast<unsigned char>(logical[index]));
    return physical;
}

[[nodiscard]] bool HasError(const ModelMemberResult& result, const ModelMemberErrorCode code)
{
    return !result.outcome && result.outcome.error().code == code;
}

// Owns synthetic fixture bytes; no borrowed storage or thread affinity. The fourth token only
// exercises the decoder's suffix grammar and assigns no reference semantics.
[[nodiscard]] std::vector<std::byte> MakeValidSkl(const std::string_view delimiter,
    const bool terminate_final_record = true, const std::size_t padding_bytes = 0)
{
    const std::vector<std::string_view> records{
        "A", "B", "C  ", "D.SKEL", "E", "", "   ", "F", "G", "H"};
    std::vector<std::byte> bytes;
    for (std::size_t index = 0; index < records.size(); ++index)
    {
        for (const char value : records[index])
            bytes.push_back(static_cast<std::byte>(static_cast<unsigned char>(value)));
        if (terminate_final_record || index + 1U < records.size())
        {
            for (const char value : delimiter)
                bytes.push_back(static_cast<std::byte>(static_cast<unsigned char>(value)));
        }
    }
    bytes.resize(bytes.size() + padding_bytes, std::byte{0});
    return bytes;
}

[[nodiscard]] bool HasDecodeError(
    const ModelMemberResult& result, const omega::asset::DecodeErrorCode code)
{
    return HasError(result, ModelMemberErrorCode::DecodeFailed) &&
           result.outcome.error().decode_failure.has_value() &&
           result.outcome.error().decode_failure->code == code;
}

[[nodiscard]] std::uint64_t BaseOutputBytes(const std::size_t candidates)
{
    return sizeof(std::vector<ModelMemberResult>) + candidates * sizeof(ModelMemberResult);
}

// Owns fixture bytes; called synchronously with borrowed member values. No retail payloads.
[[nodiscard]] std::vector<std::byte> MakeInventoryHog(
    const std::vector<std::pair<std::string, std::vector<std::byte>>>& members)
{
    const std::size_t names_offset = 0x14U + 4U * (members.size() + 1U);
    std::size_t data_offset = names_offset;
    for (const auto& member : members)
        data_offset += member.first.size() + 1U;
    std::vector<std::byte> bytes(data_offset, std::byte{0});
    WriteU32(bytes, 0, 0x4052673D);
    WriteU32(bytes, 4, static_cast<std::uint32_t>(members.size()));
    WriteU32(bytes, 8, 0x14);
    WriteU32(bytes, 12, static_cast<std::uint32_t>(names_offset));
    WriteU32(bytes, 16, static_cast<std::uint32_t>(data_offset));
    std::size_t name_cursor = names_offset;
    std::uint32_t payload_cursor = 0;
    for (std::size_t index = 0; index < members.size(); ++index)
    {
        WriteU32(bytes, 0x14U + 4U * index, payload_cursor);
        for (const char value : members[index].first)
            bytes[name_cursor++] = static_cast<std::byte>(static_cast<unsigned char>(value));
        ++name_cursor;
        payload_cursor += static_cast<std::uint32_t>(members[index].second.size());
    }
    WriteU32(bytes, 0x14U + 4U * members.size(), payload_cursor);
    for (const auto& member : members)
        bytes.insert(bytes.end(), member.second.begin(), member.second.end());
    return bytes;
}

// Uses the existing synthetic SKL grammar: ten through sixty CRLF records, with
// the fourth record a .SKEL marker. Names here are deliberately invented test data.
[[nodiscard]] std::vector<std::byte> MakeNameList(
    const std::vector<std::string_view>& records)
{
    std::vector<std::byte> bytes;
    for (const auto record : records)
    {
        for (const char value : record)
            bytes.push_back(static_cast<std::byte>(static_cast<unsigned char>(value)));
        bytes.push_back(std::byte{'\r'});
        bytes.push_back(std::byte{'\n'});
    }
    return bytes;
}

[[nodiscard]] std::vector<std::string_view> RepeatedNameRecords(
    const std::size_t count = 10)
{
    std::vector<std::string_view> records(count, "MATCH");
    records[3] = "MARKER.SKEL";
    return records;
}

void WriteNameScopes(const std::filesystem::path& root)
{
    std::filesystem::create_directories(root / "GAMEDATA" / "COMMON");
    WriteFile(root / "GAMEDATA" / "COMMON" / "INDEX.BIN", {});
    for (const auto code : omega::content::RetailLevelCodes())
    {
        const auto scope = root / "GAMEDATA" / code;
        std::filesystem::create_directories(scope);
        WriteFile(scope / "INDEX.BIN", {});
    }
}

void WriteNameLists(const std::filesystem::path& scope, const std::size_t count,
    const std::vector<std::string_view>& records)
{
    std::vector<std::pair<std::string, std::vector<std::byte>>> members;
    for (std::size_t index = 0; index < count; ++index)
        members.emplace_back("LIST" + std::to_string(index) + ".sKl", MakeNameList(records));
    WriteFile(scope / "LISTS.HOG", MakeInventoryHog(members));
}

void RunModelNameCoverageTests(const std::filesystem::path& root)
{
    using omega::content::InspectMountedModelNames;
    using omega::content::ModelNameError;
    const auto codes = omega::content::RetailLevelCodes();
    const auto common = std::filesystem::path("GAMEDATA") / "COMMON";
    const auto local = std::filesystem::path("GAMEDATA") / codes[0];
    const auto other = std::filesystem::path("GAMEDATA") / codes[1];
    const auto inspect = [](const std::filesystem::path& source,
                             const ModelMemberDiscoveryLimits limits = {}) {
        omega::vfs::VirtualFileSystem files;
        Check(files.MountDirectory(source).has_value(), "name coverage synthetic source mounts");
        files.Freeze();
        return InspectMountedModelNames(files, limits);
    };

    // Exact folded stems, duplicate occurrences, two sources of ambiguity, blanks,
    // marker exclusion and another level's isolation all have visible >=32 cohorts.
    const auto scoped = root / "NAME_SCOPED";
    WriteNameScopes(scoped);
    WriteNameLists(scoped / local, 32,
        {"lOcAl  ", "sHaReD", "DuP", "MARKER.SKEL", "BOTH", "OTHER", "LOC", "", "   ", "LOCAL"});
    WriteFile(scoped / local / "LOCAL.sKm", MakeValidSkm());
    WriteFile(scoped / local / "BOTH.SKM", MakeValidSkm());
    WriteFile(scoped / local / "DUP.SKM", MakeValidSkm());
    WriteFile(scoped / local / "MODELS.HOG", MakeInventoryHog({
        {"SUB/dup.skm", MakeValidSkm()}}));
    WriteFile(scoped / common / "SHARED.SKM", MakeValidSkm());
    WriteFile(scoped / common / "BOTH.SKM", MakeValidSkm());
    WriteFile(scoped / other / "OTHER.SKM", MakeValidSkm());
    WriteFile(scoped / other / "LOCAL.SKM", MakeValidSkm());
    WriteFile(scoped / local / "MARKER.SKEL.SKM", MakeValidSkm());
    // These families are outside this lookup, even when their payload is malformed.
    WriteFile(scoped / local / "IGNORED.SKA", {});
    WriteFile(scoped / local / "IGNORED.SKAS", {});
    auto scoped_result = inspect(scoped);
    Check(scoped_result && scoped_result->has_value(), "scoped name cohorts are reportable");
    if (scoped_result && *scoped_result)
    {
        const auto& coverage = **scoped_result;
        Check(coverage.queries == 224 && coverage.unique == 96 &&
                  coverage.ambiguous == 64 && coverage.unmatched == 64,
            "name lookup folds exact stems, counts occurrences, rejects partial names and other-level fallback");
        Check(coverage.queries == coverage.unique + coverage.ambiguous + coverage.unmatched,
            "eligible name occurrences partition exactly once");
    }

    // Common lists cannot see any level; local candidates never become shared aliases.
    const auto shared_only = root / "NAME_SHARED_ONLY";
    WriteNameScopes(shared_only);
    WriteNameLists(shared_only / common, 32, RepeatedNameRecords());
    WriteFile(shared_only / local / "MATCH.SKM", MakeValidSkm());
    const auto shared_result = inspect(shared_only);
    Check(shared_result && *shared_result && (**shared_result).queries == 288 &&
              (**shared_result).unique == 0 && (**shared_result).ambiguous == 0 &&
              (**shared_result).unmatched == 288,
        "common list queries cannot resolve against a level model");

    for (const std::size_t count : {std::size_t{31}, std::size_t{32}})
    {
        const auto source = root / ("NAME_COHORT" + std::to_string(count));
        WriteNameScopes(source);
        WriteNameLists(source / local, count, RepeatedNameRecords());
        WriteFile(source / common / "MATCH.SKM", MakeValidSkm());
        const auto result = inspect(source);
        Check(result.has_value(), "cohort boundary is a successful operation");
        if (result)
        {
            if (count == 31)
                Check(!*result, "31 contributing lists suppress all counts despite 279 queries");
            else
                Check(*result && (**result).queries == 288 && (**result).unique == 288 &&
                          (**result).ambiguous == 0 && (**result).unmatched == 0,
                    "32 contributing lists publish exact counts with zero categories allowed");
        }
    }
    const auto single = root / "NAME_SINGLE_LIST";
    WriteNameScopes(single);
    WriteNameLists(single / local, 1, RepeatedNameRecords(60));
    WriteFile(single / common / "MATCH.SKM", MakeValidSkm());
    const auto single_result = inspect(single);
    Check(single_result && !*single_result,
        "59 repeated queries in one list cannot satisfy the distinct-list cohort");

    // An abundant unique cohort cannot disclose a category seen in only 31 lists.
    for (const std::size_t minority : {std::size_t{31}, std::size_t{32}})
    {
        const auto source = root / ("NAME_CATEGORY" + std::to_string(minority));
        WriteNameScopes(source);
        WriteFile(source / common / "MATCH.SKM", MakeValidSkm());
        std::vector<std::pair<std::string, std::vector<std::byte>>> members;
        for (std::size_t index = 0; index < 32; ++index)
        {
            auto records = RepeatedNameRecords();
            if (index < minority) records[9] = "MISSING";
            members.emplace_back("LIST" + std::to_string(index) + ".SKL", MakeNameList(records));
        }
        WriteFile(source / local / "LISTS.HOG", MakeInventoryHog(members));
        const auto result = inspect(source);
        if (minority == 31)
            Check(result && !*result, "a small nonzero category suppresses the denominator too");
        else
            Check(result && *result && (**result).queries == 288 && (**result).unique == 256 &&
                      (**result).ambiguous == 0 && (**result).unmatched == 32,
                "a nonzero category becomes reportable at 32 distinct lists");
    }

    const auto empty = root / "NAME_EMPTY";
    WriteNameScopes(empty);
    const auto no_queries = inspect(empty);
    Check(no_queries && !*no_queries, "all fixed scopes with no eligible lists suppress successfully");
    // Overlay a synthetic archive on the existing INDEX.BIN. Listing has a
    // separate cap from model candidates, even for irrelevant filenames.
    std::vector<std::pair<std::string, std::vector<std::byte>>> listed;
    for (unsigned index = 0; index < 4095; ++index)
        listed.emplace_back(std::to_string(index) + ".bin", std::vector<std::byte>{});
    for (const bool over_limit : {false, true})
    {
        if (over_limit)
            listed.emplace_back("EXTRA.BIN", std::vector<std::byte>{});
        const auto archive = root / (over_limit ? "ABOVE.HOG" : "AT.HOG");
        WriteFile(archive, MakeInventoryHog(listed));
        omega::vfs::VirtualFileSystem files;
        Check(files.MountDirectory(empty).has_value() &&
                files.MountHog("GAMEDATA/COMMON", archive).has_value(),
            "listing boundary overlay mounts");
        files.Freeze();
        const auto names = InspectMountedModelNames(files);
        if (!over_limit)
            Check(names && !*names, "4,096 listed files complete the name scan");
        else
        {
            Check(!names && names.error() == ModelNameError::LimitExceeded,
                "4,097 listed files report a name scan limit without counts");
            const auto inventory = omega::content::InspectMountedModels(files, "GAMEDATA/COMMON");
            Check(!inventory && inventory.error().code == ModelMemberErrorCode::ReadFailed,
                "listing overflow retains the original inventory error");
        }
    }
    // Remove each required scope's sole indexed member in turn. Directory presence alone
    // never makes a scope available, including the final level in the fixed table.
    std::vector<std::filesystem::path> scopes{common};
    for (const auto code : codes) scopes.push_back(std::filesystem::path("GAMEDATA") / code);
    for (const auto& scope : scopes)
    {
        std::filesystem::remove(empty / scope / "INDEX.BIN");
        const auto missing = inspect(empty);
        Check(!missing && missing.error() == ModelNameError::MissingScope,
            "each fixed scope independently requires an indexed member");
        WriteFile(empty / scope / "INDEX.BIN", {});
    }
    omega::vfs::VirtualFileSystem unfrozen;
    const auto unfrozen_result = InspectMountedModelNames(unfrozen);
    Check(!unfrozen_result && unfrozen_result.error() == ModelNameError::Incomplete,
        "unfrozen VFS returns incomplete rather than partial name counts");

    const auto removed_source = root / "NAME_READ_FAILURE";
    WriteNameScopes(removed_source);
    const auto removed_member = removed_source / local / "REMOVED.SKL";
    WriteFile(removed_member, MakeNameList(RepeatedNameRecords()));
    omega::vfs::VirtualFileSystem removed_files;
    Check(removed_files.MountDirectory(removed_source).has_value(),
        "read-failure name source mounts before its file disappears");
    removed_files.Freeze();
    Check(std::filesystem::remove(removed_member), "indexed synthetic list is removed after freezing");
    const auto removed_result = InspectMountedModelNames(removed_files);
    Check(!removed_result && removed_result.error() == ModelNameError::Incomplete,
        "an indexed member read failure cannot publish partial name counts");

    for (const std::string_view suffix : {"SKL", "SKM", "HOG"})
    {
        const auto source = root / ("NAME_INVALID_" + std::string(suffix));
        WriteNameScopes(source);
        WriteFile(source / local / ("BROKEN." + std::string(suffix)),
            std::vector<std::byte>{std::byte{0}});
        const auto invalid = inspect(source);
        Check(!invalid && invalid.error() == ModelNameError::Incomplete,
            "malformed relevant lists, models and archives fail the complete operation");
    }

    for (unsigned axis = 0; axis < 9; ++axis)
    {
        ModelMemberDiscoveryLimits limits;
        if (axis == 0) limits.maximum_candidates = 0;
        if (axis == 1) limits.maximum_total_read_bytes = 0;
        if (axis == 2) limits.maximum_total_items = 0;
        if (axis == 3) limits.maximum_total_output_bytes = 0;
        if (axis == 4) limits.maximum_total_path_bytes = 0;
        if (axis == 5) limits.maximum_read_bytes_per_candidate = 0;
        if (axis == 6) limits.maximum_hog_directory_bytes = 0;
        if (axis >= 7)
        {
            limits.decoder_limits = omega::asset::DecodeLimits{};
            if (axis == 7) limits.decoder_limits->maximum_items = 0;
            if (axis == 8) limits.decoder_limits->maximum_nesting_depth = 0;
        }
        const auto limited = inspect(scoped, limits);
        Check(!limited && limited.error() == ModelNameError::LimitExceeded,
            "tightened resource and archive limits fail without partial name counts");
    }
}
// Synthetic command values and lengths follow docs/Model-Stream-Coverage.md,
// Fixed experiment. These exercise framing only, without inferred attributes.
void StreamCommand(std::vector<std::byte>& bytes, const std::size_t offset,
    const std::uint8_t command, const std::uint8_t count = 0,
    const std::uint8_t low = 0, const std::uint8_t high = 0)
{
    WriteU8(bytes, offset, low);
    WriteU8(bytes, offset + 1, high);
    WriteU8(bytes, offset + 2, count);
    WriteU8(bytes, offset + 3, command);
}

[[nodiscard]] std::vector<std::byte> MakeStreamSkm(
    const std::vector<std::vector<std::byte>>& chunks, const std::uint8_t secondary = 1)
{
    const auto header = ((2U + chunks.size() * 2U + 15U) / 16U) * 16U;
    // Noncommand header padding must never participate in a trial.
    std::vector<std::byte> bytes(header, std::byte{0xFF});
    WriteU8(bytes, 0, static_cast<std::uint8_t>(chunks.size()));
    WriteU8(bytes, 1, 3);
    for (std::size_t index = 0; index < chunks.size(); ++index)
    {
        WriteU8(bytes, 2 + index * 2, static_cast<std::uint8_t>(chunks[index].size() / 16));
        WriteU8(bytes, 3 + index * 2, secondary);
        bytes.insert(bytes.end(), chunks[index].begin(), chunks[index].end());
    }
    return bytes;
}

void RunModelStreamCoverageTests(const std::filesystem::path& root)
{
    using omega::content::InspectMountedModelStreams;
    using omega::content::ModelCoverageError;
    const auto source = root / "STREAM_SCOPED";
    const auto common = std::filesystem::path("GAMEDATA") / "COMMON";
    WriteNameScopes(source);
    const auto archive = source / common / "MODELS.HOG";
    const auto inspect = [&](const ModelMemberDiscoveryLimits limits = {}) {
        omega::vfs::VirtualFileSystem files;
        Check(files.MountDirectory(source).has_value(), "stream fixture source mounts");
        files.Freeze();
        return InspectMountedModelStreams(files, limits);
    };
    const auto write_members = [&](const std::vector<std::byte>& model,
                                   const std::size_t count = 32) {
        std::vector<std::pair<std::string, std::vector<std::byte>>> members;
        for (std::size_t index = 0; index < count; ++index)
            members.emplace_back("MODEL" + std::to_string(index) + ".sKm", model);
        WriteFile(archive, MakeInventoryHog(members));
    };
    const auto expect = [&](const std::uint64_t members, const std::uint64_t chunks,
                            const std::uint64_t direct, const std::uint64_t word,
                            const std::uint64_t block, const std::uint64_t agreement,
                            const std::string_view message) {
        const auto result = inspect();
        Check(result && *result, message);
        if (result && *result)
        {
            const auto& value = **result;
            Check(value.members == members && value.chunks == chunks && value.direct == direct &&
                      value.after_word == word && value.after_block == block &&
                      value.count_agreement == agreement, message);
        }
    };
    std::vector<std::byte> all(64, std::byte{0});
    StreamCommand(all, 48, 0x62, 1); // S-8: one byte plus three bytes of inline padding.
    StreamCommand(all, 56, 0x62, 1);
    const auto trial = [&](const std::vector<std::byte>& chunk,
                           const std::uint64_t direct, const std::uint64_t word,
                           const std::uint64_t block, const std::uint64_t agreement,
                           const std::string_view message, const std::uint8_t secondary = 1) {
        write_members(MakeStreamSkm({chunk}, secondary));
        expect(32, 32, direct, word, block, agreement, message);
    };
    trial(all, 32, 32, 32, 32, "all fixed offsets consume exactly two UNPACKs");
    auto word_only = all;
    StreamCommand(word_only, 0, 0x08);
    trial(word_only, 0, 32, 32, 0, "unsupported first word leaves the two later starts independent");
    auto block_only = all;
    StreamCommand(block_only, 12, 0x08);
    trial(block_only, 0, 0, 32, 0, "unsupported fourth word leaves only the block start valid");
    auto direct_only = std::vector<std::byte>(64, std::byte{0});
    StreamCommand(direct_only, 0, 0x62, 1);
    StreamCommand(direct_only, 8, 0x62, 1);
    trial(direct_only, 32, 0, 0, 32, "later offsets cannot count an UNPACK before their start");
    trial(all, 32, 32, 32, 0, "descriptor secondary count is compared to elements", 2);
    auto mixed_counts = all;
    StreamCommand(mixed_counts, 16, 0x62, 2);
    trial(mixed_counts, 32, 32, 32, 32,
        "two agreeing UNPACKs suffice even when another count differs");
    auto interrupted = all;
    StreamCommand(interrupted, 48, 0xE2, 1);
    StreamCommand(interrupted, 56, 0xE2, 1);
    trial(interrupted, 32, 32, 32, 32, "UNPACK interrupt bit is masked");

    // Every accepted immediate has no inline bytes, including masked interrupts.
    for (const std::uint8_t command : std::initializer_list<std::uint8_t>{0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06,
             0x07, 0x10, 0x11, 0x13, 0x14, 0x15, 0x17})
    {
        auto chunk = all;
        StreamCommand(chunk, 16, static_cast<std::uint8_t>(command | 0x80U));
        trial(chunk, 32, 32, 32, 32, "documented immediate command consumes exactly one word");
    }
    for (const auto& lengths : {std::pair{std::uint8_t{0}, std::uint8_t{1}},
             std::pair{std::uint8_t{0}, std::uint8_t{0}},
             std::pair{std::uint8_t{4}, std::uint8_t{4}}})
    {
        auto chunk = all;
        StreamCommand(chunk, 16, 0x01, 0, lengths.first, lengths.second);
        trial(chunk, 32, 32, 32, 32, "STCYCL zero normalization and equal lengths are accepted");
    }
    for (const auto& lengths : {std::pair{std::uint8_t{1}, std::uint8_t{0}},
             std::pair{std::uint8_t{1}, std::uint8_t{2}}})
    {
        auto chunk = all;
        StreamCommand(chunk, 16, 0x81, 0, lengths.first, lengths.second);
        trial(chunk, 0, 0, 0, 0, "STCYCL fill mode is rejected after zero normalization");
    }
    for (const std::uint8_t command : std::initializer_list<std::uint8_t>{0x20, 0x30, 0x31})
    {
        auto chunk = all;
        StreamCommand(chunk, 16, command);
        const auto payload = command == 0x20 ? 4U : 16U;
        for (std::size_t index = 20; index < 20U + payload; ++index)
            chunk[index] = std::byte{0xFF};
        trial(chunk, 32, 32, 32, 32, "inline immediate payload is skipped at its exact length");
    }
    for (unsigned components = 1; components <= 4; ++components)
        for (unsigned width = 0; width < 3; ++width)
        {
            std::vector<std::byte> chunk(16, std::byte{0});
            // Three elements force rounding for 8/16-bit scalar and vector widths.
            const auto payload = ((components * (4U >> width) * 3U + 3U) / 4U) * 4U;
            for (unsigned unpack = 0; unpack < 2; ++unpack)
            {
                const auto offset = chunk.size();
                chunk.resize(offset + 4U + payload, std::byte{0xFF});
                StreamCommand(chunk, offset,
                    static_cast<std::uint8_t>(0x60U + 4U * (components - 1U) + width), 3);
            }
            chunk.resize(((chunk.size() + 15U) / 16U) * 16U, std::byte{0});
            if (chunk.size() < 64) chunk.resize(64, std::byte{0});
            trial(chunk, 32, 32, 32, 32, "UNPACK component widths and four-byte padding", 3);
        }
    std::vector<std::byte> zero_count(16, std::byte{0});
    for (unsigned unpack = 0; unpack < 2; ++unpack)
    {
        const auto offset = zero_count.size();
        zero_count.resize(offset + 260, std::byte{0xFF});
        StreamCommand(zero_count, offset, 0x62, 0);
    }
    zero_count.resize(544, std::byte{0});
    trial(zero_count, 32, 32, 32, 0, "zero UNPACK count means 256, never descriptor count zero");

    for (const std::uint8_t command : std::initializer_list<std::uint8_t>{0x08, 0x12, 0x16, 0x18, 0x40, 0x50, 0x63, 0x6F, 0x7F, 0xFF})
    {
        auto chunk = all;
        StreamCommand(chunk, 16, command);
        trial(chunk, 0, 0, 0, 0, "unsupported commands and packed widths are nonmatches");
    }
    for (const std::uint8_t command : std::initializer_list<std::uint8_t>{0x20, 0x30, 0x31, 0x60})
    {
        auto chunk = std::vector<std::byte>(64, std::byte{0});
        StreamCommand(chunk, 32, 0x62, 1);
        StreamCommand(chunk, 40, 0x62, 1);
        StreamCommand(chunk, 60, command, 1);
        trial(chunk, 0, 0, 0, 0, "inline command at chunk end cannot overrun");
    }
    auto partial = direct_only;
    StreamCommand(partial, 60, 0x08);
    trial(partial, 0, 0, 0, 0, "two UNPACKs followed by an invalid word are not an exact walk");
    auto one_unpack = all;
    StreamCommand(one_unpack, 48, 0x00);
    trial(one_unpack, 0, 0, 0, 0, "one complete UNPACK cannot satisfy the minimum");
    std::vector<std::byte> none(64, std::byte{0});
    trial(none, 0, 0, 0, 0, "NOP-only chunks are nonmatches");
    auto crossing = std::vector<std::byte>(64, std::byte{0});
    StreamCommand(crossing, 32, 0x62, 1);
    StreamCommand(crossing, 40, 0x62, 1);
    StreamCommand(crossing, 60, 0x60, 1);
    write_members(MakeStreamSkm({crossing, all}));
    expect(32, 64, 32, 32, 32, 32, "a command cannot borrow bytes from the following chunk");
    auto padded = MakeStreamSkm({crossing});
    padded.resize(padded.size() + 16, std::byte{0});
    write_members(padded);
    expect(32, 32, 0, 0, 0, 0, "a command cannot borrow bytes from descriptor tail padding");

    for (const std::size_t count : {std::size_t{1}, std::size_t{31}, std::size_t{32}})
    {
        const std::vector<std::vector<std::byte>> chunks(count == 1 ? 32 : 2, all);
        write_members(MakeStreamSkm(chunks), count);
        if (count < 32)
        {
            const auto result = inspect();
            Check(result && !*result, "repeated chunks cannot replace distinct contributing members");
        }
        else expect(32, 64, 64, 64, 64, 64, "32 members publish repeated chunks exactly once per trial");
    }
    const auto good_model = MakeStreamSkm({all});
    const auto bad_model = MakeStreamSkm({none});
    // Both agreeing and nonmatching chunks in every member already support all
    // four ordinary cohorts; only the direct-minus-agreement cohort is small.
    const auto mixed_model = MakeStreamSkm({all, none});
    const auto disagreement = MakeStreamSkm({all, none}, 2);
    for (const bool difference : {false, true})
        for (const std::size_t minority : {std::size_t{1}, std::size_t{31}, std::size_t{32}})
        {
            std::vector<std::pair<std::string, std::vector<std::byte>>> members;
            for (std::size_t index = 0; index < 32; ++index)
                members.emplace_back("GOOD" + std::to_string(index) + ".SKM",
                    difference ? mixed_model : good_model);
            for (std::size_t index = 0; index < minority; ++index)
                members.emplace_back("OTHER" + std::to_string(index) + ".SKM",
                    difference ? disagreement : bad_model);
            WriteFile(archive, MakeInventoryHog(members));
            if (minority < 32)
            {
                const auto result = inspect();
                Check(result && !*result, "small complements and direct-only differences suppress denominators");
            }
            else expect(64, difference ? 128 : 64, difference ? 64 : 32, difference ? 64 : 32,
                difference ? 64 : 32, 32, "both sides become reportable at 32 member occurrences");
        }
    // Same model names in two nested archive occurrences remain separate members.
    std::vector<std::pair<std::string, std::vector<std::byte>>> nested_members;
    for (unsigned index = 0; index < 32; ++index)
        nested_members.emplace_back("MODEL" + std::to_string(index) + ".SKM", good_model);
    const auto inner = MakeInventoryHog(nested_members);
    WriteFile(archive, MakeInventoryHog({{"ONE.HOG", inner}, {"TWO.HOG", inner},
        {"IGNORE.SKA", {std::byte{0}}}, {"IGNORE.SKAS", {std::byte{0}}},
        {"IGNORE.SKL", {std::byte{0}}}}));
    expect(64, 64, 64, 64, 64, 64, "nested occurrences count separately and non-SKM payloads are ignored");

    write_members(good_model);
    for (unsigned axis = 0; axis < 12; ++axis)
    {
        ModelMemberDiscoveryLimits limits;
        if (axis == 0) limits.maximum_candidates = 0;
        if (axis == 1) limits.maximum_total_read_bytes = 0;
        if (axis == 2) limits.maximum_total_items = 0;
        if (axis == 3) limits.maximum_total_output_bytes = 0;
        if (axis == 4) limits.maximum_total_path_bytes = 0;
        if (axis == 5) limits.maximum_read_bytes_per_candidate = 0;
        if (axis == 6) limits.maximum_hog_directory_bytes = 0;
        if (axis >= 7)
        {
            limits.decoder_limits = omega::asset::DecodeLimits{};
            if (axis == 7) limits.decoder_limits->maximum_items = 0;
            if (axis == 8) limits.decoder_limits->maximum_nesting_depth = 0;
            if (axis == 9) limits.decoder_limits->maximum_input_bytes = 0;
            if (axis == 10) limits.decoder_limits->maximum_output_bytes = 0;
            if (axis == 11) limits.maximum_nested_hog_bytes = 0;
        }
        if (axis == 11)
            WriteFile(archive, MakeInventoryHog({{"NEST.HOG", inner}}));
        const auto result = inspect(limits);
        Check(!result && result.error() == ModelCoverageError::LimitExceeded,
            "each independently tightened stream resource limit fails without counts");
    }
    for (unsigned defect = 0; defect < 5; ++defect)
    {
        auto bytes = good_model;
        if (defect == 0) WriteU8(bytes, 1, 2);
        if (defect == 1) WriteU8(bytes, 2, 3);
        if (defect == 2) WriteU8(bytes, 3, 0);
        if (defect == 3) bytes.resize(bytes.size() - 16);
        if (defect == 4) bytes.push_back(std::byte{0});
        write_members(bytes);
        const auto result = inspect();
        Check(!result && result.error() == ModelCoverageError::Incomplete,
            "descriptor validation precedes stream observations and disclosure");
    }
    WriteFile(archive, std::vector<std::byte>{std::byte{0}});
    const auto invalid_archive = inspect();
    Check(!invalid_archive && invalid_archive.error() == ModelCoverageError::Incomplete,
        "malformed archives cannot produce partial stream counts");
    std::filesystem::remove(archive);
    const auto empty = inspect();
    Check(empty && !*empty, "complete fixed scopes without models suppress successfully");
    std::vector<std::filesystem::path> scopes{common};
    for (const auto code : omega::content::RetailLevelCodes())
        scopes.push_back(std::filesystem::path("GAMEDATA") / code);
    for (const auto& scope : scopes)
    {
        std::filesystem::remove(source / scope / "INDEX.BIN");
        const auto missing = inspect();
        Check(!missing && missing.error() == ModelCoverageError::MissingScope,
            "every fixed scope independently requires an indexed file");
        WriteFile(source / scope / "INDEX.BIN", {});
    }
    omega::vfs::VirtualFileSystem unfrozen;
    const auto not_frozen = InspectMountedModelStreams(unfrozen);
    Check(!not_frozen && not_frozen.error() == ModelCoverageError::Incomplete,
        "unfrozen stream inspection fails without partial counts");
    const auto removed = source / common / "REMOVED.SKM";
    WriteFile(removed, good_model);
    omega::vfs::VirtualFileSystem files;
    Check(files.MountDirectory(source).has_value(), "stream read-failure source mounts");
    files.Freeze();
    Check(std::filesystem::remove(removed), "indexed stream model removed after freeze");
    const auto failed_read = InspectMountedModelStreams(files);
    Check(!failed_read && failed_read.error() == ModelCoverageError::Incomplete,
        "indexed member read failure cannot publish partial stream counts");
}

void RunModelArrayCoverageTests(const std::filesystem::path& root)
{
    using omega::content::InspectMountedModelArrays;
    using omega::content::ModelCoverageError;
    const auto source = root / "ARRAY_SCOPED";
    const auto common = std::filesystem::path("GAMEDATA") / "COMMON";
    WriteNameScopes(source);
    const auto archive = source / common / "MODELS.HOG";
    const auto inspect = [&](const ModelMemberDiscoveryLimits limits = {}) {
        omega::vfs::VirtualFileSystem files;
        Check(files.MountDirectory(source).has_value(), "array fixture source mounts");
        files.Freeze();
        return InspectMountedModelArrays(files, limits);
    };
    const auto write_members = [&](const std::vector<std::byte>& model,
                                   const std::size_t count = 32) {
        std::vector<std::pair<std::string, std::vector<std::byte>>> members;
        for (std::size_t index = 0; index < count; ++index)
            members.emplace_back("MODEL" + std::to_string(index) + ".sKm", model);
        WriteFile(archive, MakeInventoryHog(members));
    };
    const auto expect = [&](const std::uint64_t members, const std::uint64_t chunks,
                            const std::uint64_t paired, const std::uint64_t plus_two,
                            const std::uint64_t level_pair, const std::uint64_t level_plus_two,
                            const std::uint64_t nondegenerate, const std::string_view message) {
        const auto result = inspect();
        Check(result && *result, message);
        if (result && *result)
        {
            const auto& value = **result;
            Check(value.members == members && value.chunks == chunks &&
                      value.paired == paired && value.plus_two == plus_two &&
                      value.level_pair == level_pair && value.level_plus_two == level_plus_two &&
                      value.nondegenerate == nondegenerate, message);
        }
    };
    // Command encoding and padding follow docs/Model-Stream-Coverage.md;
    // shapes, signed lanes and expected predicates follow Model-Array-Coverage.md.
    // The coordinate rows below have elementary, exact integer areas.
    const auto append = [](std::vector<std::byte>& chunk, const std::uint8_t command,
                            const std::uint8_t count, const std::vector<std::uint16_t>& lanes,
                            const bool is_unsigned = false) {
        const auto offset = chunk.size();
        const auto components = 1U + ((command >> 2U) & 3U);
        const auto elements = count == 0 ? 256U : static_cast<unsigned>(count);
        const auto payload = elements * components * 2U;
        chunk.resize(offset + 4U + ((payload + 3U) / 4U) * 4U, std::byte{0});
        StreamCommand(chunk, offset, command, count, 0, is_unsigned ? 0x40 : 0);
        for (std::size_t index = 0; index < lanes.size(); ++index)
        {
            WriteU8(chunk, offset + 4U + 2U * index, static_cast<std::uint8_t>(lanes[index]));
            WriteU8(chunk, offset + 5U + 2U * index,
                static_cast<std::uint8_t>(lanes[index] >> 8U));
        }
    };
    const auto finish = [](std::vector<std::byte> chunk) {
        chunk.resize(((chunk.size() + 15U) / 16U) * 16U, std::byte{0});
        if (chunk.size() < 64) chunk.resize(64, std::byte{0});
        return chunk;
    };
    const auto pair = [&](const bool reverse = false, const std::uint8_t count3 = 3,
                           const std::uint8_t count2 = 3) {
        std::vector<std::byte> chunk;
        if (reverse) append(chunk, 0x65, count2, {0, 0, 1, 0, 0, 1});
        append(chunk, 0x69, count3, {0, 0, 0, 1, 0, 0, 0, 1, 0});
        if (!reverse) append(chunk, 0x65, count2, {0, 0, 1, 0, 0, 1});
        return finish(std::move(chunk));
    };
    const auto trial = [&](const std::vector<std::byte>& chunk,
                           const std::uint64_t paired, const std::uint64_t plus_two,
                           const std::uint64_t level_pair, const std::uint64_t level_plus_two,
                           const std::uint64_t nondegenerate, const std::string_view message,
                           const std::uint8_t secondary = 1) {
        write_members(MakeStreamSkm({chunk}, secondary));
        expect(32, 32, paired, plus_two, level_pair, level_plus_two, nondegenerate, message);
    };
    const auto good = pair();
    trial(good, 32, 32, 32, 32, 32, "unique level arrays satisfy all predicates");
    trial(pair(true), 32, 32, 32, 32, 32, "array selection accepts either command order");
    trial(good, 32, 0, 32, 0, 32, "nondegeneracy is independent of plus-two", 2);
    // Short arrays have complete payloads but are ineligible for every predicate.
    std::vector<std::byte> short_pair;
    append(short_pair, 0x69, 2, {});
    append(short_pair, 0x65, 2, {});
    trial(finish(short_pair), 0, 0, 0, 0, 0, "two-element pairs are excluded");
    trial(pair(false, 3, 4), 0, 0, 0, 0, 0, "unequal arrays do not pair");
    std::vector<std::byte> equal_shapes;
    append(equal_shapes, 0x69, 3, {});
    append(equal_shapes, 0x69, 3, {});
    trial(finish(equal_shapes), 32, 32, 0, 0, 0, "equal shapes qualify only for ordinary pairing");
    auto ambiguous = good;
    append(ambiguous, 0x65, 3, {});
    trial(finish(ambiguous), 32, 32, 0, 0, 0, "multiple combinations at one length are ambiguous");
    auto two_lengths = good;
    append(two_lengths, 0x69, 4, {});
    append(two_lengths, 0x65, 4, {});
    trial(finish(two_lengths), 32, 32, 0, 0, 0,
        "ambiguity considers eligible combinations at every length");
    auto unrelated = pair(false, 4, 4);
    append(unrelated, 0x61, 3, {});
    append(unrelated, 0x61, 3, {});
    trial(finish(unrelated), 32, 32, 32, 0, 32,
        "ordinary plus-two pair cannot confer level-plus-two on another length");
    auto short_extra = good;
    append(short_extra, 0x65, 2, {});
    trial(finish(short_extra), 32, 32, 32, 32, 32,
        "ineligible short arrays do not make a unique pair ambiguous");
    std::vector<std::byte> single;
    append(single, 0x69, 3, {});
    trial(finish(single), 0, 0, 0, 0, 0, "one UNPACK cannot pair with itself");

    for (unsigned flags = 0; flags < 4; ++flags)
    {
        std::vector<std::byte> chunk;
        // Unsigned rows are collinear: y=x/16384. Signed wrap bends the last row.
        append(chunk, 0x69, 3, {0, 0, 0, 16384, 1, 0, 32768, 2, 0}, (flags & 1U) != 0);
        append(chunk, 0x65, 3, {0, 0, 16384, 1, 32768, 2}, (flags & 2U) != 0);
        trial(finish(chunk), 32, 32, 32, 32, flags == 0 ? 32 : 0,
            "unsigned interpretation is independent for each selected UNPACK");
    }
    std::vector<std::byte> wide;
    append(wide, 0x69, 3, {0, 0, 0, 65535, 0, 0, 0, 65535, 0}, true);
    append(wide, 0x65, 3, {0, 0, 65535, 0, 0, 65535}, true);
    trial(finish(wide), 32, 32, 32, 32, 32, "area products exceeding signed 32-bit remain nonzero");
    std::vector<std::byte> yz_plane;
    append(yz_plane, 0x69, 3, {0, 0, 0, 0, 1, 0, 0, 0, 1});
    append(yz_plane, 0x65, 3, {0, 0, 1, 0, 0, 1});
    trial(finish(yz_plane), 32, 32, 32, 32, 32,
        "three-dimensional area cannot be replaced by its XY projection");
    std::vector<std::byte> different_triples;
    append(different_triples, 0x69, 4, {0, 0, 0, 1, 0, 0, 0, 1, 0, 65535, 2, 0});
    append(different_triples, 0x65, 4, {0, 0, 1, 0, 2, 0, 2, 1});
    trial(finish(different_triples), 32, 0, 32, 0, 0,
        "nonzero areas at different row indices do not satisfy nondegeneracy");
    // The second triple now has nonzero area in both arrays; the first still does not.
    WriteU8(different_triples, 22, 1);
    WriteU8(different_triples, 23, 0);
    WriteU8(different_triples, 24, 1);
    trial(finish(different_triples), 32, 0, 32, 0, 32,
        "a later shared nondegenerate triple suffices");

    std::vector<std::byte> none(64, std::byte{0});
    trial(none, 0, 0, 0, 0, 0, "NOP-only chunks contribute denominators only");
    auto partial = good;
    StreamCommand(partial, partial.size() - 4, 0x20);
    trial(partial, 0, 0, 0, 0, 0, "a complete pair followed by truncated payload is a nonmatch");
    auto later_start = good;
    StreamCommand(later_start, 0, 0x08);
    trial(later_start, 0, 0, 0, 0, 0, "later start positions cannot rescue an invalid first command");
    std::vector<std::byte> crossing(64, std::byte{0});
    StreamCommand(crossing, 60, 0x69, 3);
    write_members(MakeStreamSkm({crossing, good}));
    expect(32, 64, 32, 32, 32, 32, 32, "array payload cannot borrow from the next chunk");
    auto tail = MakeStreamSkm({crossing});
    tail.resize(tail.size() + 32, std::byte{0});
    write_members(tail);
    expect(32, 32, 0, 0, 0, 0, 0, "array payload cannot borrow descriptor tail padding");

    for (const std::size_t count : {std::size_t{1}, std::size_t{31}, std::size_t{32}})
    {
        write_members(MakeStreamSkm(std::vector<std::vector<std::byte>>(32, good)), count);
        if (count < 32)
        {
            const auto result = inspect();
            Check(result && !*result, "repeated chunks cannot replace 32 member occurrences");
        }
        else expect(32, 1024, 1024, 1024, 1024, 1024, 1024,
            "32 members publish all repeated chunks");
    }
    const auto good_model = MakeStreamSkm({good});
    for (const bool hidden_outcome : {false, true})
        for (const std::size_t minority : {std::size_t{1}, std::size_t{31}, std::size_t{32}})
        {
            // A=all true, B=paired/level_pair/nondegenerate only, C=all false.
            // Major members exhibit A and C. Minority B adds no small marginal
            // predicate cohort, so only tracking whole outcomes detects it.
            const auto major = hidden_outcome ? MakeStreamSkm({good, none}) : good_model;
            const auto minor = hidden_outcome ? MakeStreamSkm({good, none}, 2) : MakeStreamSkm({none});
            std::vector<std::pair<std::string, std::vector<std::byte>>> members;
            for (unsigned index = 0; index < 64; ++index)
                members.emplace_back("MAJOR" + std::to_string(index) + ".SKM", major);
            for (std::size_t index = 0; index < minority; ++index)
                members.emplace_back("MINOR" + std::to_string(index) + ".SKM", minor);
            WriteFile(archive, MakeInventoryHog(members));
            if (minority < 32)
            {
                const auto result = inspect();
                Check(result && !*result, "small complements and hidden whole outcomes suppress all counts");
            }
            else expect(96, hidden_outcome ? 192 : 96, hidden_outcome ? 96 : 64, 64,
                hidden_outcome ? 96 : 64, 64, hidden_outcome ? 96 : 64,
                "every observed outcome becomes reportable at 32 supporting members");
        }
    std::vector<std::pair<std::string, std::vector<std::byte>>> nested_members;
    for (unsigned index = 0; index < 16; ++index)
        nested_members.emplace_back("MODEL" + std::to_string(index) + ".SKM", good_model);
    const auto inner = MakeInventoryHog(nested_members);
    WriteFile(archive, MakeInventoryHog({{"ONE.HOG", inner}, {"TWO.HOG", inner},
        {"IGNORE.SKA", {std::byte{0}}}, {"IGNORE.SKAS", {std::byte{0}}},
        {"IGNORE.SKL", {std::byte{0}}}}));
    expect(32, 32, 32, 32, 32, 32, 32,
        "nested mounted occurrences remain distinct and non-SKM payloads are ignored");
    write_members(good_model);
    for (unsigned axis = 0; axis < 12; ++axis)
    {
        ModelMemberDiscoveryLimits limits;
        if (axis == 0) limits.maximum_candidates = 0;
        if (axis == 1) limits.maximum_total_read_bytes = 0;
        if (axis == 2) limits.maximum_total_items = 0;
        if (axis == 3) limits.maximum_total_output_bytes = 0;
        if (axis == 4) limits.maximum_total_path_bytes = 0;
        if (axis == 5) limits.maximum_read_bytes_per_candidate = 0;
        if (axis == 6) limits.maximum_hog_directory_bytes = 0;
        if (axis >= 7)
        {
            limits.decoder_limits = omega::asset::DecodeLimits{};
            if (axis == 7) limits.decoder_limits->maximum_items = 0;
            if (axis == 8) limits.decoder_limits->maximum_nesting_depth = 0;
            if (axis == 9) limits.decoder_limits->maximum_input_bytes = 0;
            if (axis == 10) limits.decoder_limits->maximum_output_bytes = 0;
            if (axis == 11) limits.maximum_nested_hog_bytes = 0;
        }
        if (axis == 11)
            WriteFile(archive, MakeInventoryHog({{"NEST.HOG", inner}}));
        const auto result = inspect(limits);
        Check(!result && result.error() == ModelCoverageError::LimitExceeded,
            "array inspection honors every independently tightened resource limit");
    }
    for (unsigned defect = 0; defect < 5; ++defect)
    {
        auto bytes = good_model;
        if (defect == 0) WriteU8(bytes, 1, 2);
        if (defect == 1) WriteU8(bytes, 2, 3);
        if (defect == 2) WriteU8(bytes, 3, 0);
        if (defect == 3) bytes.resize(bytes.size() - 16);
        if (defect == 4) bytes.push_back(std::byte{0});
        write_members(bytes);
        const auto result = inspect();
        Check(!result && result.error() == ModelCoverageError::Incomplete,
            "malformed descriptors cannot publish array counts");
    }
    WriteFile(archive, std::vector<std::byte>{std::byte{0}});
    const auto malformed = inspect();
    Check(!malformed && malformed.error() == ModelCoverageError::Incomplete,
        "malformed archives cannot publish array counts");
    std::filesystem::remove(archive);
    const auto empty = inspect();
    Check(empty && !*empty, "complete empty array scopes suppress successfully");
    std::vector<std::filesystem::path> scopes{common};
    for (const auto code : omega::content::RetailLevelCodes())
        scopes.push_back(std::filesystem::path("GAMEDATA") / code);
    for (const auto& scope : scopes)
    {
        std::filesystem::remove(source / scope / "INDEX.BIN");
        const auto missing = inspect();
        Check(!missing && missing.error() == ModelCoverageError::MissingScope,
            "every fixed scope independently gates array coverage");
        WriteFile(source / scope / "INDEX.BIN", {});
    }
    omega::vfs::VirtualFileSystem unfrozen;
    const auto not_frozen = InspectMountedModelArrays(unfrozen);
    Check(!not_frozen && not_frozen.error() == ModelCoverageError::Incomplete,
        "unfrozen array inspection fails without partial counts");
    const auto removed = source / common / "REMOVED.SKM";
    WriteFile(removed, good_model);
    omega::vfs::VirtualFileSystem files;
    Check(files.MountDirectory(source).has_value(), "array read-failure source mounts");
    files.Freeze();
    Check(std::filesystem::remove(removed), "indexed array model removed after freeze");
    const auto failed_read = InspectMountedModelArrays(files);
    Check(!failed_read && failed_read.error() == ModelCoverageError::Incomplete,
        "indexed member read failure cannot publish partial array counts");
}
} // namespace

void RunModelMemberSourceTests()
{
    const auto unique_suffix = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = std::filesystem::temp_directory_path() /
                      ("omega-model-member-source-tests-" + std::to_string(unique_suffix));
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root / "MODELS", error);
    Check(!error, "temporary test directory is created");

    const auto skm_bytes = MakeValidSkm();
    const auto ska_bytes = MakeValidSka();
    const auto skas_bytes = MakeValidSkas();
    WriteFile(root / "MODELS" / "HERO.SKM", skm_bytes);
    WriteFile(root / "MODELS" / "HERO.SKA", ska_bytes);
    WriteFile(root / "MODELS" / "HERO.SKAS", skas_bytes);
    WriteFile(root / "MODELS" / "BROKEN.SKM", std::vector<std::byte>{std::byte{0}});
    const auto skl_bytes = MakeValidSkl("\r\n", true, 3);
    const auto skl_cr_bytes = MakeValidSkl("\r", false);
    WriteFile(root / "MODELS" / "HERO.SKL", skl_bytes);
    WriteFile(root / "MODELS" / "CR.SKL", skl_cr_bytes);
    WriteFile(root / "MODELS" / "LF.SKL", MakeValidSkl("\n"));
    auto malformed_skl = skl_bytes;
    malformed_skl[0] = std::byte{'/'};
    WriteFile(root / "MODELS" / "TOKEN.SKL", malformed_skl);
    malformed_skl = skl_bytes;
    malformed_skl.back() = std::byte{'X'};
    WriteFile(root / "MODELS" / "TAIL.SKL", malformed_skl);
    malformed_skl = skl_bytes;
    malformed_skl.erase(malformed_skl.begin() + 2); // first CRLF becomes CR
    WriteFile(root / "MODELS" / "MIXED.SKL", malformed_skl);
    WriteFile(root / "MODELS" / "COUNT.SKL", std::vector<std::byte>{std::byte{'A'}});
    malformed_skl = skl_bytes;
    malformed_skl.insert(malformed_skl.begin(), 30, std::byte{'A'});
    WriteFile(root / "MODELS" / "LONG.SKL", malformed_skl);
    // An oversized member tests the unchanged default input ceiling even when the caller
    // requests wider decoder limits, without allocating the member in the test process.
    {
        std::ofstream oversized(root / "MODELS" / "OVERSIZED.SKL", std::ios::binary);
        oversized.seekp(static_cast<std::streamoff>(omega::asset::DecodeLimits{}.maximum_input_bytes));
        oversized.put('X');
        Check(oversized.good(), "oversized synthetic SKL fixture is created");
    }

    std::filesystem::create_directories(root / "INVENTORY", error);
    std::filesystem::create_directories(root / "CAPS", error);
    std::filesystem::create_directories(root / "BUDGET", error);
    WriteFile(root / "BUDGET" / "A.SKL", skl_bytes);
    WriteFile(root / "BUDGET" / "B.SKL", skl_bytes);
    WriteFile(root / "INVENTORY" / "DIRECT.SKL", skl_bytes);
    const auto nested_inventory = MakeInventoryHog({{"m.sKm", skm_bytes},
        {"unused.bin", std::vector<std::byte>(1024, std::byte{0})}});
    const auto inventory_hog = MakeInventoryHog({{"a.sKa", ska_bytes},
        {"b.sKaS", skas_bytes}, {"n.HoG", nested_inventory},
        {"bad.sKl", std::vector<std::byte>{std::byte{0}}},
        {"broken.HOG", std::vector<std::byte>{std::byte{0}}}});
    WriteFile(root / "INVENTORY" / "DATA.HOG", inventory_hog);
    auto deep_hog = MakeInventoryHog({{"m.skl", skl_bytes}});
    for (unsigned depth = 0; depth < 4; ++depth)
        deep_hog = MakeInventoryHog({{"n.hog", deep_hog}});
    WriteFile(root / "CAPS" / "DEPTH.HOG", deep_hog);
    auto excessive_count = MakeInventoryHog({});
    WriteU32(excessive_count, 4, 65'537);
    WriteFile(root / "CAPS" / "VISITS.HOG", excessive_count);
    std::vector<std::pair<std::string, std::vector<std::byte>>> many_indexes;
    for (unsigned index = 0; index < 900; ++index)
        many_indexes.emplace_back(std::to_string(index) + ".hog", MakeInventoryHog({}));
    many_indexes.emplace_back("target.skl", skl_bytes);
    WriteFile(root / "CAPS" / "INDEXES.HOG", MakeInventoryHog(many_indexes));
    many_indexes.clear();
    for (unsigned index = 0; index < 2048; ++index)
        many_indexes.emplace_back(std::to_string(index) + ".hog", MakeInventoryHog({}));
    WriteFile(root / "CAPS" / "INDEXCAP.HOG", MakeInventoryHog(many_indexes));
    auto padded_hog = MakeInventoryHog({});
    padded_hog.resize(padded_hog.size() + 128, std::byte{0});
    const auto padding_inventory_hog = MakeInventoryHog({{"padded.hog", padded_hog}});
    WriteFile(root / "CAPS" / "PADDING.HOG", padding_inventory_hog);
    WriteFile(root / "CAPS" / "NAMES.HOG", MakeInventoryHog({
        {"../invalid.sKl", skl_bytes}, {"../invalid.HoG", MakeInventoryHog({})}}));
    WriteFile(root / "CAPS" / "VISITSHORT.HOG", MakeInventoryHog({{"n.hog", MakeInventoryHog({})}}));
    std::vector<std::pair<std::string, std::vector<std::byte>>> many_listed;
    for (unsigned index = 0; index < 4097; ++index)
        many_listed.emplace_back(std::to_string(index) + ".bin", std::vector<std::byte>{});
    WriteFile(root / "LIST.HOG", MakeInventoryHog(many_listed));

    omega::vfs::VirtualFileSystem vfs;
    Check(vfs.MountDirectory(root).has_value(), "model member source test directory mounts");
    vfs.Freeze();

    const std::string oversized_invalid_path(8192, 'X');
    const std::vector<std::string> candidates{
        "models\\hero.skm",
        "MODELS/HERO.SKA",
        "MODELS/HERO.SKAS",
        "MODELS/HERO.TXT",
        "MODELS/MISSING.SKM",
        "../escape.skm",
        oversized_invalid_path,
        "MODELS/BROKEN.SKM",
    };

    const auto discovered = DiscoverModelMembers(vfs, candidates);
    Check(discovered.has_value(), "mixed model-member discovery succeeds structurally");
    if (discovered)
    {
        Check(discovered->size() == candidates.size(),
            "discovery produces exactly one result per candidate");
        for (std::size_t index = 0; index < discovered->size(); ++index)
            Check((*discovered)[index].candidate_index == index,
                "discovery preserves source correlation by bounded candidate index");

        const auto* skm = (*discovered)[0].outcome
                              ? std::get_if<SkmMemberSummary>(&*(*discovered)[0].outcome)
                              : nullptr;
        Check((*discovered)[0].normalized_game_path == "MODELS/HERO.SKM" && skm != nullptr &&
                  skm->format_version == 3 && skm->chunk_count == 2,
            "SKM discovery normalizes identity and returns only its project-owned summary variant");

        const auto* ska = (*discovered)[1].outcome
                              ? std::get_if<SkaMemberSummary>(&*(*discovered)[1].outcome)
                              : nullptr;
        Check(ska != nullptr && ska->format_version == 3 && ska->observed_word_0x08 == 88,
            "SKA discovery returns its distinct project-owned summary variant");

        const auto* skas = (*discovered)[2].outcome
                               ? std::get_if<SkasMemberSummary>(&*(*discovered)[2].outcome)
                               : nullptr;
        Check(skas != nullptr && skas->line_count == 72 && skas->blank_line_count == 5 &&
                  skas->logical_text_bytes == 5129,
            "SKAS discovery summarizes structure without retaining opaque source text");

        Check(HasError((*discovered)[3], ModelMemberErrorCode::UnrecognizedSuffix) &&
                  (*discovered)[3].normalized_game_path == "MODELS/HERO.TXT",
            "unrecognized suffix retains only its bounded normalized identity");
        Check(HasError((*discovered)[4], ModelMemberErrorCode::ReadFailed),
            "missing recognized member reports a path-free read failure");
        Check(HasError((*discovered)[5], ModelMemberErrorCode::InvalidGamePath) &&
                  !(*discovered)[5].normalized_game_path.has_value(),
            "relative escape is rejected without echoing its invalid candidate");
        Check(HasError((*discovered)[6], ModelMemberErrorCode::InvalidGamePath) &&
                  !(*discovered)[6].normalized_game_path.has_value(),
            "oversized invalid path is rejected before any owned copy is retained");
        Check(HasError((*discovered)[7], ModelMemberErrorCode::DecodeFailed) &&
                  (*discovered)[7].outcome.error().decode_failure.has_value(),
            "malformed source reports only a typed path-free decoder failure summary");
    }

    // Decoder input limits cap the VFS read itself: the full member is never allocated merely to
    // produce a predictable decoder limit failure.
    {
        ModelMemberDiscoveryLimits limits;
        limits.decoder_limits = omega::asset::DecodeLimits{};
        limits.decoder_limits->maximum_input_bytes = 4;
        const std::vector<std::string> single{"MODELS/HERO.SKM"};
        const auto tight = DiscoverModelMembers(vfs, single, limits);
        Check(tight.has_value() && tight->size() == 1 &&
                  HasError((*tight)[0], ModelMemberErrorCode::ReadFailed),
            "tight decoder input limit is applied before the VFS allocates the member");
    }

    // Caller and hard candidate ceilings are both tighten-only and checked before any reads.
    {
        ModelMemberDiscoveryLimits limits;
        limits.maximum_candidates = 0;
        const std::vector<std::string> single{"MODELS/HERO.SKM"};
        const auto rejected = DiscoverModelMembers(vfs, single, limits);
        Check(!rejected && rejected.error().code == ModelMemberErrorCode::TooManyCandidates,
            "caller can tighten the operation candidate ceiling");
    }
    {
        ModelMemberDiscoveryLimits limits;
        limits.maximum_candidates = std::numeric_limits<std::size_t>::max();
        const std::vector<std::string> oversized(
            kMaximumModelMemberCandidates + 1, "MODELS/HERO.SKM");
        const auto rejected = DiscoverModelMembers(vfs, oversized, limits);
        Check(!rejected && rejected.error().code == ModelMemberErrorCode::TooManyCandidates,
            "caller cannot widen the fixed candidate ceiling");
    }

    // Retained result storage is preflighted before path normalization or VFS reads.
    {
        ModelMemberDiscoveryLimits limits;
        limits.maximum_total_output_bytes = BaseOutputBytes(1) - 1;
        const std::vector<std::string> single{"MODELS/HERO.SKA"};
        const auto rejected = DiscoverModelMembers(vfs, single, limits);
        Check(!rejected && rejected.error().code == ModelMemberErrorCode::LimitExceeded,
            "operation rejects one byte below retained result storage preflight");
    }
    {
        ModelMemberDiscoveryLimits limits;
        limits.maximum_total_items = 1; // result vector root only; one result needs one more item
        const std::vector<std::string> single{"MODELS/HERO.SKA"};
        const auto rejected = DiscoverModelMembers(vfs, single, limits);
        Check(!rejected && rejected.error().code == ModelMemberErrorCode::LimitExceeded,
            "operation rejects one item below retained result storage preflight");
    }

    // Path bytes are charged before storing the normalized identity and are also part of output.
    {
        constexpr std::string_view normalized = "MODELS/HERO.SKA";
        ModelMemberDiscoveryLimits limits;
        limits.maximum_total_path_bytes = normalized.size() - 1;
        const std::vector<std::string> single{"models/hero.ska"};
        const auto rejected = DiscoverModelMembers(vfs, single, limits);
        Check(rejected.has_value() && HasError((*rejected)[0], ModelMemberErrorCode::LimitExceeded) &&
                  !(*rejected)[0].normalized_game_path.has_value(),
            "path budget rejects one byte below normalized identity without retaining it");
        limits.maximum_total_path_bytes = normalized.size();
        const auto exact = DiscoverModelMembers(vfs, single, limits);
        Check(exact.has_value() && (*exact)[0].outcome.has_value(),
            "path budget succeeds at the exact normalized identity size");
    }

    // The read budget is shared by duplicate candidates. One exact read succeeds and the second
    // repeat is rejected before allocation when no operation read bytes remain.
    {
        ModelMemberDiscoveryLimits limits;
        limits.maximum_total_read_bytes = ska_bytes.size();
        const std::vector<std::string> duplicate{"MODELS/HERO.SKA", "MODELS/HERO.SKA"};
        const auto bounded = DiscoverModelMembers(vfs, duplicate, limits);
        Check(bounded.has_value() && (*bounded)[0].outcome.has_value() &&
                  HasError((*bounded)[1], ModelMemberErrorCode::ReadFailed),
            "duplicate candidates share one operation-wide read budget");
        limits.maximum_total_read_bytes = ska_bytes.size() - 1;
        const std::vector<std::string> single{"MODELS/HERO.SKA"};
        const auto one_below = DiscoverModelMembers(vfs, single, limits);
        Check(one_below.has_value() && HasError((*one_below)[0], ModelMemberErrorCode::ReadFailed),
            "member read is rejected one byte below its exact operation read budget");
    }

    // Cumulative decoder item/output production is also shared rather than reset per child.
    {
        const std::vector<std::string> duplicate{"MODELS/HERO.SKA", "MODELS/HERO.SKA"};
        const auto path_bytes = duplicate[0].size() + duplicate[1].size();
        ModelMemberDiscoveryLimits limits;
        limits.maximum_total_read_bytes = ska_bytes.size() * 2U;
        limits.maximum_total_items = 1U + duplicate.size() + 1U;
        limits.maximum_total_output_bytes = BaseOutputBytes(duplicate.size()) + path_bytes +
                                            sizeof(omega::retail::SkaContainerDescriptor);
        const auto bounded = DiscoverModelMembers(vfs, duplicate, limits);
        Check(bounded.has_value() && (*bounded)[0].outcome.has_value() &&
                  HasError((*bounded)[1], ModelMemberErrorCode::DecodeFailed) &&
                  (*bounded)[1].outcome.error().decode_failure.has_value() &&
                  (*bounded)[1].outcome.error().decode_failure->code ==
                      omega::asset::DecodeErrorCode::LimitExceeded,
            "duplicate decoders share exact operation item and logical-output budgets");
    }

    // Determinism includes normalized identities, variants, indices, and sanitized errors.
    {
        const std::vector<std::string> single{"models/hero.ska"};
        const auto first = DiscoverModelMembers(vfs, single);
        const auto second = DiscoverModelMembers(vfs, single);
        Check(first.has_value() && second.has_value() && *first == *second,
            "model-member discovery is deterministic across identical calls");
    }

    {
        const std::vector<std::string> paths{"models\\hero.skl", "MODELS/CR.SKL"};
        const auto result = DiscoverModelMembers(vfs, paths);
        Check(result.has_value() && result->size() == 2, "SKL candidates are discovered");
        if (result && result->size() == 2)
        {
            const auto* crlf = (*result)[0].outcome
                ? std::get_if<SklMemberSummary>(&*(*result)[0].outcome) : nullptr;
            const auto* cr = (*result)[1].outcome
                ? std::get_if<SklMemberSummary>(&*(*result)[1].outcome) : nullptr;
            Check(crlf && crlf->record_count == 10 && crlf->blank_record_count == 2 &&
                      crlf->padding_bytes == 3 && crlf->input_bytes == skl_bytes.size() &&
                      crlf->logical_text_bytes == skl_bytes.size() - 3 &&
                      (*result)[0].normalized_game_path == "MODELS/HERO.SKL",
                "SKL CRLF and zero padding produce aggregate-only counts");
            Check(cr && cr->record_count == 10 && cr->blank_record_count == 2 &&
                      cr->padding_bytes == 0 && cr->input_bytes == skl_cr_bytes.size() &&
                      cr->logical_text_bytes == skl_cr_bytes.size(),
                "SKL CR and an unterminated final record retain exact byte counts");
        }
        const auto repeated = DiscoverModelMembers(vfs, paths);
        Check(result && repeated && *result == *repeated, "SKL discovery is deterministic");
    }
    {
        const std::vector<std::string> paths{"MODELS/LF.SKL", "MODELS/TOKEN.SKL",
            "MODELS/TAIL.SKL", "MODELS/MIXED.SKL", "MODELS/COUNT.SKL", "MODELS/LONG.SKL",
            "MODELS/HERO.SKL"};
        const auto result = DiscoverModelMembers(vfs, paths);
        Check(result && result->size() == paths.size(), "malformed SKL keeps one result per input");
        if (result && result->size() == paths.size())
        {
            for (std::size_t index = 0; index < 4; ++index)
                Check(HasDecodeError((*result)[index], omega::asset::DecodeErrorCode::Malformed),
                    "invalid SKL text, delimiters and padding report sanitized decoder errors");
            Check(HasDecodeError((*result)[4], omega::asset::DecodeErrorCode::UnsupportedVariant),
                "SKL record count outside the supported family remains unsupported");
            Check(HasDecodeError((*result)[5], omega::asset::DecodeErrorCode::UnsupportedVariant),
                "SKL overlong records retain the decoder's supported-family ceiling");
            Check((*result)[6].outcome.has_value(), "malformed SKL does not stop later discovery");
        }
    }
    {
        const std::vector<std::string> single{"MODELS/HERO.SKL"};
        constexpr std::uint64_t descriptor_items = 11;
        const std::uint64_t descriptor_bytes = sizeof(omega::retail::SklContainerDescriptor) +
            10U * sizeof(omega::retail::SklRecordDescriptor);
        // Each axis is tested independently so one exhausted budget cannot mask another.
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            ModelMemberDiscoveryLimits limits;
            limits.decoder_limits = omega::asset::DecodeLimits{};
            if (axis == 0)
                limits.decoder_limits->maximum_input_bytes = skl_bytes.size();
            else if (axis == 1)
                limits.decoder_limits->maximum_items = descriptor_items;
            else
                limits.decoder_limits->maximum_output_bytes = descriptor_bytes;
            const auto exact = DiscoverModelMembers(vfs, single, limits);
            Check(exact && (*exact)[0].outcome.has_value(), "SKL accepts exact per-decoder budget");
            if (axis == 0)
                --limits.decoder_limits->maximum_input_bytes;
            else if (axis == 1)
                --limits.decoder_limits->maximum_items;
            else
                --limits.decoder_limits->maximum_output_bytes;
            const auto below = DiscoverModelMembers(vfs, single, limits);
            Check(below && (axis == 0
                ? HasError((*below)[0], ModelMemberErrorCode::ReadFailed)
                : HasDecodeError((*below)[0], omega::asset::DecodeErrorCode::LimitExceeded)),
                "SKL rejects one below each per-decoder budget");
        }
        ModelMemberDiscoveryLimits per_file;
        per_file.maximum_read_bytes_per_candidate = skl_bytes.size() - 1;
        const auto below = DiscoverModelMembers(vfs, single, per_file);
        Check(below && HasError((*below)[0], ModelMemberErrorCode::ReadFailed),
            "SKL per-file read ceiling applies before allocation");
        per_file.maximum_read_bytes_per_candidate = skl_bytes.size();
        const auto exact = DiscoverModelMembers(vfs, single, per_file);
        Check(exact && (*exact)[0].outcome.has_value(), "SKL exact per-file read ceiling succeeds");
        ModelMemberDiscoveryLimits widened;
        widened.maximum_read_bytes_per_candidate = std::numeric_limits<std::uint64_t>::max();
        widened.decoder_limits = omega::asset::DecodeLimits{};
        widened.decoder_limits->maximum_input_bytes = std::numeric_limits<std::uint64_t>::max();
        const std::vector<std::string> oversized{"MODELS/OVERSIZED.SKL"};
        const auto capped = DiscoverModelMembers(vfs, oversized, widened);
        Check(capped && HasError((*capped)[0], ModelMemberErrorCode::ReadFailed),
            "SKL input allocation ceiling cannot be widened by caller limits");

        const std::vector<std::string> duplicate{single[0], single[0]};
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            ModelMemberDiscoveryLimits limits;
            if (axis == 0)
                limits.maximum_total_read_bytes = 2U * skl_bytes.size();
            else if (axis == 1)
                limits.maximum_total_items = 1U + duplicate.size() + 2U * descriptor_items;
            else
                limits.maximum_total_output_bytes = BaseOutputBytes(2) +
                    2U * single[0].size() + 2U * descriptor_bytes;
            const auto both = DiscoverModelMembers(vfs, duplicate, limits);
            Check(both && (*both)[0].outcome && (*both)[1].outcome,
                "SKL duplicates accept exact cumulative budget on each axis");
            if (axis == 0)
                --limits.maximum_total_read_bytes;
            else if (axis == 1)
                --limits.maximum_total_items;
            else
                --limits.maximum_total_output_bytes;
            const auto shortfall = DiscoverModelMembers(vfs, duplicate, limits);
            Check(shortfall && (*shortfall)[0].outcome && (axis == 0
                ? HasError((*shortfall)[1], ModelMemberErrorCode::ReadFailed)
                : HasDecodeError((*shortfall)[1], omega::asset::DecodeErrorCode::LimitExceeded)),
                "SKL duplicates reject one below each cumulative budget");
        }
    }

    {
        const auto inventory = InspectMountedModels(vfs, "inventory");
        Check(inventory && inventory->skm == 1 && inventory->ska == 1 && inventory->skas == 1 &&
                  inventory->skl == 1 && inventory->candidates == 5 && inventory->failed == 1 &&
                  inventory->archives == 3 && inventory->archive_failures == 1 &&
                  inventory->archive_skipped == 0 &&
                  !inventory->truncated,
            "mounted inventory counts direct, mixed-case nested models and sanitized failures");
        if (inventory)
            Check(inventory->skm + inventory->ska + inventory->skas + inventory->skl +
                      inventory->failed == inventory->candidates,
                "inventory partitions every candidate into accepted or failed");
        ModelMemberDiscoveryLimits ranged_limits;
        ranged_limits.maximum_total_read_bytes = inventory_hog.size() + skl_bytes.size() - 512U;
        const auto ranged = InspectMountedModels(vfs, "INVENTORY", ranged_limits);
        Check(ranged && ranged->candidates == 5 && ranged->failed == 1 && !ranged->truncated,
            "inventory reads model payloads and archive indexes while skipping unrelated payloads");
        const auto invalid = InspectMountedModels(vfs, "../INVENTORY");
        Check(!invalid && invalid.error().code == ModelMemberErrorCode::InvalidGamePath,
            "inventory rejects invalid prefixes without exposing them");
        omega::vfs::VirtualFileSystem unfrozen;
        const auto unreadable = InspectMountedModels(unfrozen, "");
        Check(!unreadable && unreadable.error().code == ModelMemberErrorCode::ReadFailed,
            "inventory reports enumeration failure on an unfrozen VFS");
        omega::vfs::VirtualFileSystem mounted;
        Check(mounted.MountHog("MOUNTED", root / "INVENTORY" / "DATA.HOG").has_value(),
            "inventory synthetic HOG mounts as a VFS subtree");
        mounted.Freeze();
        const auto mounted_inventory = InspectMountedModels(mounted, "mounted");
        Check(mounted_inventory && mounted_inventory->skm == 1 && mounted_inventory->ska == 1 &&
                  mounted_inventory->skas == 1 && mounted_inventory->candidates == 4 &&
                  mounted_inventory->failed == 1 && mounted_inventory->archives == 2 &&
                  mounted_inventory->archive_failures == 1 && mounted_inventory->archive_skipped == 0 &&
                  !mounted_inventory->truncated,
            "inventory also traverses HOGs exposed through an existing HOG mount");
        omega::vfs::VirtualFileSystem listed;
        Check(listed.MountHog("LISTED", root / "LIST.HOG").has_value(),
            "inventory capped-list fixture mounts");
        listed.Freeze();
        const auto listing_cap = InspectMountedModels(listed, "LISTED");
        Check(!listing_cap && listing_cap.error().code == ModelMemberErrorCode::ReadFailed,
            "inventory reports the VFS listing cap without inventing partial results");
    }
    {
        const std::vector<std::string> cap_paths{
            "CAPS/DEPTH.HOG", "CAPS/VISITS.HOG", "CAPS/INDEXCAP.HOG"};
        for (const auto& path : cap_paths)
        {
            const auto inventory = InspectMountedModels(vfs, path);
            Check(inventory && inventory->truncated && inventory->archive_failures == 0 &&
                      inventory->archive_skipped == 1,
                "inventory marks fixed depth, entry and index caps as skipped rather than failed");
        }
        const auto large = InspectMountedModels(vfs, "CAPS/INDEXES.HOG");
        Check(large && large->archives == 901 && large->archive_failures == 0 &&
                  large->archive_skipped == 0 && large->skl == 1 && !large->truncated,
            "inventory reaches a target after 900 valid nested indexes");
        const auto index_cap = InspectMountedModels(vfs, "CAPS/INDEXCAP.HOG");
        Check(index_cap && index_cap->archives == 2049 && index_cap->archive_skipped == 1 &&
                  index_cap->archive_failures == 0,
            "inventory partitions 2048 successful indexes and one skipped index");
        ModelMemberDiscoveryLimits padding_limit;
        padding_limit.maximum_total_read_bytes = padding_inventory_hog.size();
        const auto padding = InspectMountedModels(vfs, "CAPS/PADDING.HOG", padding_limit);
        Check(padding && padding->archives == 2 && padding->archive_skipped == 1 &&
                  padding->archive_failures == 0 && padding->truncated,
            "budget-denied reads inside HogIndex callbacks count as skipped indexes");
        const auto bad_names = InspectMountedModels(vfs, "CAPS/NAMES.HOG");
        Check(bad_names && bad_names->archives == 2 && bad_names->archive_failures == 1 &&
                  bad_names->archive_skipped == 0 && bad_names->candidates == 1 &&
                  bad_names->failed == 1 && !bad_names->truncated,
            "invalid normalized model and archive names count as failures without payload reads");
        ModelMemberDiscoveryLimits visit_limit;
        visit_limit.maximum_total_items = 3;
        const auto visit_shortfall = InspectMountedModels(vfs, "CAPS/VISITSHORT.HOG", visit_limit);
        Check(visit_shortfall && visit_shortfall->archives == 2 &&
                  visit_shortfall->archive_skipped == 1 && visit_shortfall->archive_failures == 0 &&
                  visit_shortfall->truncated,
            "encountered archive denied its visit is counted as skipped");
        const auto direct = InspectMountedModels(vfs, "INVENTORY/DIRECT.SKL");
        Check(direct && direct->skl == 1 && !direct->truncated,
            "inventory accepts an exact mounted file prefix");
        for (unsigned axis = 0; axis < 5; ++axis)
        {
            ModelMemberDiscoveryLimits limits;
            if (axis == 0) limits.maximum_candidates = 0;
            if (axis == 1) limits.maximum_total_read_bytes = skl_bytes.size() - 1;
            if (axis == 2) limits.maximum_total_items = 2;
            if (axis == 3) limits.maximum_total_output_bytes =
                sizeof(omega::content::MountedModelInventory);
            if (axis == 4) limits.maximum_total_path_bytes = 0;
            const auto inventory = InspectMountedModels(vfs, "INVENTORY/DIRECT.SKL", limits);
            Check(inventory && inventory->truncated && inventory->skl == 0 &&
                      inventory->failed == inventory->candidates,
                "inventory respects independently tightened count, read, item, output and path caps");
        }
        ModelMemberDiscoveryLimits depth_limits;
        depth_limits.decoder_limits = omega::asset::DecodeLimits{};
        depth_limits.decoder_limits->maximum_nesting_depth = 0;
        const auto no_archives = InspectMountedModels(vfs, "INVENTORY/DATA.HOG", depth_limits);
        Check(no_archives && no_archives->truncated && no_archives->archives == 1 &&
                  no_archives->archive_failures == 0 && no_archives->archive_skipped == 1 &&
                  no_archives->candidates == 0,
            "caller can tighten inventory archive depth");
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            ModelMemberDiscoveryLimits limits;
            if (axis == 0)
                limits.maximum_total_read_bytes = skl_bytes.size();
            if (axis == 1)
                limits.maximum_total_items = 1U + 2U + 11U;
            if (axis == 2)
                limits.maximum_total_output_bytes = sizeof(omega::content::MountedModelInventory) +
                    2U * std::string_view("BUDGET/A.SKL").size() +
                    sizeof(omega::retail::SklContainerDescriptor) +
                    10U * sizeof(omega::retail::SklRecordDescriptor);
            const auto shared = InspectMountedModels(vfs, "BUDGET", limits);
            Check(shared && shared->skl == 1 && shared->candidates == 2 && shared->failed == 1 &&
                      shared->truncated,
                "inventory candidates share cumulative read, decoder item and output budgets");
        }
    }

    RunModelNameCoverageTests(root);
    RunModelStreamCoverageTests(root);
    RunModelArrayCoverageTests(root);

    std::filesystem::remove_all(root, error);
    Check(!error, "temporary test directory is removed");
}

namespace
{
struct TestRegistration
{
    TestRegistration() { RunModelMemberSourceTests(); }
};

TestRegistration registration;
} // namespace

int ModelMemberSourceFailureCount()
{
    return failures;
}
