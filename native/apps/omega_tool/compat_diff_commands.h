#pragma once

#include <filesystem>
#include <iostream>
#include <optional>
#include <ostream>
#include <string_view>

namespace omega::tool
{
// Bounded read-only inspection of a standard 8 MiB PS2 memory-card image
// (logical 512-byte or raw 528-byte pages). Emits structural JSON metadata
// only (layout, geometry, cluster counts, and optional top-level save
// directory file count and total bytes -- never raw save payload bytes).
// Returns 0 on success, 2 on I/O, safety, or container validation error.
[[nodiscard]] int Ps2MemcardInspect(
    const std::filesystem::path& image_path,
    std::optional<std::string_view> save_dir_name,
    std::ostream& out,
    std::ostream& err);

[[nodiscard]] inline int Ps2MemcardInspect(
    const std::filesystem::path& image_path,
    const std::optional<std::string_view> save_dir_name)
{
    return Ps2MemcardInspect(image_path, save_dir_name, std::cout, std::cerr);
}

// Structural and per-chunk digest diff of two cooked .oocook packages
// (decoded via DeserializeCookedPackageWithMigration). Emits structured JSON
// comparing container versions, migration flags, chunk counts by kind, and
// per-chunk (kind, key) SHA-256 digests (added, removed, changed, unchanged).
// Returns 0 when identical, 1 when differences exist, and 2 on error.
[[nodiscard]] int DiffCookedPackages(
    const std::filesystem::path& left_path,
    const std::filesystem::path& right_path,
    std::ostream& out,
    std::ostream& err);

[[nodiscard]] inline int DiffCookedPackages(
    const std::filesystem::path& left_path,
    const std::filesystem::path& right_path)
{
    return DiffCookedPackages(left_path, right_path, std::cout, std::cerr);
}
} // namespace omega::tool
