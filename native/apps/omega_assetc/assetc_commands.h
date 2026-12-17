#pragma once

#include <iostream>
#include <span>
#include <string_view>

namespace omega::assetc
{
// Exit codes for the standalone SDK-3 `omega_assetc` CLI.
// All stdout/stderr output is strictly identity-free (zero host paths,
// filenames, asset keys, or raw payload bytes).
inline constexpr int kExitSuccess = 0;
inline constexpr int kExitIoOrUnsafePath = 1;
inline constexpr int kExitValidationFailed = 2;
inline constexpr int kExitUsageError = 64;

// [main thread] Dispatches `omega_assetc` CLI arguments (`cook-tree`,
// `cook-scene` [with optional `--export-glb`], `cook-glb`, `cook-level`,
// `verify-package`, `inspect-package`, `export-package`, or `--help`) and
// writes deterministic, path-free JSON to `out` on success or static error
// text to `err` on failure. Never prints any host input/output path or
// filename.
[[nodiscard]] int RunAssetcCli(
    std::span<const std::string_view> args,
    std::ostream& out,
    std::ostream& err) noexcept;
} // namespace omega::assetc
