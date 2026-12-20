#include "omega/content/model_member_source.h"

#include "model_stream_reader.h"

#include "omega/archive/hog_archive.h"
#include "omega/content/retail_level_table.h"
#include "omega/retail/ska_container_descriptor.h"
#include "omega/retail/skas_text_envelope_decoder.h"
#include "omega/retail/skl_container_descriptor.h"
#include "omega/retail/skm_container_descriptor.h"

#include <algorithm>
#include <array>
#include <limits>
#include <new>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <utility>

namespace omega::content
{
namespace
{
enum class ModelMemberKind : std::uint8_t
{
    Skm,
    Ska,
    Skas,
    Skl,
};

struct Usage
{
    std::uint64_t items = 0;
    std::uint64_t output_bytes = 0;
};

struct DecodedMember
{
    ModelMemberSummary summary;
    Usage usage;
};

[[nodiscard]] ModelMemberError Error(
    const ModelMemberErrorCode code,
    const std::optional<asset::DecodeError>& decode_error = std::nullopt)
{
    std::optional<ModelMemberDecodeFailure> failure;
    if (decode_error.has_value())
    {
        failure = ModelMemberDecodeFailure{
            .code = decode_error->code,
            .byte_offset = decode_error->byte_offset,
        };
    }
    return ModelMemberError{
        .code = code,
        .decode_failure = failure,
    };
}

[[nodiscard]] bool Add(
    const std::uint64_t left, const std::uint64_t right, std::uint64_t& result) noexcept
{
    if (right > std::numeric_limits<std::uint64_t>::max() - left)
        return false;
    result = left + right;
    return true;
}

[[nodiscard]] bool Multiply(
    const std::uint64_t left, const std::uint64_t right, std::uint64_t& result) noexcept
{
    if (left != 0 && right > std::numeric_limits<std::uint64_t>::max() / left)
        return false;
    result = left * right;
    return true;
}

[[nodiscard]] bool HasSuffix(const std::string& normalized_path, const std::string_view suffix)
{
    if (normalized_path.size() < suffix.size())
        return false;
    for (std::size_t index = 0; index < suffix.size(); ++index)
    {
        char value = normalized_path[normalized_path.size() - suffix.size() + index];
        if (value >= 'a' && value <= 'z')
            value = static_cast<char>(value - 'a' + 'A');
        if (value != suffix[index])
            return false;
    }
    return true;
}

[[nodiscard]] std::optional<ModelMemberKind> ClassifySuffix(const std::string& normalized_path)
{
    if (HasSuffix(normalized_path, ".SKAS"))
        return ModelMemberKind::Skas;
    if (HasSuffix(normalized_path, ".SKM"))
        return ModelMemberKind::Skm;
    if (HasSuffix(normalized_path, ".SKA"))
        return ModelMemberKind::Ska;
    if (HasSuffix(normalized_path, ".SKL"))
        return ModelMemberKind::Skl;
    return std::nullopt;
}

[[nodiscard]] asset::DecodeLimits OrdinaryLimits(const ModelMemberKind kind)
{
    if (kind == ModelMemberKind::Skas)
        return retail::DefaultSkasDecodeLimits();
    return {};
}

[[nodiscard]] asset::DecodeLimits TightenedDecoderLimits(const ModelMemberKind kind,
    const ModelMemberDiscoveryLimits& operation_limits, const std::uint64_t remaining_read_bytes,
    const std::uint64_t remaining_output_bytes, const std::uint64_t remaining_items)
{
    auto effective = OrdinaryLimits(kind);
    if (operation_limits.decoder_limits.has_value())
    {
        const asset::DecodeLimits& requested = *operation_limits.decoder_limits;
        effective.maximum_input_bytes =
            std::min(effective.maximum_input_bytes, requested.maximum_input_bytes);
        effective.maximum_output_bytes =
            std::min(effective.maximum_output_bytes, requested.maximum_output_bytes);
        effective.maximum_scratch_bytes =
            std::min(effective.maximum_scratch_bytes, requested.maximum_scratch_bytes);
        effective.maximum_items = std::min(effective.maximum_items, requested.maximum_items);
        effective.maximum_string_bytes =
            std::min(effective.maximum_string_bytes, requested.maximum_string_bytes);
        effective.maximum_nesting_depth =
            std::min(effective.maximum_nesting_depth, requested.maximum_nesting_depth);
    }
    effective.maximum_input_bytes = std::min(
        {effective.maximum_input_bytes, operation_limits.maximum_read_bytes_per_candidate,
            remaining_read_bytes});
    effective.maximum_output_bytes =
        std::min(effective.maximum_output_bytes, remaining_output_bytes);
    effective.maximum_items = std::min(effective.maximum_items, remaining_items);
    return effective;
}

// The list grammar caps a line at 29 bytes. A longer filename stem cannot
// match a token. Fixed keys make the transient index charge independent of
// allocator capacity, and no source string or payload survives the call.
using NameKey = std::array<char, 29>;
struct Query
{
    NameKey key{};
    bool first_in_list = false;
};

enum class StreamMatch : std::uint8_t { None, Complete, CountAgreement };

[[nodiscard]] StreamMatch CheckStream(const std::span<const std::byte> bytes,
    const std::uint8_t secondary) noexcept
{
    const auto layout = model_stream::ReadLayout(bytes);
    if (!layout)
        return StreamMatch::None;
    std::size_t agreements = 0;
    for (std::size_t i = 0; i < layout->used; ++i)
        if (layout->arrays[i].count == secondary)
            ++agreements;
    return agreements >= 2U ? StreamMatch::CountAgreement : StreamMatch::Complete;
}

struct StreamTotals
{
    ModelStreamCoverage counts{};
    std::array<std::uint64_t, 4> matching_members{};
    std::array<std::uint64_t, 4> other_members{};
    std::uint64_t direct_only_members = 0;

