#pragma once

#include "omega/asset/cooked_asset_container.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace omega::runtime
{
// Project-owned SDK-3 / SDK-6 immutable cooked asset cache and dependency DAG.
// Operates strictly on promoted canonical OOCOOK01 CookedAssetPackage values
// with frame-boundary transactional hot reload and zero retail-format coupling.

using CookedGenerationId = std::uint64_t;

enum class CookedCacheErrorCode : std::uint8_t
{
    InvalidConfiguration = 0U,
    InvalidAssetId,
    DuplicateNode,
    DuplicateEdge,
    MissingDependency,
    CycleDetected,
    DuplicateChunkKey,
    InvalidSemanticData,
    BudgetExceeded,
    GenerationExhausted,
    ContainerError,
    AllocationFailed,
};

[[nodiscard]] constexpr std::string_view CookedCacheErrorCodeName(
    const CookedCacheErrorCode code) noexcept
{
    switch (code)
    {
    case CookedCacheErrorCode::InvalidConfiguration:
        return "invalid_configuration";
    case CookedCacheErrorCode::InvalidAssetId:
        return "invalid_asset_id";
    case CookedCacheErrorCode::DuplicateNode:
        return "duplicate_node";
    case CookedCacheErrorCode::DuplicateEdge:
        return "duplicate_edge";
    case CookedCacheErrorCode::MissingDependency:
        return "missing_dependency";
    case CookedCacheErrorCode::CycleDetected:
        return "cycle_detected";
    case CookedCacheErrorCode::DuplicateChunkKey:
        return "duplicate_chunk_key";
    case CookedCacheErrorCode::InvalidSemanticData:
        return "invalid_semantic_data";
    case CookedCacheErrorCode::BudgetExceeded:
        return "budget_exceeded";
    case CookedCacheErrorCode::GenerationExhausted:
        return "generation_exhausted";
    case CookedCacheErrorCode::ContainerError:
        return "container_error";
    case CookedCacheErrorCode::AllocationFailed:
        return "allocation_failed";
    }
    return "invalid_configuration";
}

// Identity-free error value: never discloses host paths, keys, or payload bytes.
struct CookedCacheError final
{
    CookedCacheErrorCode code = CookedCacheErrorCode::InvalidConfiguration;
    std::string_view message;

    [[nodiscard]] constexpr bool operator==(const CookedCacheError&) const noexcept = default;
};

struct CookedAssetId final
{
    asset::CookedChunkKind kind = asset::CookedChunkKind::SpatialMesh;
    std::string key;

    [[nodiscard]] bool operator==(const CookedAssetId&) const noexcept = default;
    [[nodiscard]] bool operator<(const CookedAssetId& other) const noexcept
    {
        if (kind != other.kind)
            return static_cast<std::uint8_t>(kind) < static_cast<std::uint8_t>(other.kind);
        return key < other.key;
    }
    [[nodiscard]] bool operator>(const CookedAssetId& other) const noexcept
    {
        return other < *this;
    }
};

// ============================================================================
// BOUNDED ASSET DEPENDENCY DAG
// ============================================================================
struct CookedDependencyGraphLimits final
{
    std::uint32_t maximum_nodes = 4096U;
    std::uint32_t maximum_edges = 16384U;
    std::uint32_t maximum_key_bytes = static_cast<std::uint32_t>(asset::kMaximumCookedAssetKeyBytes);

    [[nodiscard]] constexpr bool operator==(
        const CookedDependencyGraphLimits&) const noexcept = default;
};

inline constexpr CookedDependencyGraphLimits kCookedDependencyGraphHardLimits{
    .maximum_nodes = 65536U,
    .maximum_edges = 262144U,
    .maximum_key_bytes = static_cast<std::uint32_t>(asset::kMaximumCookedAssetKeyBytes),
};

class CookedDependencyGraph final
{
public:
    [[nodiscard]] static std::expected<CookedDependencyGraph, CookedCacheError> Create(
        CookedDependencyGraphLimits limits = {});

    CookedDependencyGraph(CookedDependencyGraph&& other) noexcept;
    CookedDependencyGraph& operator=(CookedDependencyGraph&& other) noexcept;
    CookedDependencyGraph(const CookedDependencyGraph&) = delete;
    CookedDependencyGraph& operator=(const CookedDependencyGraph&) = delete;
    ~CookedDependencyGraph() = default;

    // Registers a unique asset node.
    [[nodiscard]] std::expected<void, CookedCacheError> AddNode(CookedAssetId node);

    // Declares that `dependent` requires `dependency` to be loaded before it.
    [[nodiscard]] std::expected<void, CookedCacheError> AddDependency(
        CookedAssetId dependent, CookedAssetId dependency);

    // Computes a deterministic dependency-first topological load order via
    // iterative Kahn's algorithm with lexicographical (kind, key) tie-breaking.
    // Fails closed with MissingDependency or CycleDetected.
    [[nodiscard]] std::expected<std::vector<CookedAssetId>, CookedCacheError>
    ComputeLoadOrder() const;

    [[nodiscard]] std::size_t NodeCount() const noexcept { return nodes_.size(); }
    [[nodiscard]] std::size_t EdgeCount() const noexcept { return edges_.size(); }
    [[nodiscard]] const CookedDependencyGraphLimits& limits() const noexcept { return limits_; }

private:
    struct DependencyEdge final
    {
        CookedAssetId dependent;
        CookedAssetId dependency;

        [[nodiscard]] bool operator==(const DependencyEdge&) const noexcept = default;
        [[nodiscard]] bool operator<(const DependencyEdge& other) const noexcept
        {
            if (dependent != other.dependent)
                return dependent < other.dependent;
            return dependency < other.dependency;
        }
    };

    explicit CookedDependencyGraph(CookedDependencyGraphLimits limits) noexcept;

    CookedDependencyGraphLimits limits_{};
    std::vector<CookedAssetId> nodes_;
    std::vector<DependencyEdge> edges_;
};

// ============================================================================
// IMMUTABLE COOKED GENERATION SNAPSHOT & CACHE (SDK-3 / SDK-6)
// ============================================================================
class CookedAssetSnapshot final
{
public:
    struct Entry final
    {
        asset::CookedChunkKind kind = asset::CookedChunkKind::SpatialMesh;
        std::string key;
        std::shared_ptr<const asset::CookedAssetChunk> chunk;
    };

    CookedAssetSnapshot(CookedGenerationId generation,
                        std::uint64_t logical_bytes,
                        std::vector<Entry> sorted_entries) noexcept;

    [[nodiscard]] CookedGenerationId generation() const noexcept { return generation_; }
    [[nodiscard]] std::uint64_t logical_bytes() const noexcept { return logical_bytes_; }
    [[nodiscard]] std::size_t ChunkCount() const noexcept { return entries_.size(); }

    // [any thread; immutable; O(log N)]
    [[nodiscard]] std::shared_ptr<const asset::CookedAssetChunk> Find(
        asset::CookedChunkKind kind, std::string_view key) const noexcept;

    [[nodiscard]] std::shared_ptr<const asset::SpatialMeshIR> FindSpatialMesh(
        std::string_view key) const noexcept;
    [[nodiscard]] std::shared_ptr<const asset::MaterialCatalogIR> FindMaterialCatalog(
        std::string_view key) const noexcept;
    [[nodiscard]] std::shared_ptr<const asset::TextureStorageIR> FindTextureStorage(
        std::string_view key) const noexcept;
    [[nodiscard]] std::shared_ptr<const asset::MonoPcm16IR> FindMonoPcm16(
        std::string_view key) const noexcept;
    [[nodiscard]] std::shared_ptr<const asset::ModelIR> FindModel(
        std::string_view key) const noexcept;
    [[nodiscard]] std::shared_ptr<const asset::CookedAnimationClipIR> FindAnimationClip(
        std::string_view key) const noexcept;
    [[nodiscard]] std::shared_ptr<const asset::CookedAnimationClipIR> FindAnimationClipByName(
        std::string_view clip_name) const noexcept;
    [[nodiscard]] std::shared_ptr<const asset::CookedSceneManifestIR> FindSceneManifest(
        std::string_view key = "scene/manifest") const noexcept;

private:
    CookedGenerationId generation_ = 0U;
    std::uint64_t logical_bytes_ = 0U;
    std::vector<Entry> entries_;
};

struct CookedAssetCacheConfig final
{
    std::uint32_t maximum_generations = 8U;
    std::uint32_t maximum_total_chunks = 8192U;
    std::uint64_t maximum_total_bytes = 256ULL * 1024ULL * 1024ULL;
    asset::CookedContainerLimits container_limits{};
};

inline constexpr std::uint32_t kCookedCacheHardMaxGenerations = 64U;
inline constexpr std::uint32_t kCookedCacheHardMaxTotalChunks = 65536U;
inline constexpr std::uint64_t kCookedCacheHardMaxTotalBytes =
    1024ULL * 1024ULL * 1024ULL;

class CookedAssetCache final
{
public:
    // [game/control thread]
    [[nodiscard]] static std::expected<CookedAssetCache, CookedCacheError> Create(
        CookedAssetCacheConfig config = {});

    CookedAssetCache(CookedAssetCache&& other) noexcept;
    CookedAssetCache& operator=(CookedAssetCache&& other) noexcept;
    CookedAssetCache(const CookedAssetCache&) = delete;
    CookedAssetCache& operator=(const CookedAssetCache&) = delete;
    ~CookedAssetCache() = default;

    // [game/frame-boundary thread] Transactional immutable publication. Builds
    // and validates the entire new generation before atomically swapping the
    // active snapshot. Any validation, budget, or allocation failure leaves the
    // live active generation 100% untouched.
    [[nodiscard]] std::expected<CookedGenerationId, CookedCacheError> PublishPackage(
        asset::CookedAssetPackage package);

    // [game/frame-boundary thread] Reads an OOCOOK01 file via
    // ReadCookedPackageFile (rejecting symlinks/reparse points and verifying
    // SHA-256 + IR invariants) and publishes it transactionally.
    [[nodiscard]] std::expected<CookedGenerationId, CookedCacheError> PublishFile(
        const std::filesystem::path& path);

    // [game/frame-boundary thread] Releases all non-active retained generations
    // from the cache's budget accounting. Callers holding previously fetched
    // shared_ptr snapshots or chunks remain valid until they drop them.
    std::size_t RetireOldGenerations() noexcept;

    [[nodiscard]] CookedGenerationId ActiveGeneration() const noexcept
    {
        return active_generation_;
    }
    [[nodiscard]] std::shared_ptr<const CookedAssetSnapshot> ActiveSnapshot() const noexcept
    {
        return active_snapshot_;
    }

    // Convenience O(log N) lookups against the currently active generation.
    [[nodiscard]] std::shared_ptr<const asset::CookedAssetChunk> Find(
        asset::CookedChunkKind kind, std::string_view key) const noexcept;
    [[nodiscard]] std::shared_ptr<const asset::SpatialMeshIR> FindSpatialMesh(
        std::string_view key) const noexcept;
    [[nodiscard]] std::shared_ptr<const asset::MaterialCatalogIR> FindMaterialCatalog(
        std::string_view key) const noexcept;
    [[nodiscard]] std::shared_ptr<const asset::TextureStorageIR> FindTextureStorage(
        std::string_view key) const noexcept;
    [[nodiscard]] std::shared_ptr<const asset::MonoPcm16IR> FindMonoPcm16(
        std::string_view key) const noexcept;
    [[nodiscard]] std::shared_ptr<const asset::ModelIR> FindModel(
        std::string_view key) const noexcept;
    [[nodiscard]] std::shared_ptr<const asset::CookedAnimationClipIR> FindAnimationClip(
        std::string_view key) const noexcept;
    [[nodiscard]] std::shared_ptr<const asset::CookedAnimationClipIR> FindAnimationClipByName(
        std::string_view clip_name) const noexcept;
    [[nodiscard]] std::shared_ptr<const asset::CookedSceneManifestIR> FindSceneManifest(
        std::string_view key = "scene/manifest") const noexcept;

    [[nodiscard]] std::size_t RetainedGenerationCount() const noexcept
    {
        return retained_generations_.size();
    }
    [[nodiscard]] std::uint64_t RetainedChunkCount() const noexcept
    {
        return retained_chunk_count_;
    }
    [[nodiscard]] std::uint64_t RetainedBytes() const noexcept { return retained_bytes_; }
    [[nodiscard]] const CookedAssetCacheConfig& config() const noexcept { return config_; }

private:
    explicit CookedAssetCache(CookedAssetCacheConfig config) noexcept;

    CookedAssetCacheConfig config_{};
    CookedGenerationId active_generation_ = 0U;
    std::shared_ptr<const CookedAssetSnapshot> active_snapshot_;
    std::vector<std::shared_ptr<const CookedAssetSnapshot>> retained_generations_;
    std::uint64_t retained_chunk_count_ = 0U;
    std::uint64_t retained_bytes_ = 0U;
};
} // namespace omega::runtime
