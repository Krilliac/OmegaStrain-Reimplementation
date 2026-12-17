#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace omega::vfs
{
class VirtualFileSystem;
} // namespace omega::vfs

namespace omega::content
{
// Schema version for the deterministic, identity-free public aggregate report.
inline constexpr std::uint32_t kAssetReconPublicReportSchemaVersion = 1U;

// Exact count of native format families registered in the clean-room capability
// registry (matching analysis/formats/DECODER-COVERAGE.md). PSS is explicitly
// excluded from suffix-wide canonical decoding.
inline constexpr std::size_t kAssetReconRegisteredFamilyCount = 18U;

enum class AssetFormatFamily : std::uint8_t
{
    Hog = 0U,
    Pop,
    Col,
    Tdx,
    Vag,
    Vum,
    Lpd,
    Par,
    Skas,
    Vpk,
    Ska,
    Skl,
    Skm,
    So,
    Tbl,
    Gui,
    Fnt,
    Ie,
    Unknown,
};

inline constexpr std::size_t kAssetReconFormatFamilyCount =
    static_cast<std::size_t>(AssetFormatFamily::Unknown) + 1U;

enum class AssetFormatCapabilityTier : std::uint8_t
{
    CanonicalDecoder = 0U,
    StructuralEnvelope,
    PassiveDescriptor,
};

struct AssetFormatCapability final
{
    AssetFormatFamily family = AssetFormatFamily::Unknown;
    std::string_view canonical_name;
    std::string_view canonical_suffix;
    AssetFormatCapabilityTier tier = AssetFormatCapabilityTier::PassiveDescriptor;
    bool has_passive_fallback = false;
    bool is_container = false;

    [[nodiscard]] constexpr bool operator==(const AssetFormatCapability&) const noexcept = default;
};

// Explicit terminal outcome for every discovered node. Exactly one terminal
// outcome is emitted per discovered node so total reconciliation always holds.
enum class AssetReconOutcome : std::uint8_t
{
    CanonicalDecoded = 0U,
    StructuralDecoded,
    PassiveDescribed,
    PartiallyDecoded,
    UnknownFormat,
    UnsupportedVariant,
    AmbiguousFormat,
    MalformedKnownFormat,
    LimitExceeded,
    ReadFailed,
    IntegrityFailure,
    InternalFailure,
};

inline constexpr std::size_t kAssetReconOutcomeCount =
    static_cast<std::size_t>(AssetReconOutcome::InternalFailure) + 1U;

// Neutral structural byte-size bucket for unknown cohorts (no identity data).
enum class AssetReconSizeBucket : std::uint8_t
{
    Empty0 = 0U,
    Tiny1To64,
    Small65To1KiB,
    Medium1KiBTo64KiB,
    Large64KiBTo1MiB,
    VeryLarge1MiBTo64MiB,
    HugeOver64MiB,
};

inline constexpr std::size_t kAssetReconSizeBucketCount =
    static_cast<std::size_t>(AssetReconSizeBucket::HugeOver64MiB) + 1U;

// Neutral structural prefix class for unknown cohorts. Never retains raw bytes,
// text characters, suffixes, paths, or hashes.
enum class AssetReconMagicPrefixClass : std::uint8_t
{
    Empty = 0U,
    AllZeroPrefix,
    AsciiTag4,
    PrintableAsciiText,
    BinaryOther,
};

inline constexpr std::size_t kAssetReconMagicPrefixClassCount =
    static_cast<std::size_t>(AssetReconMagicPrefixClass::BinaryOther) + 1U;

// Immutable hard ceilings. Caller limits may tighten any budget below these
// ceilings, and any attempt to widen above them fails closed before traversal.
struct AssetReconLimits final
{
    std::uint64_t max_nodes = 262'144U;
    std::uint32_t max_depth = 8U;
    std::uint64_t max_input_bytes = 512ULL * 1024ULL * 1024ULL;
    std::uint64_t max_member_bytes = 64ULL * 1024ULL * 1024ULL;
    std::uint32_t max_string_bytes = 4096U;
    std::uint64_t max_report_records = 16'384U;
    std::uint64_t max_observer_events = 65'536U;