    // The validated spans contain 4..55 blocks of 16 bytes. Walk only the
    // three fixed starts. Keep local hits so one member with repeated chunks
    // can contribute at most once per side of each disclosure test.
    void Observe(const std::span<const std::byte> bytes,
        const retail::SkmContainerDescriptor& descriptor) noexcept
    {
        std::array<std::uint64_t, 4> hits{};
        for (const auto& chunk : descriptor.chunks)
        {
            const auto region = chunk.payload_region;
            const auto data = bytes.subspan(static_cast<std::size_t>(region.offset),
                static_cast<std::size_t>(region.size));
            const auto n = chunk.observed_secondary_count;
            const auto direct = CheckStream(data, n);
            hits[0] += direct != StreamMatch::None;
            hits[1] += CheckStream(data.subspan(4U), n) != StreamMatch::None;
            hits[2] += CheckStream(data.subspan(16U), n) != StreamMatch::None;
            hits[3] += direct == StreamMatch::CountAgreement;
        }
        const auto size = descriptor.chunks.size();
        for (std::size_t i = 0; i < hits.size(); ++i)
        {
            matching_members[i] += hits[i] != 0U;
            other_members[i] += hits[i] < size;
        }
        direct_only_members += hits[0] > hits[3];
        ++counts.members;
        counts.chunks += size;
        counts.direct += hits[0];
        counts.after_word += hits[1];
        counts.after_block += hits[2];
        counts.count_agreement += hits[3];
    }

    [[nodiscard]] bool Suppress() const noexcept
    {
        constexpr std::uint64_t minimum = 32U;
        const auto small = [](const std::uint64_t n) { return n != 0U && n < minimum; };
        return counts.members < minimum || small(direct_only_members) ||
            std::ranges::any_of(matching_members, small) ||
            std::ranges::any_of(other_members, small);
    }
};

struct ArrayTotals
{
    ModelArrayCoverage counts{};
    // A member can support several different combinations, but never
    // contributes more than once to any one of the 32 possible outcomes.
    std::array<std::uint64_t, 32> contributors{};

    [[nodiscard]] bool Observe(const std::span<const std::byte> bytes,
        const retail::SkmContainerDescriptor& descriptor) noexcept
    {
        std::array<bool, 32> seen{};
        for (const auto& chunk : descriptor.chunks)
        {
            const auto region = chunk.payload_region;
            if (region.offset > bytes.size() || region.size > bytes.size() - region.offset)
                return false;
            const auto data = bytes.subspan(static_cast<std::size_t>(region.offset),
                static_cast<std::size_t>(region.size));
            const auto layout = model_stream::ReadLayout(data);
            if (!layout)
            {
                seen[0] = true;
                continue;
            }
            const auto secondary = chunk.observed_secondary_count;
            const auto pairs = model_stream::FindPairs(*layout, secondary);
            bool unique_plus_two = false;
            bool area = false;
            if (pairs.unique)
            {
                const auto rows = model_stream::ReadRows(data,
                    layout->arrays[pairs.unique->three], layout->arrays[pairs.unique->two]);
                if (!rows)
                    return false;
                unique_plus_two = rows->count == secondary + 2U;
                area = model_stream::HasSharedArea(*rows);
            }
            counts.paired += pairs.paired;
            counts.plus_two += pairs.plus_two;
            counts.level_pair += pairs.unique.has_value();
            counts.level_plus_two += unique_plus_two;
            counts.nondegenerate += area;
            const unsigned outcome = (pairs.paired ? 1U : 0U) | (pairs.plus_two ? 2U : 0U) |
                (pairs.unique ? 4U : 0U) | (unique_plus_two ? 8U : 0U) | (area ? 16U : 0U);
            seen[outcome] = true;
        }
        for (std::size_t i = 0; i < seen.size(); ++i)
            contributors[i] += seen[i];
        ++counts.members;
        counts.chunks += descriptor.chunks.size();
        return true;
    }

    [[nodiscard]] bool Suppress() const noexcept
    {
        constexpr std::uint64_t minimum = 32U;
        return counts.members < minimum || std::ranges::any_of(contributors,
            [](std::uint64_t n) { return n != 0U && n < minimum; });
    }
};

// During binary checks the key vectors stay empty. The borrowed counter
// belongs to the current operation and outlives each scope walk.
struct ScopeProbe
{
    StreamTotals* streams = nullptr;
    ArrayTotals* arrays = nullptr;
    std::vector<NameKey> models;
    std::vector<Query> queries;
    bool present = false;

