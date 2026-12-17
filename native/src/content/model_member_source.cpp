#include "omega/content/model_member_source.h"

#include "omega/archive/hog_archive.h"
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

[[nodiscard]] std::expected<DecodedMember, ModelMemberError> DecodeMember(
    const ModelMemberKind kind, const std::vector<std::byte>& bytes,
    const asset::DecodeLimits& limits)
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
            return DecodedMember{
                .summary = SkmMemberSummary{
                    .format_version = result->format_version,
                    .chunk_count = static_cast<std::uint32_t>(result->chunks.size()),
                    .observed_logical_bytes = result->logical_extent.observed_bytes,
                    .input_bytes = result->logical_extent.input_bytes,
                },
                .usage = Usage{
                    .items = 1U + result->chunks.size(),
                    .output_bytes = output_bytes,
                },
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
            // The decoder owns its bounded record vector only for this call. Reading its const
            // ranges adds no allocations or payload copies; at most 60 scalar records are visited.
            std::uint32_t blank_records = 0;
            for (const auto& record : result->records)
                blank_records += record.token_region.size == 0 ? 1U : 0U;
            return DecodedMember{
                .summary = SklMemberSummary{
                    .record_count = static_cast<std::uint32_t>(result->records.size()),
                    .blank_record_count = blank_records,
                    .padding_bytes = result->logical_extent.input_bytes -
                                     result->logical_extent.observed_bytes,
                    .logical_text_bytes = result->logical_extent.observed_bytes,
                    .input_bytes = result->logical_extent.input_bytes,
                },
                .usage = Usage{
                    .items = 1U + result->records.size(),
                    .output_bytes = output_bytes,
                },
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
        else if (ClassifySuffix(name))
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
        const auto kind = ClassifySuffix(normalized_name);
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
            const auto decoded = DecodeMember(*kind, payload, decoder_limits);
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

std::expected<MountedModelInventory, ModelMemberError> InspectMountedModels(
    const vfs::VirtualFileSystem& files, const std::string_view prefix,
    ModelMemberDiscoveryLimits limits)
{
    if (!files.frozen())
        return std::unexpected(Error(ModelMemberErrorCode::ReadFailed));
    if (!prefix.empty() && !vfs::NormalizeGamePath(prefix))
        return std::unexpected(Error(ModelMemberErrorCode::InvalidGamePath));
    limits.maximum_candidates = std::min(limits.maximum_candidates, kMaximumModelMemberCandidates);
    limits.maximum_total_read_bytes =
        std::min(limits.maximum_total_read_bytes, kMaximumModelMemberReadBytes);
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
    MountedInventoryWalker walker{.files = files, .limits = limits};
    if (limits.maximum_total_output_bytes < walker.output_bytes || limits.maximum_total_items < 1)
    {
        walker.result.truncated = true;
        return walker.result;
    }
    try
    {
        const auto entries = files.ListFileEntries(prefix, MountedInventoryWalker::kMaximumListedEntries);
        if (!entries)
            return std::unexpected(Error(ModelMemberErrorCode::ReadFailed));
        for (const auto& entry : *entries)
        {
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
        walker.result.truncated = true;
    }
    catch (const std::length_error&)
    {
        walker.result.truncated = true;
    }
    return walker.result;
}
} // namespace omega::content