    [[nodiscard]] constexpr bool operator==(const AssetReconLimits&) const noexcept = default;
};

inline constexpr AssetReconLimits kAssetReconHardLimits{
    .max_nodes = 1'000'000U,
    .max_depth = 16U,
    .max_input_bytes = 4ULL * 1024ULL * 1024ULL * 1024ULL,
    .max_member_bytes = 512ULL * 1024ULL * 1024ULL,
    .max_string_bytes = 4096U,
    .max_report_records = 262'144U,
    .max_observer_events = 1'048'576U,
};

[[nodiscard]] constexpr AssetReconLimits DefaultAssetReconLimits() noexcept
{
    return AssetReconLimits{};
}

enum class AssetReconConfigErrorCode : std::uint8_t
{
    LimitExceedsHardCeiling = 0U,
    ZeroRequiredLimit,
    InternalFailure,
};

struct AssetReconConfigError final
{
    AssetReconConfigErrorCode code = AssetReconConfigErrorCode::LimitExceedsHardCeiling;
    std::string_view field_name;
    std::string_view message;
};

// [any thread; pure] Validates that caller limits are within immutable hard
// ceilings and that required budgets are non-zero.
[[nodiscard]] std::expected<void, AssetReconConfigError> ValidateAssetReconLimits(
    const AssetReconLimits& limits) noexcept;

// [any thread; pure] Returns the deterministic 18-family native capability
// registry matching analysis/formats/DECODER-COVERAGE.md.
[[nodiscard]] std::span<const AssetFormatCapability> AssetReconFormatRegistry() noexcept;

// [any thread; pure] Looks up a registered native family by case-insensitive
// suffix (with or without leading '.'). Returns std::nullopt for unregistered
// suffixes, including .pss, .pf, and .tm2.
[[nodiscard]] std::optional<AssetFormatCapability> FindAssetFormatBySuffix(
    std::string_view suffix) noexcept;

// [any thread; pure] Explicitly confirms whether a suffix is held outside
// suffix-wide canonical decoding (e.g. .pss, .pf, .tm2).
[[nodiscard]] bool IsSuffixExcludedFromSuffixWideCanonicalDecoding(
    std::string_view suffix) noexcept;

[[nodiscard]] constexpr std::string_view AssetFormatFamilyName(
    const AssetFormatFamily family) noexcept
{
    switch (family)
    {
    case AssetFormatFamily::Hog:
        return "hog";
    case AssetFormatFamily::Pop:
        return "pop";
    case AssetFormatFamily::Col:
        return "col";
    case AssetFormatFamily::Tdx:
        return "tdx";
    case AssetFormatFamily::Vag:
        return "vag";
    case AssetFormatFamily::Vum:
        return "vum";
    case AssetFormatFamily::Lpd:
        return "lpd";
    case AssetFormatFamily::Par:
        return "par";
    case AssetFormatFamily::Skas:
        return "skas";
    case AssetFormatFamily::Vpk:
        return "vpk";
    case AssetFormatFamily::Ska:
        return "ska";
    case AssetFormatFamily::Skl:
        return "skl";
    case AssetFormatFamily::Skm:
        return "skm";
    case AssetFormatFamily::So:
        return "so";
    case AssetFormatFamily::Tbl:
        return "tbl";
    case AssetFormatFamily::Gui:
        return "gui";
    case AssetFormatFamily::Fnt:
        return "fnt";
    case AssetFormatFamily::Ie:
        return "ie";
    case AssetFormatFamily::Unknown:
        return "unknown";
    }
    return "unknown";
}

[[nodiscard]] constexpr std::string_view AssetReconOutcomeName(
    const AssetReconOutcome outcome) noexcept
{
    switch (outcome)
    {
    case AssetReconOutcome::CanonicalDecoded:
        return "canonical_decoded";
    case AssetReconOutcome::StructuralDecoded:
        return "structural_decoded";
    case AssetReconOutcome::PassiveDescribed:
        return "passive_described";
    case AssetReconOutcome::PartiallyDecoded:
        return "partially_decoded";
    case AssetReconOutcome::UnknownFormat:
        return "unknown_format";
    case AssetReconOutcome::UnsupportedVariant:
        return "unsupported_variant";
    case AssetReconOutcome::AmbiguousFormat:
        return "ambiguous_format";
    case AssetReconOutcome::MalformedKnownFormat:
        return "malformed_known_format";
    case AssetReconOutcome::LimitExceeded:
        return "limit_exceeded";
    case AssetReconOutcome::ReadFailed:
        return "read_failed";
    case AssetReconOutcome::IntegrityFailure:
        return "integrity_failure";
    case AssetReconOutcome::InternalFailure:
        return "internal_failure";
    }
    return "internal_failure";
}

[[nodiscard]] constexpr std::string_view AssetReconSizeBucketName(
    const AssetReconSizeBucket bucket) noexcept
{
    switch (bucket)
    {
    case AssetReconSizeBucket::Empty0:
        return "empty_0";
    case AssetReconSizeBucket::Tiny1To64:
        return "tiny_1_64";
    case AssetReconSizeBucket::Small65To1KiB:
        return "small_65_1024";
    case AssetReconSizeBucket::Medium1KiBTo64KiB:
        return "medium_1k_64k";
    case AssetReconSizeBucket::Large64KiBTo1MiB:
        return "large_64k_1m";
    case AssetReconSizeBucket::VeryLarge1MiBTo64MiB:
        return "very_large_1m_64m";
    case AssetReconSizeBucket::HugeOver64MiB:
        return "huge_over_64m";
    }
    return "empty_0";
}

[[nodiscard]] constexpr std::string_view AssetReconMagicPrefixClassName(
    const AssetReconMagicPrefixClass magic_class) noexcept
{
    switch (magic_class)
    {
    case AssetReconMagicPrefixClass::Empty:
        return "empty";
    case AssetReconMagicPrefixClass::AllZeroPrefix:
        return "all_zero_prefix";
    case AssetReconMagicPrefixClass::AsciiTag4:
        return "ascii_tag4";
    case AssetReconMagicPrefixClass::PrintableAsciiText:
        return "printable_ascii_text";
    case AssetReconMagicPrefixClass::BinaryOther:
        return "binary_other";
    }
    return "binary_other";
}

struct AssetReconUnknownCohortSummary final
{
    std::uint64_t total_unknown_nodes = 0U;
    std::uint64_t total_unknown_bytes = 0U;
    std::array<std::uint64_t, kAssetReconSizeBucketCount> size_bucket_counts{};
    std::array<std::uint64_t, kAssetReconMagicPrefixClassCount> magic_prefix_class_counts{};