    [[nodiscard]] bool CompareNames() const noexcept { return !streams && !arrays; }
};

[[nodiscard]] std::optional<NameKey> FoldKey(std::string_view text) noexcept
{
    NameKey key{};
    if (text.empty() || text.size() > key.size())
        return std::nullopt;
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        char c = text[i];
        if (c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return std::nullopt;
        key[i] = c;
    }
    return key;
}

// Account for all lookup entries of a member before retaining the first.
[[nodiscard]] bool ChargeKeys(std::uint64_t count, std::size_t entry_bytes,
    const asset::DecodeLimits& limits, Usage& usage) noexcept
{
    std::uint64_t bytes = 0;
    return Multiply(count, entry_bytes, bytes) &&
           Add(usage.items, count, usage.items) && usage.items <= limits.maximum_items &&
           Add(usage.output_bytes, bytes, usage.output_bytes) &&
           usage.output_bytes <= limits.maximum_output_bytes;
}

[[nodiscard]] std::expected<DecodedMember, ModelMemberError> DecodeMember(
    const ModelMemberKind kind, const std::vector<std::byte>& bytes,
    const asset::DecodeLimits& limits, ScopeProbe* probe = nullptr,
    std::string_view basename = {})
{
    switch (kind)
    {
        case ModelMemberKind::Skm:
        {
            auto result = retail::InspectSkmContainer(bytes, limits);
            if (!result)
                return std::unexpected(Error(ModelMemberErrorCode::DecodeFailed, result.error()));

            std::uint64_t chunk_bytes = 0;
            std::uint64_t output_bytes = sizeof(retail::SkmContainerDescriptor);
            if (!Multiply(result->chunks.size(), sizeof(retail::SkmChunkDescriptor), chunk_bytes) ||
                !Add(output_bytes, chunk_bytes, output_bytes))
            {
                return std::unexpected(Error(ModelMemberErrorCode::LimitExceeded));
            }
            Usage usage{1U + result->chunks.size(), output_bytes};
            if (probe && probe->streams)
                probe->streams->Observe(bytes, *result);
            else if (probe && probe->arrays)
            {
                if (!probe->arrays->Observe(bytes, *result))
                    return std::unexpected(Error(ModelMemberErrorCode::DecodeFailed));
            }
            else if (probe && basename.size() > 4U)
            {
                // ClassifySuffix already established the terminal extension.
                const auto slash = basename.rfind('/');
                if (slash != std::string_view::npos)
                    basename.remove_prefix(slash + 1U);
                basename.remove_suffix(4U);
                if (const auto key = FoldKey(basename))
                {
                    if (!ChargeKeys(1U, sizeof(NameKey), limits, usage))
                        return std::unexpected(Error(ModelMemberErrorCode::LimitExceeded));
                    probe->models.push_back(*key);
                }
            }
            return DecodedMember{
                .summary = SkmMemberSummary{
                    .format_version = result->format_version,
                    .chunk_count = static_cast<std::uint32_t>(result->chunks.size()),
                    .observed_logical_bytes = result->logical_extent.observed_bytes,
                    .input_bytes = result->logical_extent.input_bytes,
                },
                .usage = usage,
            };
        }
        case ModelMemberKind::Ska:
        {
            auto result = retail::InspectSkaContainer(bytes, limits);
            if (!result)
                return std::unexpected(Error(ModelMemberErrorCode::DecodeFailed, result.error()));
            return DecodedMember{
                .summary = SkaMemberSummary{
                    .format_version = result->format_version,
                    .observed_word_0x04 = result->observed_word_0x04,
                    .observed_word_0x08 = result->observed_word_0x08,
                    .observed_word_0x10 = result->observed_word_0x10,
                    .observed_logical_bytes = result->logical_extent.observed_bytes,
                    .input_bytes = result->logical_extent.input_bytes,
                },
                .usage = Usage{
                    .items = 1,
                    .output_bytes = sizeof(retail::SkaContainerDescriptor),
                },
            };
        }
        case ModelMemberKind::Skl:
        {
            auto result = retail::InspectSklContainer(bytes, limits);
            if (!result)
                return std::unexpected(Error(ModelMemberErrorCode::DecodeFailed, result.error()));

            std::uint64_t record_bytes = 0;
            std::uint64_t output_bytes = sizeof(retail::SklContainerDescriptor);
            if (!Multiply(result->records.size(), sizeof(retail::SklRecordDescriptor), record_bytes) ||
                !Add(output_bytes, record_bytes, output_bytes))
            {
                return std::unexpected(Error(ModelMemberErrorCode::LimitExceeded));
            }
            // Only the optional name lookup retains any folded keys. A
            // validated list has exactly one dotted marker and at most 60 rows.
            std::uint32_t blank_records = 0;
            for (const auto& record : result->records)
                blank_records += record.token_region.size == 0 ? 1U : 0U;
            Usage usage{1U + result->records.size(), output_bytes};
            if (probe && probe->CompareNames())
            {
                const auto eligible = result->records.size() - blank_records - 1U;
                if (!ChargeKeys(eligible, sizeof(Query), limits, usage))
                    return std::unexpected(Error(ModelMemberErrorCode::LimitExceeded));
                bool first = true;
                const auto text = std::string_view(
                    reinterpret_cast<const char*>(bytes.data()), bytes.size());
                for (const auto& record : result->records)
                {
                    const auto region = record.token_region;
                    if (region.size == 0)
                        continue;
                    const auto token = text.substr(static_cast<std::size_t>(region.offset),
                        static_cast<std::size_t>(region.size));
                    if (token.find('.') != std::string_view::npos)
                        continue;
                    const auto key = FoldKey(token);
                    if (!key)
                        return std::unexpected(Error(ModelMemberErrorCode::DecodeFailed));
                    probe->queries.push_back({*key, first});
                    first = false;
                }
            }
            return DecodedMember{
                .summary = SklMemberSummary{
                    .record_count = static_cast<std::uint32_t>(result->records.size()),
                    .blank_record_count = blank_records,
                    .padding_bytes = result->logical_extent.input_bytes -
                                     result->logical_extent.observed_bytes,
                    .logical_text_bytes = result->logical_extent.observed_bytes,
                    .input_bytes = result->logical_extent.input_bytes,
                },
                .usage = usage,
            };
        }
        case ModelMemberKind::Skas:
        {
            auto result = retail::DecodeSkasTextEnvelope(bytes, limits);
            if (!result)
                return std::unexpected(Error(ModelMemberErrorCode::DecodeFailed, result.error()));

            std::uint64_t line_bytes = 0;
            std::uint64_t output_bytes = sizeof(asset::SkasTextEnvelopeIR);
            if (!Multiply(result->lines.size(), sizeof(asset::SkasOpaqueTextLineIR), line_bytes) ||
                !Add(output_bytes, result->logical_text.size(), output_bytes) ||
                !Add(output_bytes, line_bytes, output_bytes))
            {
                return std::unexpected(Error(ModelMemberErrorCode::LimitExceeded));
            }
            return DecodedMember{
                .summary = SkasMemberSummary{
                    .line_count = static_cast<std::uint32_t>(result->lines.size()),
                    .blank_line_count = result->blank_line_count,
                    .single_colon_line_count = result->single_colon_line_count,
                    .padding_bytes = result->padding_bytes,
                    .logical_text_bytes = result->logical_text.size(),
                    .input_bytes = bytes.size(),
                },
                .usage = Usage{
                    .items = 1U + result->lines.size(),
                    .output_bytes = output_bytes,
                },
            };
        }
    }
    return std::unexpected(Error(ModelMemberErrorCode::UnrecognizedSuffix));
}
// Per-call ownership of counters only; files and source paths are borrowed synchronously. No
// thread affinity beyond the frozen VFS contract. Recursive indexes own their directories and
// live at most four frames; model payloads are allocated one at a time after size preflight.
class MountedInventoryWalker
{
public:
    static constexpr std::size_t kMaximumListedEntries = 4096;
    static constexpr std::uint64_t kMaximumVisits = 65'536;
    static constexpr std::uint64_t kMaximumIndexes = 2048;
    static constexpr std::uint64_t kMaximumReadOperations = 16'384;
    static constexpr std::uint64_t kMaximumIndexBytes = 32ULL * 1024ULL * 1024ULL;
    static constexpr std::uint32_t kMaximumDepth = 4;

