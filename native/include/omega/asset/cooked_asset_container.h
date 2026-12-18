#pragma once

#include "omega/asset/audio_ir.h"
#include "omega/asset/material_catalog_ir.h"
#include "omega/asset/model_ir.h"
#include "omega/asset/spatial_mesh_ir.h"
#include "omega/asset/texture_storage_ir.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace omega::asset
{
// Project-owned deterministic cooked asset container format (SDK-2 / SDK-3).
// Explicit little-endian binary encoding with canonical sorted chunk directory
// and embedded SHA-256 integrity digest. This format is strictly independent of
// retail archive formats, offsets, or host filesystem paths.
inline constexpr std::array<std::byte, 8U> kCookedContainerMagic{
    std::byte{'O'}, std::byte{'O'}, std::byte{'C'}, std::byte{'O'},
    std::byte{'O'}, std::byte{'K'}, std::byte{'0'}, std::byte{'1'},
};
inline constexpr std::uint32_t kCookedContainerFormatVersion = 1U;
inline constexpr std::uint32_t kCookedContainerMaxMigratableVersion = 2U;
inline constexpr std::size_t kCookedContainerDigestBytes = 32U;
inline constexpr std::size_t kCookedContainerHeaderBytes = 56U;
inline constexpr std::size_t kMaximumCookedAssetKeyBytes = 256U;
inline constexpr float kCookedAnimationMaxDurationSeconds = 3600.0F;
inline constexpr float kCookedAnimationMaxQuaternionNormDeviation = 1.0e-3F;
inline constexpr std::uint32_t kCookedSceneManifestMaxTriggers = 256U;
inline constexpr std::uint32_t kCookedSceneManifestMaxCovers = 512U;
inline constexpr std::uint32_t kCookedSceneManifestMaxObjectives = 32U;
inline constexpr std::uint32_t kCookedSceneManifestMaxObjectivePhase = 32U;
inline constexpr std::uint32_t kCookedSceneManifestMaxPatrols = 64U;
inline constexpr std::uint32_t kCookedSceneManifestMaxPatrolWaypoints = 32U;
inline constexpr std::uint32_t kCookedSceneManifestMaxWaypoints = 256U;
inline constexpr float kCookedSceneManifestMaxCoordinateAbs = 1.0e6F;
inline constexpr float kCookedSceneManifestMaxPatrolSpeed = 100.0F;
inline constexpr float kCookedSceneManifestMaxObjectiveTimeLimitSeconds = 86400.0F;
inline constexpr std::uint32_t kCookedUiLayoutMaxElements = 512U;
inline constexpr std::uint32_t kCookedUiLayoutMaxCanvasDimension = 16384U;

// Project-owned cooked scene gameplay manifest IR (independent of omega_runtime).
enum class CookedCoverHeight : std::uint8_t
{
    Low = 0U,
    High = 1U,
};

enum class CookedObjectiveKind : std::uint8_t
{
    Reach = 0U,
    Neutralize = 1U,
    Survive = 2U,
    Interact = 3U,
};

struct CookedSceneTriggerIR
{
    std::string name;
    Float3IR position{};
    float radius = 0.0F;

    bool operator==(const CookedSceneTriggerIR&) const = default;
};

struct CookedSceneCoverIR
{
    std::string id;
    Float3IR minimum{};
    Float3IR maximum{};
    CookedCoverHeight height = CookedCoverHeight::Low;

    bool operator==(const CookedSceneCoverIR&) const = default;
};

struct CookedSceneObjectiveIR
{
    std::string id;
    CookedObjectiveKind kind = CookedObjectiveKind::Reach;
    bool required = true;
    std::uint32_t phase = 1U;
    std::string prerequisite_id;
    float time_limit_seconds = 0.0F;

    bool operator==(const CookedSceneObjectiveIR&) const = default;
};

struct CookedScenePatrolIR
{
    std::string npc_id;
    float speed = 0.0F;
    std::vector<Float3IR> waypoints;

    bool operator==(const CookedScenePatrolIR&) const = default;
};

struct CookedSceneManifestIR
{
    bool has_spawn = false;
    Float3IR spawn{};
    std::vector<CookedSceneTriggerIR> triggers;
    std::vector<CookedSceneCoverIR> covers;
    std::vector<CookedSceneObjectiveIR> objectives;
    std::vector<CookedScenePatrolIR> patrols;
    std::vector<Float3IR> waypoints;

    bool operator==(const CookedSceneManifestIR&) const = default;
};

// Project-owned cooked skeletal animation clip IR (independent of omega_runtime).
struct CookedAnimationKeyframeIR
{
    float time_seconds = 0.0F;
    std::array<float, 3> translation{0.0F, 0.0F, 0.0F};
    std::array<float, 4> rotation_xyzw{0.0F, 0.0F, 0.0F, 1.0F};
    std::array<float, 3> scale{1.0F, 1.0F, 1.0F};

    bool operator==(const CookedAnimationKeyframeIR&) const = default;
};

struct CookedAnimationTrackIR
{
    std::uint32_t joint_index = 0U;
    std::vector<CookedAnimationKeyframeIR> keyframes;

    bool operator==(const CookedAnimationTrackIR&) const = default;
};

struct CookedAnimationClipIR
{
    std::string clip_name;
    float duration_seconds = 0.0F;
    bool looping = false;
    std::uint32_t joint_count = 0U;
    std::vector<CookedAnimationTrackIR> tracks;

    bool operator==(const CookedAnimationClipIR&) const = default;
};

// Project-owned cooked UI layout IR (SDK-6 / SDK-7, independent of omega_runtime).
struct CookedUiElementIR
{
    std::string id;
    std::string label;
    float x = 0.0F;
    float y = 0.0F;
    float width = 0.0F;
    float height = 0.0F;
    std::uint32_t flags = 0U;

    bool operator==(const CookedUiElementIR&) const = default;
};

struct CookedUiLayoutIR
{
    std::string layout_name;
    std::uint32_t canvas_width = 0U;
    std::uint32_t canvas_height = 0U;
    std::vector<CookedUiElementIR> elements;

    bool operator==(const CookedUiLayoutIR&) const = default;
};

enum class CookedChunkKind : std::uint8_t
{
    SpatialMesh = 1U,
    MaterialCatalog = 2U,
    TextureStorage = 3U,
    MonoPcm16 = 4U,
    Model = 5U,
    AnimationClip = 6U,
    SceneManifest = 7U,
    UiLayout = 8U,
};

using CookedChunkPayload = std::variant<
    SpatialMeshIR,
    MaterialCatalogIR,
    TextureStorageIR,
    MonoPcm16IR,
    ModelIR,
    CookedAnimationClipIR,
    CookedSceneManifestIR,
    CookedUiLayoutIR>;

struct CookedAssetChunk
{
    // Canonical asset key: non-empty ASCII [A-Za-z0-9._/-], at most 256 bytes,
    // with no leading/trailing '/', no "//", and no ".." traversal segment.
    std::string key;
    CookedChunkPayload payload;

    bool operator==(const CookedAssetChunk&) const = default;
};

struct CookedAssetPackage
{
    std::vector<CookedAssetChunk> chunks;

    bool operator==(const CookedAssetPackage&) const = default;
};

// Tighten-only safety ceilings for serialization, deserialization, and file I/O.
struct CookedContainerLimits
{
    std::uint64_t maximum_package_bytes = 64ULL * 1024ULL * 1024ULL;
    std::uint32_t maximum_chunks = 4096U;
    std::uint32_t maximum_string_bytes = 4096U;
    std::uint32_t maximum_elements_per_vector = 4U * 1024U * 1024U;
    std::uint64_t maximum_payload_bytes = 64ULL * 1024ULL * 1024ULL;
};

enum class CookedContainerErrorCode : std::uint8_t
{
    InvalidLimits = 0U,
    InvalidMagic,
    UnsupportedVersion,
    UnsupportedFlags,
    TruncatedInput,
    TrailingBytes,
    IntegrityMismatch,
    InvalidChunkKind,
    InvalidAssetKey,
    DuplicateChunkKey,
    UnsortedDirectory,
    InvalidChunkRange,
    NonFiniteValue,
    InvalidSemanticData,
    BudgetExceeded,
    UnsafePath,
    IoError,
};

[[nodiscard]] constexpr std::string_view CookedContainerErrorCodeName(
    const CookedContainerErrorCode code) noexcept
{
    switch (code)
    {
    case CookedContainerErrorCode::InvalidLimits:
        return "invalid-limits";
    case CookedContainerErrorCode::InvalidMagic:
        return "invalid-magic";
    case CookedContainerErrorCode::UnsupportedVersion:
        return "unsupported-version";
    case CookedContainerErrorCode::UnsupportedFlags:
        return "unsupported-flags";
    case CookedContainerErrorCode::TruncatedInput:
        return "truncated-input";
    case CookedContainerErrorCode::TrailingBytes:
        return "trailing-bytes";
    case CookedContainerErrorCode::IntegrityMismatch:
        return "integrity-mismatch";
    case CookedContainerErrorCode::InvalidChunkKind:
        return "invalid-chunk-kind";
    case CookedContainerErrorCode::InvalidAssetKey:
        return "invalid-asset-key";
    case CookedContainerErrorCode::DuplicateChunkKey:
        return "duplicate-chunk-key";
    case CookedContainerErrorCode::UnsortedDirectory:
        return "unsorted-directory";
    case CookedContainerErrorCode::InvalidChunkRange:
        return "invalid-chunk-range";
    case CookedContainerErrorCode::NonFiniteValue:
        return "non-finite-value";
    case CookedContainerErrorCode::InvalidSemanticData:
        return "invalid-semantic-data";
    case CookedContainerErrorCode::BudgetExceeded:
        return "budget-exceeded";
    case CookedContainerErrorCode::UnsafePath:
        return "unsafe-path";
    case CookedContainerErrorCode::IoError:
        return "io-error";
    }
    return "unknown";
}

[[nodiscard]] constexpr std::string_view CookedContainerErrorMessage(
    const CookedContainerErrorCode code) noexcept
{
    switch (code)
    {
    case CookedContainerErrorCode::InvalidLimits:
        return "cooked container limits must be nonzero and tighten-only";
    case CookedContainerErrorCode::InvalidMagic:
        return "cooked container magic header is invalid";
    case CookedContainerErrorCode::UnsupportedVersion:
        return "cooked container format version is unsupported";
    case CookedContainerErrorCode::UnsupportedFlags:
        return "cooked container header flags or reserved fields are nonzero";
    case CookedContainerErrorCode::TruncatedInput:
        return "cooked container byte stream is truncated";
    case CookedContainerErrorCode::TrailingBytes:
        return "cooked container contains unexpected trailing bytes";
    case CookedContainerErrorCode::IntegrityMismatch:
        return "cooked container SHA-256 integrity digest mismatch";
    case CookedContainerErrorCode::InvalidChunkKind:
        return "cooked container chunk kind is invalid";
    case CookedContainerErrorCode::InvalidAssetKey:
        return "cooked container asset key is invalid";
    case CookedContainerErrorCode::DuplicateChunkKey:
        return "cooked container contains a duplicate chunk key";
    case CookedContainerErrorCode::UnsortedDirectory:
        return "cooked container directory is not in canonical sorted order";
    case CookedContainerErrorCode::InvalidChunkRange:
        return "cooked container chunk offset or size is invalid";
    case CookedContainerErrorCode::NonFiniteValue:
        return "cooked container encountered a non-finite floating-point value";
    case CookedContainerErrorCode::InvalidSemanticData:
        return "cooked container semantic IR invariant failed";
    case CookedContainerErrorCode::BudgetExceeded:
        return "cooked container safety budget was exceeded";
    case CookedContainerErrorCode::UnsafePath:
        return "cooked container filesystem path is unsafe or non-regular";
    case CookedContainerErrorCode::IoError:
        return "cooked container file I/O failed";
    }
    return "cooked container error is unknown";
}

// Identity-free error value: carries no host path, asset key, or raw payload bytes.
struct CookedContainerError
{
    CookedContainerErrorCode code = CookedContainerErrorCode::InvalidLimits;
    std::string_view message = CookedContainerErrorMessage(code);

    friend constexpr bool operator==(
        const CookedContainerError&, const CookedContainerError&) noexcept = default;
};

[[nodiscard]] constexpr CookedChunkKind CookedChunkKindOf(
    const CookedChunkPayload& payload) noexcept
{
    switch (payload.index())
    {
    case 0U:
        return CookedChunkKind::SpatialMesh;
    case 1U:
        return CookedChunkKind::MaterialCatalog;
    case 2U:
        return CookedChunkKind::TextureStorage;
    case 3U:
        return CookedChunkKind::MonoPcm16;
    case 4U:
        return CookedChunkKind::Model;
    case 5U:
        return CookedChunkKind::AnimationClip;
    case 6U:
        return CookedChunkKind::SceneManifest;
    case 7U:
        return CookedChunkKind::UiLayout;
    default:
        return CookedChunkKind::SpatialMesh;
    }
}

// [any thread; reentrant] Pure-stdlib FIPS 180-4 SHA-256 helper used by the
// cooked container format and exposed for deterministic verification.
[[nodiscard]] std::array<std::byte, kCookedContainerDigestBytes>
ComputeCookedSha256(std::span<const std::byte> data) noexcept;

// [any thread; reentrant] Serializes `package` into an explicit little-endian
// `OOCOOK01` v1 byte stream. Chunks are sorted canonically by `(kind, key)`
// before encoding so identical logical packages always emit bit-identical bytes.
[[nodiscard]] std::expected<std::vector<std::byte>, CookedContainerError>
SerializeCookedPackage(
    const CookedAssetPackage& package,
    const CookedContainerLimits& limits = CookedContainerLimits{});

// [any thread; reentrant] Validates header, SHA-256 digest, canonical sorted
// directory, exact contiguous payload bounds, and every semantic IR invariant
// before returning a fully owned `CookedAssetPackage`.
[[nodiscard]] std::expected<CookedAssetPackage, CookedContainerError>
DeserializeCookedPackage(
    std::span<const std::byte> bytes,
    const CookedContainerLimits& limits = CookedContainerLimits{});

struct CookedPackageMigrationResult
{
    CookedAssetPackage package;
    std::uint32_t source_version = kCookedContainerFormatVersion;
    std::uint32_t skipped_unknown_chunks = 0U;
    bool migrated = false;

    bool operator==(const CookedPackageMigrationResult&) const = default;
};

// [any thread; reentrant] Opt-in migration-aware deserializer accepting v1 and
// forward v2 `OOCOOK01` packages (with full SHA-256 verification and strict
// directory/range invariants) while skipping bounded future chunk kinds
// (`kind > UiLayout`). Fails closed on tampered hashes, truncated frames,
// version == 0, or version > 2.
[[nodiscard]] std::expected<CookedPackageMigrationResult, CookedContainerError>
DeserializeCookedPackageWithMigration(
    std::span<const std::byte> bytes,
    const CookedContainerLimits& limits = CookedContainerLimits{});

// [file I/O thread] Serializes `package` in memory and writes it atomically to
// `path` via a sibling temporary file and rename. Rejects symlinks, reparse
// points, and non-regular targets without mutating existing files on failure.
[[nodiscard]] std::expected<void, CookedContainerError>
WriteCookedPackageAtomic(
    const std::filesystem::path& path,
    const CookedAssetPackage& package,
    const CookedContainerLimits& limits = CookedContainerLimits{});

// [file I/O thread] Reads and deserializes a regular cooked package file after
// rejecting symlinks/reparse points and enforcing `limits.maximum_package_bytes`
// before allocating the read buffer.
[[nodiscard]] std::expected<CookedAssetPackage, CookedContainerError>
ReadCookedPackageFile(
    const std::filesystem::path& path,
    const CookedContainerLimits& limits = CookedContainerLimits{});
} // namespace omega::asset