    [[nodiscard]] constexpr bool operator==(
        const AssetReconUnknownCohortSummary&) const noexcept = default;
};

// Deterministic, identity-free public aggregate report. Structurally contains
// zero filenames, paths, member names, suffixes, raw bytes, or hashes.
struct AssetReconPublicReport final
{
    std::uint32_t schema_version = kAssetReconPublicReportSchemaVersion;
    // Independent enumeration tally across directory listings and validated
    // HOG member tables (plus any root listing failure).
    std::uint64_t enumerated_nodes = 0U;
    std::uint64_t discovered_nodes = 0U;
    std::uint64_t directories_traversed = 0U;
    std::uint64_t skipped_by_limit = 0U;
    std::array<std::uint64_t, kAssetReconOutcomeCount> outcome_counts{};
    std::array<std::uint64_t, kAssetReconFormatFamilyCount> family_counts{};
    AssetReconUnknownCohortSummary unknown_cohort{};
    std::uint32_t max_depth_reached = 0U;
    std::uint64_t total_input_bytes_consumed = 0U;
    bool truncated = false;
    bool node_limit_hit = false;
    bool depth_limit_hit = false;
    bool input_bytes_limit_hit = false;
    bool member_bytes_limit_hit = false;
    bool string_bytes_limit_hit = false;
    bool report_record_limit_hit = false;
    bool observer_event_limit_hit = false;
    std::uint64_t observer_emitted_events = 0U;
    std::uint64_t observer_dropped_events = 0U;
    bool reconciled = false;

    [[nodiscard]] constexpr std::uint64_t OutcomeCount(
        const AssetReconOutcome outcome) const noexcept
    {
        return outcome_counts[static_cast<std::size_t>(outcome)];
    }

    [[nodiscard]] constexpr std::uint64_t FamilyCount(
        const AssetFormatFamily family) const noexcept
    {
        return family_counts[static_cast<std::size_t>(family)];
    }