    const vfs::VirtualFileSystem& files;
    const ModelMemberDiscoveryLimits& limits;
    ScopeProbe* probe = nullptr;
    MountedModelInventory result;
    std::uint64_t read_bytes = 0;
    std::uint64_t output_bytes = sizeof(MountedModelInventory);
    std::uint64_t items = 1;
    std::uint64_t path_bytes = 0;
    std::uint64_t visits = 0;
    std::uint64_t indexes = 0;
    std::uint64_t read_operations = 0;
    std::uint64_t budget_denied_reads = 0;
    std::uint64_t index_bytes = 0;

    struct Source
    {
        MountedInventoryWalker& walker;
        std::string_view path;
    };

    // Inventories use all four families. Coverage checks only validate
    // participating members, so unrelated formats cannot abort a check.
    [[nodiscard]] std::optional<ModelMemberKind> Candidate(const std::string& name) const
    {
        const auto kind = ClassifySuffix(name);
        if (probe && kind != ModelMemberKind::Skm &&
            (!probe->CompareNames() || kind != ModelMemberKind::Skl))
            return std::nullopt;
        return kind;
    }

    // The source/path are borrowed only through this synchronous operation; output belongs to
    // the caller. Charge attempted reads as well as successes to bound failing-source work.
    [[nodiscard]] bool Read(Source& source, const std::uint64_t offset,
        const std::span<std::byte> output)
    {
        if (read_operations >= kMaximumReadOperations ||
            output.size() > limits.maximum_read_bytes_per_candidate ||
            output.size() > limits.maximum_total_read_bytes - read_bytes)
        {
            result.truncated = true;
            ++budget_denied_reads;
            return false;
        }
        ++read_operations;
        read_bytes += output.size();
        return files.ReadRange(source.path, offset, output).has_value();
    }

    [[nodiscard]] bool Visit(const std::string_view path)
    {
        if (visits >= kMaximumVisits || items >= limits.maximum_total_items ||
            path.size() > limits.maximum_total_path_bytes - path_bytes ||
            path.size() > limits.maximum_total_output_bytes - output_bytes)
        {
            result.truncated = true;
            return false;
        }
        ++visits;
        ++items;
        path_bytes += path.size();
        output_bytes += path.size();
        return true;
    }

