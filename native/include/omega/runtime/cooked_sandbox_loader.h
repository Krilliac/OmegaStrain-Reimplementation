#pragma once

#include "omega/asset/audio_ir.h"
#include "omega/asset/cooked_asset_container.h"
#include "omega/asset/level_spatial_ir.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace omega::runtime
{
// Project-owned retail-free scene extracted from an OOCOOK01 package for the
// developer-only --3d-sandbox route (M9 retail-free cooked boot). Asserts no
// retail level, archive, or audio parity.
struct CookedSandboxScene
{
    asset::LevelSpatialIR spatial;
    std::vector<asset::MonoPcm16IR> audio_clips;
    std::uint32_t total_package_chunks = 0U;
    std::uint32_t spatial_chunk_count = 0U;
    std::uint32_t audio_chunk_count = 0U;
    // Optional gameplay manifest chunk (`CookedChunkKind::SceneManifest`)
    // carrying authored spawn, triggers, covers, objectives, and patrols.
    std::optional<asset::CookedSceneManifestIR> scene_manifest;
    // Optional exact in-memory OOCOOK01 package captured during the single file
    // read so CookedAssetCache::PublishPackage can commit the identical bytes
    // without a TOCTOU second disk read.
    std::optional<asset::CookedAssetPackage> staged_package;
};

// Tighten-only safety budgets for cooked sandbox loading.
struct CookedSandboxLoadLimits
{
    std::uint64_t maximum_package_bytes = 64ULL * 1024ULL * 1024ULL;
    std::uint32_t maximum_spatial_chunks = 256U;
    std::uint32_t maximum_audio_clips = 16U;
};

struct StagedCookedSandboxLoad
{
    CookedSandboxScene scene;
    asset::CookedAssetPackage package;
};

// [any thread; reentrant] Extracts a CookedSandboxScene from one already-read
// in-memory OOCOOK01 package. Fails closed with identity-free error text if
// limits are invalid or the package contains zero renderable spatial meshes.
[[nodiscard]] std::expected<CookedSandboxScene, std::string>
LoadCookedSandboxSceneFromPackage(
    const asset::CookedAssetPackage& package,
    const CookedSandboxLoadLimits& limits = CookedSandboxLoadLimits{});

// [file I/O thread] Single-read transactional staging helper: reads and verifies
// one OOCOOK01 package file ONCE (rejecting symlinks/reparse points, oversized
// files, and corrupt SHA-256 digests), extracts CookedSandboxScene from that
// exact in-memory package, and returns both scene and package so the caller can
// build GPU presentation before committing into CookedAssetCache::PublishPackage.
[[nodiscard]] std::expected<StagedCookedSandboxLoad, std::string>
LoadCookedSandboxSceneAndStagePackageFromFile(
    const std::filesystem::path& path,
    const asset::CookedContainerLimits& container_limits = {},
    const CookedSandboxLoadLimits& limits = CookedSandboxLoadLimits{});

// [file I/O thread] Loads and verifies one OOCOOK01 package file (rejecting
// symlinks/reparse points, oversized files, and corrupt SHA-256 digests) and
// extracts its SpatialMeshIR chunks into `spatial.terrain_cells` plus optional
// MonoPcm16IR clips into `audio_clips`, attaching the exact single-read package
// in `staged_package`. Fails closed with identity-free error text if the
// package is invalid or contains zero renderable spatial meshes.
[[nodiscard]] std::expected<CookedSandboxScene, std::string>
LoadCookedSandboxSceneFromFile(
    const std::filesystem::path& path,
    const CookedSandboxLoadLimits& limits = CookedSandboxLoadLimits{});
} // namespace omega::runtime
