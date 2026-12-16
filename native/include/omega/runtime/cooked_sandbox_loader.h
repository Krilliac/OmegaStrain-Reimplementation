#pragma once

#include "omega/asset/audio_ir.h"
#include "omega/asset/level_spatial_ir.h"

#include <cstdint>
#include <expected>
#include <filesystem>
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
};

// Tighten-only safety budgets for cooked sandbox loading.
struct CookedSandboxLoadLimits
{
    std::uint64_t maximum_package_bytes = 64ULL * 1024ULL * 1024ULL;
    std::uint32_t maximum_spatial_chunks = 256U;
    std::uint32_t maximum_audio_clips = 16U;
};

// [file I/O thread] Loads and verifies one OOCOOK01 package file (rejecting
// symlinks/reparse points, oversized files, and corrupt SHA-256 digests) and
// extracts its SpatialMeshIR chunks into `spatial.terrain_cells` plus optional
// MonoPcm16IR clips into `audio_clips`. Fails closed with identity-free error
// text if the package is invalid or contains zero renderable spatial meshes.
[[nodiscard]] std::expected<CookedSandboxScene, std::string>
LoadCookedSandboxSceneFromFile(
    const std::filesystem::path& path,
    const CookedSandboxLoadLimits& limits = CookedSandboxLoadLimits{});
} // namespace omega::runtime