    // Allocation-free accounting for the encountered entry that could not be visited. Entries
    // after it remain unknown; traversing them would defeat the visit ceiling.
    void RecordUnvisited(const std::string& name)
    {
        if (HasSuffix(name, ".HOG"))
        {
            ++result.archives;
            ++result.archive_skipped;
        }
    }

    void RecordInvalidName(const std::string& name)
    {
        if (HasSuffix(name, ".HOG"))
        {
            ++result.archives;
            ++result.archive_failures;
        }
        else if (Candidate(name))
        {
            if (result.candidates < limits.maximum_candidates)
            {
                ++result.candidates;
                ++result.failed;
            }
            else
                result.truncated = true;
        }
    }

    void ArchiveFailed()
    {
        --result.archive_skipped;
        ++result.archive_failures;
    }

    // All offsets remain relative to the root VFS file. HogIndex validates member ranges;
    // checked addition below avoids wrapping the nested absolute offset (no unchecked indexing).
    void Inspect(Source& source, const std::uint64_t root_size, const std::uint64_t offset,
        const std::uint64_t size, const std::string& normalized_name, const std::uint32_t depth)
    {
        const auto kind = Candidate(normalized_name);
        if (kind)
        {
            if (result.candidates >= limits.maximum_candidates)
            {
                result.truncated = true;
                return;
            }
            ++result.candidates;
            ++result.failed;
            const auto decoder_limits = TightenedDecoderLimits(*kind, limits,
                limits.maximum_total_read_bytes - read_bytes,
                limits.maximum_total_output_bytes - output_bytes,
                limits.maximum_total_items - items);
            if (size > decoder_limits.maximum_input_bytes ||
                size > std::numeric_limits<std::size_t>::max())
            {
                result.truncated = true;
                return;
            }
            std::vector<std::byte> payload(static_cast<std::size_t>(size));
            if (!Read(source, offset, payload))
                return;
            const auto decoded = DecodeMember(*kind, payload, decoder_limits, probe, normalized_name);
            if (!decoded)
            {
                if (decoded.error().code == ModelMemberErrorCode::LimitExceeded ||
                    (decoded.error().decode_failure && decoded.error().decode_failure->code ==
                        asset::DecodeErrorCode::LimitExceeded))
                    result.truncated = true;
                return;
            }
            if (decoded->usage.items > limits.maximum_total_items - items ||
                decoded->usage.output_bytes > limits.maximum_total_output_bytes - output_bytes)
            {
                result.truncated = true;
                return;
            }
            items += decoded->usage.items;
            output_bytes += decoded->usage.output_bytes;
            --result.failed;
            switch (*kind)
            {
                case ModelMemberKind::Skm: ++result.skm; break;
                case ModelMemberKind::Ska: ++result.ska; break;
                case ModelMemberKind::Skas: ++result.skas; break;
                case ModelMemberKind::Skl: ++result.skl; break;
            }
            return;
        }
        if (!HasSuffix(normalized_name, ".HOG"))
            return;
        ++result.archives;
        // A bounded/exception-shortened attempt remains skipped until a read/parse failure or
        // a completed index establishes its outcome. This preserves the aggregate partition.
        ++result.archive_skipped;
        const auto depth_limit = limits.decoder_limits
            ? std::min(kMaximumDepth, limits.decoder_limits->maximum_nesting_depth)
            : kMaximumDepth;
        const auto archive_limit = depth == 0U ? limits.maximum_hog_directory_bytes :
            limits.maximum_nested_hog_bytes;
        if (depth >= depth_limit || indexes >= kMaximumIndexes ||
            archive_limit < 0x14U || (depth != 0U && size > archive_limit))
        {
            result.truncated = true;
            return;
        }
        ++indexes;
        if (size < 0x14U)
        {
            ArchiveFailed();
            return;
        }
        std::array<std::byte, 0x14> header{};
        const auto denied_before_header = budget_denied_reads;
        if (!Read(source, offset, header))
        {
            if (budget_denied_reads == denied_before_header)
                ArchiveFailed();
            return;
        }
        const auto word = [&header](const std::size_t start) {
            std::uint32_t value = 0;
            for (unsigned shift = 0; shift < 32; shift += 8)
                value |= std::to_integer<std::uint32_t>(header[start + shift / 8U]) << shift;
            return value;
        };
        const std::uint64_t count = word(4);
        const std::uint64_t directory_bytes = word(16);
        // Open/OpenRange rereads the header and then the directory. Reject known read shortfalls
        // before its directory vector is allocated. Padding validation remains callback-bounded.
        if (directory_bytes > archive_limit || directory_bytes > limits.maximum_read_bytes_per_candidate ||
            directory_bytes + header.size() > limits.maximum_total_read_bytes - read_bytes ||
            kMaximumReadOperations - read_operations < 2)
        {
            result.truncated = true;
            return;
        }
        // Conservative cumulative index allocation accounting includes the directory prefix,
        // temporary name/offset tables and final entry vector, before HogIndex allocates them.
        const std::uint64_t index_cost = 2U * directory_bytes + count *
            (sizeof(archive::HogEntry) + sizeof(std::string) + sizeof(std::uint32_t)) +
            sizeof(archive::HogIndex) + sizeof(std::uint32_t);
        if (count > kMaximumVisits - visits || count > limits.maximum_total_items - items ||
            index_cost > kMaximumIndexBytes - index_bytes ||
            index_cost > limits.maximum_total_output_bytes - output_bytes ||
            directory_bytes > limits.maximum_total_path_bytes - path_bytes)
        {
            result.truncated = true;
            return;
        }
        index_bytes += index_cost;
        output_bytes += index_cost;
        items += count;
        const archive::HogReadSource read_source{
            .size = root_size,
            .context = &source,
            .read_exact = [](void* raw, const std::uint64_t position,
                             const std::span<std::byte> output) -> std::expected<void, std::string> {
                auto& context = *static_cast<Source*>(raw);
                if (!context.walker.Read(context, position, output))
                    return std::unexpected("inventory range read failed");
                return {};
            },
        };
        const auto denied_before_index = budget_denied_reads;
        auto index = depth == 0 ? archive::HogIndex::Open(read_source)
            : archive::HogIndex::OpenRange(read_source,
                archive::HogFileRange{.offset = offset, .size = size}, archive_limit);
        if (!index)
        {
            if (budget_denied_reads == denied_before_index)
                ArchiveFailed();
            return;
        }
        --result.archive_skipped;
        for (const auto& entry : index->entries())
        {
            if (!Visit(entry.name))
            {
                RecordUnvisited(entry.name);
                break;
            }
            const auto normalized = vfs::NormalizeGamePath(entry.name);
            if (!normalized)
            {
                RecordInvalidName(entry.name);
                continue;
            }
            std::uint64_t member_offset = 0;
            if (!Add(offset, entry.offset, member_offset))
            {
                result.truncated = true;
                break;
            }
            Inspect(source, root_size, member_offset, entry.size, *normalized, depth + 1);
        }
    }
};
} // namespace

std::expected<std::vector<ModelMemberResult>, ModelMemberError> DiscoverModelMembers(
    const vfs::VirtualFileSystem& file_system,
    const std::span<const std::string> candidate_game_paths,
    ModelMemberDiscoveryLimits limits)
{
    limits.maximum_candidates =
        std::min(limits.maximum_candidates, kMaximumModelMemberCandidates);
    limits.maximum_total_read_bytes =
        std::min(limits.maximum_total_read_bytes, kMaximumModelMemberReadBytes);
    limits.maximum_total_output_bytes =
        std::min(limits.maximum_total_output_bytes, kMaximumModelMemberOutputBytes);
    limits.maximum_total_path_bytes =
        std::min(limits.maximum_total_path_bytes, kMaximumModelMemberPathBytes);
    limits.maximum_total_items =
        std::min(limits.maximum_total_items, kMaximumModelMemberItems);
    limits.maximum_read_bytes_per_candidate = std::min(
        limits.maximum_read_bytes_per_candidate, kMaximumModelMemberReadBytesPerCandidate);

    if (candidate_game_paths.size() > limits.maximum_candidates)
        return std::unexpected(Error(ModelMemberErrorCode::TooManyCandidates));

    std::uint64_t result_bytes = 0;
    std::uint64_t output_used = sizeof(std::vector<ModelMemberResult>);
    std::uint64_t items_used = 1;
    if (!Multiply(candidate_game_paths.size(), sizeof(ModelMemberResult), result_bytes) ||
        !Add(output_used, result_bytes, output_used) ||
        !Add(items_used, candidate_game_paths.size(), items_used) ||
        output_used > limits.maximum_total_output_bytes ||
        items_used > limits.maximum_total_items)
    {
        return std::unexpected(Error(ModelMemberErrorCode::LimitExceeded));
    }

    std::uint64_t read_used = 0;
    std::uint64_t path_used = 0;
    std::vector<ModelMemberResult> results;
    results.reserve(candidate_game_paths.size());
    for (std::size_t candidate_index = 0; candidate_index < candidate_game_paths.size();
         ++candidate_index)
    {
        ModelMemberResult entry{
            .candidate_index = candidate_index,
            .normalized_game_path = std::nullopt,
            .outcome = std::unexpected(Error(ModelMemberErrorCode::InvalidGamePath)),
        };

        auto normalized = vfs::NormalizeGamePath(candidate_game_paths[candidate_index]);
        if (!normalized)
        {
            results.push_back(std::move(entry));
            continue;
        }

        std::uint64_t next_path_used = 0;
        std::uint64_t next_output_used = 0;
        if (!Add(path_used, normalized->size(), next_path_used) ||
            !Add(output_used, normalized->size(), next_output_used) ||
            next_path_used > limits.maximum_total_path_bytes ||
            next_output_used > limits.maximum_total_output_bytes)
        {
            entry.outcome = std::unexpected(Error(ModelMemberErrorCode::LimitExceeded));
            results.push_back(std::move(entry));
            continue;
        }
        path_used = next_path_used;
        output_used = next_output_used;
        entry.normalized_game_path = std::move(*normalized);

        const auto kind = ClassifySuffix(*entry.normalized_game_path);
        if (!kind.has_value())
        {
            entry.outcome = std::unexpected(Error(ModelMemberErrorCode::UnrecognizedSuffix));
            results.push_back(std::move(entry));
            continue;
        }

        const std::uint64_t remaining_read_bytes = limits.maximum_total_read_bytes - read_used;
        const std::uint64_t remaining_output_bytes = limits.maximum_total_output_bytes - output_used;
        const std::uint64_t remaining_items = limits.maximum_total_items - items_used;
        const asset::DecodeLimits decoder_limits = TightenedDecoderLimits(
            *kind, limits, remaining_read_bytes, remaining_output_bytes, remaining_items);

        auto bytes = file_system.Read(
            *entry.normalized_game_path, decoder_limits.maximum_input_bytes);
        if (!bytes)
        {
            entry.outcome = std::unexpected(Error(ModelMemberErrorCode::ReadFailed));
            results.push_back(std::move(entry));
            continue;
        }
        if (!Add(read_used, bytes->size(), read_used))
        {
            entry.outcome = std::unexpected(Error(ModelMemberErrorCode::LimitExceeded));
            results.push_back(std::move(entry));
            continue;
        }

        auto decoded = DecodeMember(*kind, *bytes, decoder_limits);
        if (!decoded)
        {
            entry.outcome = std::unexpected(decoded.error());
            results.push_back(std::move(entry));
            continue;
        }

        if (!Add(items_used, decoded->usage.items, items_used) ||
            !Add(output_used, decoded->usage.output_bytes, output_used) ||
            items_used > limits.maximum_total_items ||
            output_used > limits.maximum_total_output_bytes)
        {
            entry.outcome = std::unexpected(Error(ModelMemberErrorCode::LimitExceeded));
            results.push_back(std::move(entry));
            continue;
        }
        entry.outcome = std::move(decoded->summary);
        results.push_back(std::move(entry));
    }
    return results;
}

namespace
{
std::expected<MountedModelInventory, vfs::VfsListingFailure> WalkScope(
    const vfs::VirtualFileSystem& files, const std::string_view prefix,
    ModelMemberDiscoveryLimits limits, ScopeProbe* probe, std::uint64_t& remaining_reads)
{
    if (!files.frozen())
        return std::unexpected(vfs::VfsListingFailure::Source);
    if (!prefix.empty() && !vfs::NormalizeGamePath(prefix))
        return std::unexpected(vfs::VfsListingFailure::InvalidPrefix);
    limits.maximum_candidates = std::min(limits.maximum_candidates, kMaximumModelMemberCandidates);
    limits.maximum_total_read_bytes = std::min(limits.maximum_total_read_bytes, remaining_reads);
    limits.maximum_total_output_bytes =
        std::min(limits.maximum_total_output_bytes, kMaximumModelMemberOutputBytes);
    limits.maximum_total_path_bytes =
        std::min(limits.maximum_total_path_bytes, kMaximumModelMemberPathBytes);
    limits.maximum_total_items = std::min(limits.maximum_total_items, kMaximumModelMemberItems);
    limits.maximum_read_bytes_per_candidate = std::min(
        limits.maximum_read_bytes_per_candidate, kMaximumModelMemberReadBytesPerCandidate);
    limits.maximum_hog_directory_bytes =
        std::min(limits.maximum_hog_directory_bytes, kMaximumModelMemberReadBytesPerCandidate);
    limits.maximum_nested_hog_bytes =
        std::min(limits.maximum_nested_hog_bytes, kMaximumModelMemberReadBytesPerCandidate);
    MountedInventoryWalker walker{.files = files, .limits = limits, .probe = probe};
    if (probe)
    {
        walker.output_bytes += sizeof(ScopeProbe);
        if (probe->streams)
            walker.output_bytes += sizeof(StreamTotals);
        if (probe->arrays)
            walker.output_bytes += sizeof(ArrayTotals);
        ++walker.items;
    }
    if (limits.maximum_total_output_bytes < walker.output_bytes ||
        limits.maximum_total_items < walker.items)
    {
        walker.result.truncated = true;
        return walker.result;
    }
    try
    {
        const auto entries = files.ListFileEntriesChecked(
            prefix, MountedInventoryWalker::kMaximumListedEntries);
        if (!entries)
            return std::unexpected(entries.error().code);
        for (const auto& entry : *entries)
        {
            if (probe)
            {
                // A file exactly equal to the directory prefix is not a scope.
                if (entry.game_path.size() <= prefix.size() ||
                    entry.game_path[prefix.size()] != '/')
                    continue;
                probe->present = true;
            }
            if (!walker.Visit(entry.game_path))
            {
                walker.RecordUnvisited(entry.game_path);
                break;
            }
            MountedInventoryWalker::Source source{.walker = walker, .path = entry.game_path};
            walker.Inspect(source, entry.byte_size, 0, entry.byte_size, entry.game_path, 0);
        }
    }
    catch (const std::bad_alloc&)
    {
        if (probe)
            throw;
        walker.result.truncated = true;
    }
    catch (const std::length_error&)
    {
        if (probe)
            throw;
        walker.result.truncated = true;
    }
    remaining_reads -= walker.read_bytes;
    return walker.result;
}

struct NameTotals
{
    ModelNameCoverage counts{};
    std::uint32_t lists = 0;
    std::array<std::uint32_t, 3> contributors{};

