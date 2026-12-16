#pragma once

#include <filesystem>
#include <optional>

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

// Bounded read-only provisional VUM visual-geometry inspection of a single
// regular file. Prints ONLY identity-free aggregate counts and numeric bounds
// JSON on stdout (no paths, names, or payload bytes).
[[nodiscard]] int VumVisualInspectFile(const std::filesystem::path& path);

// Bounded read-only provisional POP game-objects inspection of a single
// regular file. Prints ONLY identity-free aggregate counts and numeric bounds
// JSON on stdout (no paths, model names, IDs, or payload bytes).
[[nodiscard]] int PopObjectsInspectFile(const std::filesystem::path& path);
} // namespace omega::tool
