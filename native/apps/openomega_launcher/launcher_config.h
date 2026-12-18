#pragma once

#include "omega/runtime/crash_recovery_sentinel.h"
#include "omega/runtime/runtime_settings.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>

namespace omega::launcher
{
// Typed launcher-facing crash-recovery classification so UI hosts never need
// to parse error prose or include runtime headers directly.
enum class LauncherCrashRecoveryStatus : std::uint8_t
{
    Clean = 0U,
    SafeModeRecommended,
    MalformedSentinel,
    Unavailable,
};

// Owned, trivially copyable value summary of sibling sentinel inspection.
// Carries no filesystem handles, host paths, or raw sentinel contents.
struct LauncherCrashRecoveryReport final
{
    LauncherCrashRecoveryStatus status = LauncherCrashRecoveryStatus::Clean;
    std::uint8_t consecutive_unclean_starts = 0U;

    [[nodiscard]] constexpr bool NeedsSafeModeNotice() const noexcept
    {
        return status == LauncherCrashRecoveryStatus::SafeModeRecommended ||
               status == LauncherCrashRecoveryStatus::MalformedSentinel;
    }
};

// User choices owned by the prelaunch application. The game continues to
// consume these values through the project-owned runtime configuration grammar.
struct LauncherPreferences
{
    std::optional<std::filesystem::path> data_source;
    // Private owner-side selection for the fixed movie archive. It is never
    // discovered, displayed, or included in launcher diagnostics.
    std::optional<std::string> opening_movie_member;
    bool gamepad_enabled = false;
    runtime::AccessibilitySettings accessibility{};
    runtime::GraphicsSettings graphics{};
};

// [launcher UI thread] Missing files resolve to defaults. Existing files are
// parsed by the runtime configuration service, and selected paths are decoded
// as strict UTF-8. Diagnostics never include a configuration path, selected
// data path, or raw setting value.
[[nodiscard]] std::expected<LauncherPreferences, std::string> LoadLauncherPreferences(
    const std::filesystem::path& config_path);

// [launcher UI thread] Preserves parsed entries other than the three
// launcher-owned settings, validates the canonical result with the runtime
// parser, and atomically replaces the target using a same-directory temporary.
// Selected paths are encoded as strict UTF-8. Diagnostics never include a
// configuration path, selected data path, or raw setting value.
[[nodiscard]] std::expected<void, std::string> SaveLauncherPreferencesAtomically(
    const std::filesystem::path& config_path, const LauncherPreferences& preferences);

// [launcher UI thread; pure] Resolves the sibling crash-recovery sentinel path
// (`openomega-session.sentinel`) next to `config_path`. Returns an empty path
// if `config_path` is empty or does not name a regular file leaf.
[[nodiscard]] std::filesystem::path DefaultLauncherCrashSentinelPath(
    const std::filesystem::path& config_path);

// [launcher UI thread] Inspects the sibling crash-recovery sentinel next to
// `config_path` and classifies the result into a typed status without exposing
// host paths or sentinel file contents.
[[nodiscard]] LauncherCrashRecoveryReport InspectLauncherCrashRecoveryStatus(
    const std::filesystem::path& config_path) noexcept;

// [launcher UI thread] Inspects the sibling crash-recovery sentinel next to
// `config_path`. Missing sentinels resolve cleanly with `sentinel_present == false`.
// Returned error diagnostics are strictly sanitized and never include host paths
// or sentinel file contents.
[[nodiscard]] std::expected<runtime::CrashRecoveryInspection, std::string>
InspectLauncherCrashRecovery(const std::filesystem::path& config_path);

// [launcher UI thread] Clears the sibling crash-recovery sentinel next to
// `config_path` via runtime::MarkCleanShutdown so clean resets leave zero
// residual sentinel file. Returned error diagnostics never include host paths.
[[nodiscard]] std::expected<void, std::string> ClearLauncherCrashRecovery(
    const std::filesystem::path& config_path);
} // namespace omega::launcher