    // Each nonzero category needs the minimum number of contributing
    // members independently, even if a single member repeats one token.
    [[nodiscard]] bool Suppress() const noexcept
    {
        constexpr std::uint32_t minimum = 32U;
        return lists < minimum || std::any_of(contributors.begin(), contributors.end(),
            [](std::uint32_t n) { return n != 0U && n < minimum; });
    }

    void Resolve(const ScopeProbe& scope, std::span<const NameKey> shared)
    {
        const auto matches = [](std::span<const NameKey> keys, const NameKey& query) {
            const auto [begin, end] = std::equal_range(keys.begin(), keys.end(), query);
            return end - begin;
        };
        std::array<bool, 3> seen{};
        for (const Query& query : scope.queries)
        {
            if (query.first_in_list)
            {
                ++lists;
                seen = {};
            }
            const auto found = matches(scope.models, query.key) + matches(shared, query.key);
            ++counts.queries;
            if (found == 0)
                ++counts.unmatched;
            else if (found == 1)
                ++counts.unique;
            else
                ++counts.ambiguous;
            const std::size_t category = found == 0 ? 0U : found == 1 ? 1U : 2U;
            if (!seen[category])
            {
                ++contributors[category];
                seen[category] = true;
            }
        }
    }
};
} // namespace

std::expected<MountedModelInventory, ModelMemberError> InspectMountedModels(
    const vfs::VirtualFileSystem& files, const std::string_view prefix,
    ModelMemberDiscoveryLimits limits)
{
    auto remaining = kMaximumModelMemberReadBytes;
    const auto report = WalkScope(files, prefix, limits, nullptr, remaining);
    if (!report)
        return std::unexpected(Error(report.error() == vfs::VfsListingFailure::InvalidPrefix
            ? ModelMemberErrorCode::InvalidGamePath : ModelMemberErrorCode::ReadFailed));
    return *report;
}

namespace
{
// All reports must walk exactly the same source scopes, under the same
// ceilings, with identical failure handling and no partial publication.
template <typename Totals>
auto InspectCoverage(
    const vfs::VirtualFileSystem& files, const ModelMemberDiscoveryLimits limits)
    -> std::expected<std::optional<decltype(Totals::counts)>, ModelCoverageError>
{
    if (!files.frozen())
        return std::unexpected(ModelCoverageError::Incomplete);
    try
    {
        auto remaining = kMaximumModelMemberReadBytes;
        Totals total;
        std::vector<NameKey> shared;
        constexpr std::string_view library = "GAMEDATA/COMMON";
        const auto scan = [&](std::string_view prefix)
            -> std::expected<void, ModelCoverageError> {
            ScopeProbe local;
            if constexpr (std::is_same_v<Totals, StreamTotals>)
                local.streams = &total;
            else if constexpr (std::is_same_v<Totals, ArrayTotals>)
                local.arrays = &total;
            const auto report = WalkScope(files, prefix, limits, &local, remaining);
            if (!report)
            {
                if (report.error() == vfs::VfsListingFailure::EntryLimit)
                    return std::unexpected(ModelCoverageError::LimitExceeded);
                if (report.error() == vfs::VfsListingFailure::Unavailable)
                    return std::unexpected(ModelCoverageError::Unavailable);
                return std::unexpected(ModelCoverageError::Incomplete);
            }
            if (report->truncated)
                return std::unexpected(ModelCoverageError::LimitExceeded);
            if (!local.present)
                return std::unexpected(ModelCoverageError::MissingScope);
            if (report->failed || report->archive_failures || report->archive_skipped)
                return std::unexpected(ModelCoverageError::Incomplete);
            if constexpr (std::is_same_v<Totals, NameTotals>)
            {
                std::sort(local.models.begin(), local.models.end());
                total.Resolve(local, shared);
                if (prefix == library)
                    shared = std::move(local.models);
            }
            return {};
        };
        if (const auto result = scan(library); !result)
            return std::unexpected(result.error());
        for (const auto code : RetailLevelCodes())
        {
            const auto result = scan("GAMEDATA/" + std::string(code));
            if (!result)
                return std::unexpected(result.error());
        }
        if (total.Suppress())
            return std::nullopt;
        return total.counts;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(ModelCoverageError::Unavailable);
    }
    catch (const std::length_error&)
    {
        return std::unexpected(ModelCoverageError::Unavailable);
    }
}
} // namespace

ModelNameResult InspectMountedModelNames(
    const vfs::VirtualFileSystem& files, const ModelMemberDiscoveryLimits limits)
{
    return InspectCoverage<NameTotals>(files, limits);
}

ModelStreamResult InspectMountedModelStreams(
    const vfs::VirtualFileSystem& files, const ModelMemberDiscoveryLimits limits)
{
    return InspectCoverage<StreamTotals>(files, limits);
}

ModelArrayResult InspectMountedModelArrays(
    const vfs::VirtualFileSystem& files, const ModelMemberDiscoveryLimits limits)
{
    return InspectCoverage<ArrayTotals>(files, limits);
}
} // namespace omega::content