    [[nodiscard]] constexpr std::uint64_t SumOutcomeCounts() const noexcept
    {
        std::uint64_t total = 0U;
        for (const std::uint64_t count : outcome_counts)
            total += count;
        return total;
    }

    [[nodiscard]] constexpr std::uint64_t SumFamilyCounts() const noexcept
    {
        std::uint64_t total = 0U;
        for (const std::uint64_t count : family_counts)
            total += count;
        return total;
    }

    // Independent conservation check: every enumerated node must be accounted
    // for as exactly one terminal outcome, one traversed child directory, or
    // one limit-skipped entry, and terminal outcomes must match family totals.
    [[nodiscard]] constexpr bool Reconciles() const noexcept
    {
        const std::uint64_t outcomes = SumOutcomeCounts();
        if (outcomes != discovered_nodes || SumFamilyCounts() != discovered_nodes)
            return false;
        if (directories_traversed > std::numeric_limits<std::uint64_t>::max() - outcomes)
            return false;
        const std::uint64_t outcomes_and_dirs = outcomes + directories_traversed;
        if (skipped_by_limit > std::numeric_limits<std::uint64_t>::max() - outcomes_and_dirs)
            return false;
        return enumerated_nodes == outcomes_and_dirs + skipped_by_limit;
    }

    [[nodiscard]] constexpr bool operator==(const AssetReconPublicReport&) const noexcept = default;
};

// [any thread; pure] Serializes only the identity-free public aggregate report
// to deterministic compact JSON. Never emits paths, filenames, or hashes.
[[nodiscard]] std::string SerializeAssetReconPublicReportJson(
    const AssetReconPublicReport& report);

// ============================================================================
// OWNER-PRIVATE / NON-PUBLIC VERBOSE RECORD SINK (EXPLICIT OPT-IN ONLY)
// Never commit, publish, or copy records from this structure into tracked logs
// or public reports.
// ============================================================================
struct AssetReconPrivateRecord final
{
    static constexpr bool kOwnerPrivateNonPublic = true;

    std::string owner_private_virtual_path;
    std::uint32_t depth = 0U;
    std::uint64_t byte_size = 0U;
    AssetFormatFamily family = AssetFormatFamily::Unknown;
    AssetReconOutcome outcome = AssetReconOutcome::InternalFailure;
    AssetReconSizeBucket size_bucket = AssetReconSizeBucket::Empty0;
    AssetReconMagicPrefixClass magic_prefix_class = AssetReconMagicPrefixClass::Empty;
    bool is_container = false;
    std::string diagnostic_token;

    [[nodiscard]] bool operator==(const AssetReconPrivateRecord&) const noexcept = default;
};

struct AssetReconPrivateReport final
{
    static constexpr bool kOwnerPrivateNonPublic = true;

    std::vector<AssetReconPrivateRecord> records;
    std::uint64_t dropped_records = 0U;
    bool truncated = false;

    void Clear() noexcept
    {
        records.clear();
        dropped_records = 0U;
        truncated = false;
    }
};

// ============================================================================
// BOUNDED RUNTIME OBSERVER (NO-OP BY DEFAULT WHEN NULLPTR)
// ============================================================================
enum class AssetReconObserverEventKind : std::uint8_t
{
    RunStarted = 0U,
    NodeCompleted,
    LimitTriggered,
    RunCompleted,
};

struct AssetReconObserverEvent final
{
    AssetReconObserverEventKind kind = AssetReconObserverEventKind::NodeCompleted;
    std::uint32_t depth = 0U;
    std::uint64_t byte_size = 0U;
    AssetFormatFamily family = AssetFormatFamily::Unknown;
    AssetReconOutcome outcome = AssetReconOutcome::InternalFailure;

    [[nodiscard]] constexpr bool operator==(const AssetReconObserverEvent&) const noexcept = default;
};

class AssetReconObserver
{
public:
    virtual ~AssetReconObserver() = default;

    // Receives an identity-free bounded telemetry event. Returning false signals
    // backpressure so the caller explicitly increments dropped_events.
    [[nodiscard]] virtual bool OnEvent(const AssetReconObserverEvent& event) noexcept = 0;
};

// Reference bounded observer with a fixed event capacity and explicit drop
// accounting (never silently drops telemetry).
class BoundedAssetReconObserver final : public AssetReconObserver
{
public:
    explicit BoundedAssetReconObserver(std::size_t capacity) noexcept;

