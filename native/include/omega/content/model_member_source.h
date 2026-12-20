#pragma once

#include "omega/asset/decode.h"
#include "omega/vfs/virtual_file_system.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace omega::content
{
// Project-owned, tighten-only operation ceilings. They bound the whole discovery call; callers may
// lower but cannot widen them through ModelMemberDiscoveryLimits.
inline constexpr std::size_t kMaximumModelMemberCandidates = 4096;
inline constexpr std::uint64_t kMaximumModelMemberReadBytes = 512ULL * 1024ULL * 1024ULL;
inline constexpr std::uint64_t kMaximumModelMemberOutputBytes = 64ULL * 1024ULL * 1024ULL;
inline constexpr std::uint64_t kMaximumModelMemberPathBytes = 16ULL * 1024ULL * 1024ULL;
inline constexpr std::uint64_t kMaximumModelMemberItems = 1ULL << 20U;
inline constexpr std::uint64_t kMaximumModelMemberReadBytesPerCandidate =
    64ULL * 1024ULL * 1024ULL;

struct ModelMemberDiscoveryLimits
{
    std::size_t maximum_candidates = kMaximumModelMemberCandidates;
    std::uint64_t maximum_total_read_bytes = kMaximumModelMemberReadBytes;
    // Retained result storage plus cumulative logical decoder output produced during this call.
    std::uint64_t maximum_total_output_bytes = kMaximumModelMemberOutputBytes;
    std::uint64_t maximum_total_path_bytes = kMaximumModelMemberPathBytes;
    // Retained result items plus cumulative decoder items produced during this call.
    std::uint64_t maximum_total_items = kMaximumModelMemberItems;
    std::uint64_t maximum_read_bytes_per_candidate =
        kMaximumModelMemberReadBytesPerCandidate;
    // When present, every field only tightens that format decoder's ordinary defaults. SKAS keeps
    // its wider ordinary string default when this is absent.
    std::optional<asset::DecodeLimits> decoder_limits;
    // Ranged, mounted inventory only. A top-level source can be larger than
    // its bounded directory. A nested member must fit its entire range.
    std::uint64_t maximum_hog_directory_bytes = kMaximumModelMemberReadBytesPerCandidate;
    std::uint64_t maximum_nested_hog_bytes = kMaximumModelMemberReadBytesPerCandidate;
};

enum class ModelMemberErrorCode : std::uint8_t
{
    TooManyCandidates,
    LimitExceeded,
    InvalidGamePath,
    UnrecognizedSuffix,
    ReadFailed,
    DecodeFailed,
};

// Path-free decoder failure summary. Retail error messages and VFS diagnostics stay internal.
struct ModelMemberDecodeFailure
{
    asset::DecodeErrorCode code = asset::DecodeErrorCode::Malformed;
    std::optional<std::uint64_t> byte_offset;

    bool operator==(const ModelMemberDecodeFailure&) const = default;
};

struct ModelMemberError
{
    ModelMemberErrorCode code = ModelMemberErrorCode::ReadFailed;
    std::optional<ModelMemberDecodeFailure> decode_failure;

    bool operator==(const ModelMemberError&) const = default;
};

// Project-owned passive summaries. They intentionally retain no retail descriptor types, source
// payload bytes, inferred model semantics, or host paths.
struct SkmMemberSummary
{
    std::uint8_t format_version = 0;
    std::uint32_t chunk_count = 0;
    std::uint64_t observed_logical_bytes = 0;
    std::uint64_t input_bytes = 0;

    bool operator==(const SkmMemberSummary&) const = default;
};

struct SkaMemberSummary
{
    std::uint32_t format_version = 0;
    std::uint32_t observed_word_0x04 = 0;
    std::uint32_t observed_word_0x08 = 0;
    std::uint32_t observed_word_0x10 = 0;
    std::uint64_t observed_logical_bytes = 0;
    std::uint64_t input_bytes = 0;

    bool operator==(const SkaMemberSummary&) const = default;
};

struct SkasMemberSummary
{
    std::uint32_t line_count = 0;
    std::uint32_t blank_line_count = 0;
    std::uint32_t single_colon_line_count = 0;
    std::uint32_t padding_bytes = 0;
    std::uint64_t logical_text_bytes = 0;
    std::uint64_t input_bytes = 0;

    bool operator==(const SkasMemberSummary&) const = default;
};

// Scalar value ownership only; ordinary copy/move semantics, no thread affinity or borrowed data.
struct SklMemberSummary
{
    std::uint32_t record_count = 0;
    // Includes space-only records whose trailing spaces the decoder excludes from the token.
    std::uint32_t blank_record_count = 0;
    std::uint64_t padding_bytes = 0;
    std::uint64_t logical_text_bytes = 0;
    std::uint64_t input_bytes = 0;

    bool operator==(const SklMemberSummary&) const = default;
};

using ModelMemberSummary =
    std::variant<SkmMemberSummary, SkaMemberSummary, SkasMemberSummary, SklMemberSummary>;

struct ModelMemberResult
{
    // Stable correlation without echoing an invalid candidate. A normalized path is retained only
    // after NormalizeGamePath succeeds and the operation path/output budgets can own it.
    std::size_t candidate_index = 0;
    std::optional<std::string> normalized_game_path;
    std::expected<ModelMemberSummary, ModelMemberError> outcome;

    bool operator==(const ModelMemberResult&) const = default;
};

// [any worker thread after file_system.Freeze(); thread-safe, reentrant] Resolves caller-supplied
// candidates in source order through the frozen VFS. Each valid normalized .SKM/.SKA/.SKAS/.SKL path is
// routed to its existing passive/structural decoder and reduced to a project-owned summary. Every
// candidate produces one indexed result unless the call-wide retained-result preflight itself
// fails. Per-candidate failures remain path-free and do not reorder later candidates.
//
// Every ModelMemberDiscoveryLimits field is clamped to its fixed ceiling. Each decoder limit is
// also clamped to that format's ordinary default. A read is capped by the per-candidate ceiling,
// the effective decoder input ceiling, and the remaining operation read budget before allocation.
[[nodiscard]] std::expected<std::vector<ModelMemberResult>, ModelMemberError> DiscoverModelMembers(
    const vfs::VirtualFileSystem& file_system,
    std::span<const std::string> candidate_game_paths,
    ModelMemberDiscoveryLimits limits = {});

// Scalar-owned structural counts only; ordinary copy/move semantics and no thread affinity.
// Each counted candidate is either accepted or failed, so their sum is candidates.
// Archives counts encountered HOGs: successful indexes + archive_failures + archive_skipped.
// Failures are read/parse failures; skipped indexes hit a budget, visit or depth ceiling.
struct MountedModelInventory
{
    std::uint32_t skm = 0;
    std::uint32_t ska = 0;
    std::uint32_t skas = 0;
    std::uint32_t skl = 0;
    std::uint32_t candidates = 0;
    std::uint32_t failed = 0;
    std::uint32_t archives = 0;
    std::uint32_t archive_failures = 0;
    std::uint32_t archive_skipped = 0;
    bool truncated = false;
};

// [any thread after Freeze(); reentrant] Inspects direct files and ranged nested HOG members.
// No paths/payloads survive the call. Limits tighten the same decoder defaults as discovery;
// archive directories, range reads and visits additionally share fixed operation ceilings.
// VFS listing failures have no partial result and return ReadFailed (including its entry cap).
[[nodiscard]] std::expected<MountedModelInventory, ModelMemberError> InspectMountedModels(
    const vfs::VirtualFileSystem& files, std::string_view prefix,
    ModelMemberDiscoveryLimits limits = {});

// A single whole-source statistic about lexical candidates, never a mapping
// from assets to characters. No owner IDs, strings or borrowed data escape.
struct ModelNameCoverage
{
    std::uint64_t queries = 0;
    std::uint64_t unique = 0;
    std::uint64_t ambiguous = 0;
    std::uint64_t unmatched = 0;

    bool operator==(const ModelNameCoverage&) const = default;
};

enum class ModelNameError : std::uint8_t
{
    MissingScope,
    Incomplete,
    LimitExceeded,
    Unavailable,
};

using ModelNameResult = std::expected<std::optional<ModelNameCoverage>, ModelNameError>;

// Both fixed-corpus checks have the same failure contract. Keep the existing
// name-report type intact for its consumers.
using ModelCoverageError = ModelNameError;

struct ModelStreamCoverage
{
    std::uint64_t members = 0;
    std::uint64_t chunks = 0;
    std::uint64_t direct = 0;
    std::uint64_t after_word = 0;
    std::uint64_t after_block = 0;
    std::uint64_t count_agreement = 0;

    bool operator==(const ModelStreamCoverage&) const = default;
};

using ModelStreamResult = std::expected<std::optional<ModelStreamCoverage>, ModelCoverageError>;

struct ModelArrayCoverage
{
    std::uint64_t members = 0;
    std::uint64_t chunks = 0;
    std::uint64_t paired = 0;
    std::uint64_t plus_two = 0;
    std::uint64_t level_pair = 0;
    std::uint64_t level_plus_two = 0;
    std::uint64_t nondegenerate = 0;

    bool operator==(const ModelArrayCoverage&) const = default;
};

using ModelArrayResult = std::expected<std::optional<ModelArrayCoverage>, ModelCoverageError>;

// [any thread after Freeze; reentrant] Every scope gets its own tightened
// limits under one 512 MiB read ceiling. An empty success withholds the
// entire result for small cohorts. See docs/Model-Name-Coverage.md.
[[nodiscard]] ModelNameResult InspectMountedModelNames(
    const vfs::VirtualFileSystem& files, ModelMemberDiscoveryLimits limits = {});

// [any thread after Freeze; reentrant] Passive whole-source counts only.
// A length match is not a geometry decode. See docs/Model-Stream-Coverage.md
// for the fixed starts, hard ceilings and all-or-nothing disclosure rule.
[[nodiscard]] ModelStreamResult InspectMountedModelStreams(
    const vfs::VirtualFileSystem& files, ModelMemberDiscoveryLimits limits = {});

// [any thread after Freeze; reentrant] Compares bounded array shapes and
// consecutive raw rows across the fixed corpus. An empty success suppresses
// all counters. No individual array data or identities leave the adapter.
[[nodiscard]] ModelArrayResult InspectMountedModelArrays(
    const vfs::VirtualFileSystem& files, ModelMemberDiscoveryLimits limits = {});
} // namespace omega::content
