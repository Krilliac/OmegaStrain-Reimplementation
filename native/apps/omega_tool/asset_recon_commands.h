#pragma once

#include <filesystem>
#include <optional>
#include <string_view>

namespace omega::tool
{
// Runs clean-room directory reconnaissance and prints ONLY the identity-free
// public aggregate JSON report on stdout. Optional private_jsonl_path writes
// owner-private verbose records as JSONL when explicitly requested.
// Fails closed with empty stdout and identity-free stderr on invalid/unsafe
// roots, configuration errors, or private-sink write errors.
[[nodiscard]] int AssetReconTree(
    const std::filesystem::path& root,
    const std::optional<std::filesystem::path>& private_jsonl_path);

// Runs clean-room ISO9660 image reconnaissance and prints ONLY the identity-free
// public aggregate JSON report on stdout. Optional private_jsonl_path writes
// owner-private verbose records as JSONL when explicitly requested.
// Fails closed with empty stdout and identity-free stderr on invalid/unsafe
// ISO9660 inputs, configuration errors, or private-sink write errors.
[[nodiscard]] int AssetReconIso(
    const std::filesystem::path& iso_path,
    const std::optional<std::filesystem::path>& private_jsonl_path);

// Bounded read-only provisional VUM visual-geometry inspection of a single
// regular file. Prints ONLY identity-free aggregate counts and numeric bounds
// JSON on stdout (no paths, names, or payload bytes).
[[nodiscard]] int VumVisualInspectFile(const std::filesystem::path& path);

// Bounded read-only provisional POP game-objects inspection of a single
// regular file. Prints ONLY identity-free aggregate counts and numeric bounds
// JSON on stdout (no paths, model names, IDs, or payload bytes).
[[nodiscard]] int PopObjectsInspectFile(const std::filesystem::path& path);

// Bounded single-read load of a project-authored OOSCENE1 source file,
// compilation to a canonical CookedAssetPackage, and atomic export of every
// SpatialMeshIR chunk with box-projected UVs and an embedded procedural
// checker PNG into self-contained glTF 2.0 .glb files beneath out_dir.
// Prints ONLY an identity-free aggregate JSON summary on stdout.
[[nodiscard]] int ExportOosceneGlb(
    const std::filesystem::path& scene_path,
    const std::filesystem::path& out_dir);

// Bounded single-read provisional VUM visual-geometry decode bridged through
// content::BuildLevelVisualPreviewBatch and atomically exported as textured
// glTF 2.0 .glb diagnostic previews beneath out_dir. Prints ONLY an
// identity-free aggregate JSON summary (with provisional=true) on stdout.
[[nodiscard]] int VumVisualExportGlb(
    const std::filesystem::path& vum_path,
    const std::filesystem::path& out_dir);

// Bounded single-read inspection of a project-authored OOSCENE1 source file
// via ParseProjectSceneSource. Rejects ancestor/leaf symlinks, junctions, and
// `..` traversal, and prints ONLY a deterministic path-free aggregate JSON
// summary on stdout.
[[nodiscard]] int InspectOosceneFile(const std::filesystem::path& scene_path);

// Bounded single-read validation of a self-contained glTF 2.0 .glb binary via
// asset::ImportSpatialMeshFromGlb. Rejects ancestor/leaf symlinks, junctions,
// and `..` traversal, and prints ONLY a deterministic path-free aggregate JSON
// summary on stdout.
[[nodiscard]] int ValidateGlbFile(const std::filesystem::path& glb_path);

// Validates an ISO9660 game-disc image via GameDataService::Open, enumerates
// available level directories and optional opening-movie archive status, and
// prints ONLY a deterministic identity-free JSON summary on stdout. Never
// echoes arbitrary untrusted directory names or host paths.
[[nodiscard]] int IsoListLevels(const std::filesystem::path& iso_path);

// Read-only structural inventory from a plain directory or ISO9660 image.
// Borrows both inputs for this call; owns its mounted service and temporary output.
// CLI-thread only (stdout/stderr); no shared mutable state or ownership transfers.
// Emits deterministic numeric/boolean counts, never source identities or payloads.
[[nodiscard]] int LevelModelInventory(
    const std::filesystem::path& source, std::string_view level_code);

// Same borrowed-source ownership and CLI-thread output contract as LevelModelInventory;
// inspects only the fixed shared COMMON scope, with no caller-selected prefix.
[[nodiscard]] int CommonModelInventory(const std::filesystem::path& source);

// Borrows the immutable source for this call; owns the mounted service and output.
// CLI-thread only (stdout/stderr), with no ownership transfer or shared mutable state.
// Emits only fixed coverage schema fields or a fixed failure category; contains exceptions.
[[nodiscard]] int ModelNameCoverage(const std::filesystem::path& source);

// Same borrowed-source ownership, CLI-thread output and exception contract;
// emits only whole-source stream counts after the service's cohort checks.
[[nodiscard]] int ModelStreamCoverage(const std::filesystem::path& source);

// Same borrowed immutable source, CLI-thread output and exception contract;
// owns bounded temporary output, with no ownership transfer or retained payload.
// Emits only whole-source array counts after the service's cohort checks.
[[nodiscard]] int ModelArrayCoverage(const std::filesystem::path& source);
} // namespace omega::tool