    [[nodiscard]] bool OnEvent(const AssetReconObserverEvent& event) noexcept override;

    [[nodiscard]] std::span<const AssetReconObserverEvent> events() const noexcept
    {
        return events_;
    }
    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
    [[nodiscard]] std::uint64_t dropped_events() const noexcept { return dropped_events_; }

    void Reset() noexcept
    {
        events_.clear();
        dropped_events_ = 0U;
    }

private:
    std::size_t capacity_ = 0U;
    std::vector<AssetReconObserverEvent> events_;
    std::uint64_t dropped_events_ = 0U;
};

// ============================================================================
// ABSTRACT BOUNDED TREE SOURCE & ENTRY POINTS
// ============================================================================
enum class AssetReconNodeKind : std::uint8_t
{
    Directory = 0U,
    File,
};

enum class AssetReconSourceErrorKind : std::uint8_t
{
    ReadError = 0U,
    IntegrityError,
    InternalError,
};

struct AssetReconSourceError final
{
    AssetReconSourceErrorKind kind = AssetReconSourceErrorKind::ReadError;
    std::string_view diagnostic_token = "source_error";
};

struct AssetReconTreeEntry final
{
    std::string name;
    AssetReconNodeKind kind = AssetReconNodeKind::File;
    std::uint64_t byte_size = 0U;
    bool is_symlink_or_reparse = false;
    std::uint64_t node_id = 0U;
};

class AssetReconTreeSource
{
public:
    virtual ~AssetReconTreeSource() = default;

    // Root directory uses directory_node_id == 0.
    [[nodiscard]] virtual std::expected<std::vector<AssetReconTreeEntry>, AssetReconSourceError>
    ListChildren(std::uint64_t directory_node_id) const = 0;

    [[nodiscard]] virtual std::expected<std::vector<std::byte>, AssetReconSourceError>
    ReadFile(std::uint64_t file_node_id, std::uint64_t max_bytes) const = 0;
};

// [any thread; reentrant on immutable source] Exhaustively traverses the
// abstract bounded tree and any nested HOG containers within limits.
// private_report and observer are opt-in and default to nullptr (no-op).
[[nodiscard]] std::expected<AssetReconPublicReport, AssetReconConfigError>
RunAssetReconnaissance(const AssetReconTreeSource& source,
                       AssetReconLimits limits = DefaultAssetReconLimits(),
                       AssetReconPrivateReport* private_report = nullptr,
                       AssetReconObserver* observer = nullptr);

// [any thread; bounded read-only I/O] Exhaustively traverses a filesystem
// directory root and any nested HOG containers within limits, failing closed
// on symlinks, reparse points, unsafe path components, and normalized collisions.
[[nodiscard]] std::expected<AssetReconPublicReport, AssetReconConfigError>
RunAssetReconnaissanceOnDirectory(const std::filesystem::path& root_directory,
                                  AssetReconLimits limits = DefaultAssetReconLimits(),
                                  AssetReconPrivateReport* private_report = nullptr,
                                  AssetReconObserver* observer = nullptr);

// [any thread; reentrant on immutable frozen VFS] Exhaustively traverses all
// files exposed by a frozen VirtualFileSystem (including ISO9660 images and
// mounted HOGs) and any nested HOG containers within limits.
[[nodiscard]] std::expected<AssetReconPublicReport, AssetReconConfigError>
RunAssetReconnaissanceOnVfs(const vfs::VirtualFileSystem& files,
                            AssetReconLimits limits = DefaultAssetReconLimits(),
                            AssetReconPrivateReport* private_report = nullptr,
                            AssetReconObserver* observer = nullptr);

// [any thread; bounded read-only I/O] Mounts a regular, non-symlink ISO9660
// image read-only via VirtualFileSystem::MountIso9660 and exhaustively
// traverses its files and nested HOG containers within limits.
[[nodiscard]] std::expected<AssetReconPublicReport, AssetReconConfigError>
RunAssetReconnaissanceOnIso(const std::filesystem::path& iso_path,
                            AssetReconLimits limits = DefaultAssetReconLimits(),
                            AssetReconPrivateReport* private_report = nullptr,
                            AssetReconObserver* observer = nullptr);

} // namespace omega::content
