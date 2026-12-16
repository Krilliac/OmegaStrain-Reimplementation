#pragma once

#include "omega/runtime/runtime_settings.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace omega::runtime
{
// Hard byte cap for the ASCII key=value crash-recovery sentinel file.
inline constexpr std::size_t kCrashSentinelMaxBytes = 512U;

// Conservative safe-mode bounds applied by ApplySafeModeDefaults().
inline constexpr std::size_t kSafeModeMaxWorkerCount = 2U;
inline constexpr std::uint32_t kSafeModeMaxStepsPerFrame = 2U;

enum class CrashRecoveryErrorCode : std::uint8_t
{
    UnsafePath = 0U,
    MalformedSentinel,
    LimitExceeded,
    IoError,
};

[[nodiscard]] constexpr std::string_view CrashRecoveryErrorCodeName(
    const CrashRecoveryErrorCode code) noexcept
{
    switch (code)
    {
    case CrashRecoveryErrorCode::UnsafePath:
        return "unsafe-path";
    case CrashRecoveryErrorCode::MalformedSentinel:
        return "malformed-sentinel";
    case CrashRecoveryErrorCode::LimitExceeded:
        return "limit-exceeded";
    case CrashRecoveryErrorCode::IoError:
        return "io-error";
    }
    return "unknown";
}

// Sanitized crash-recovery error. Messages are fixed compile-time categories and never
// interpolate raw host paths, usernames, or sentinel file contents.
struct CrashRecoveryError
{
    CrashRecoveryErrorCode code = CrashRecoveryErrorCode::IoError;
    std::string message;
};

// Owned inspection summary of the crash-recovery sentinel state. Trivially copyable and
// standard-layout; carries no filesystem handles or host paths.
struct CrashRecoveryInspection
{
    bool sentinel_present = false;
    bool prior_unclean_exit = false;
    std::uint8_t consecutive_unclean_starts = 0U;
    bool recommend_safe_mode = false;
};

// [game thread / launcher UI thread; reentrant on distinct paths] Inspects the crash-recovery
// sentinel file without modifying disk state.
// - Rejects empty paths, `..` traversal, leaf symlinks/non-regular entries, and ancestor
//   symlinks/junctions with `UnsafePath`.
// - Missing file (or missing non-link parent directory) returns an empty inspection
//   (`sentinel_present = false, prior_unclean_exit = false, consecutive_unclean_starts = 0,
//   recommend_safe_mode = false`).
// - Valid active sentinel returns `sentinel_present = true, prior_unclean_exit = true,
//   consecutive_unclean_starts = N (N >= 1), recommend_safe_mode = true`.
// - Corrupt/malformed sentinel returns `MalformedSentinel`; oversized (> 512 B) returns
//   `LimitExceeded`.
[[nodiscard]] std::expected<CrashRecoveryInspection, CrashRecoveryError>
InspectCrashRecoverySentinel(const std::filesystem::path& sentinel_path) noexcept;

// [game thread, startup] Begins an active runtime session by inspecting any preexisting sentinel,
// incrementing the unclean-start counter (clamped at 255), and atomically writing the active
// sentinel (`schema=OOCRASH1\nstate=active\nconsecutive_unclean=<next>\n`) via an exclusively
// created sibling temporary file and rename.
// Durability note: uses atomic temp+rename without fsync, guaranteeing survival across process
// crashes (not sudden OS kernel panics or power loss).
// - Missing prior sentinel -> prior_unclean = 0, writes 1, returns
//   `sentinel_present = true, prior_unclean_exit = false, consecutive_unclean_starts = 1,
//   recommend_safe_mode = false`.
// - Valid active prior sentinel with count N -> writes min(255, N + 1), returns
//   `sentinel_present = true, prior_unclean_exit = true, consecutive_unclean_starts = next,
//   recommend_safe_mode = true`.
// - Corrupt/truncated/oversized existing regular sentinel -> treats prior_unclean = 1, writes 2,
//   and returns `prior_unclean_exit = true, recommend_safe_mode = true` so a partial crash still
//   activates safe mode.
[[nodiscard]] std::expected<CrashRecoveryInspection, CrashRecoveryError>
BeginCrashRecoverySession(const std::filesystem::path& sentinel_path) noexcept;

// [game thread, shutdown / launcher UI thread] Validates path safety and removes the sentinel
// file from disk so clean shutdown leaves zero residual sentinel file in the profile directory.
// Succeeds cleanly when the sentinel file is already absent.
// Durability note: removes the sentinel without directory fsync; like BeginCrashRecoverySession's
// atomic temp+rename without fsync, transitions are guaranteed across process crashes (not sudden
// OS kernel panics or power loss).
[[nodiscard]] std::expected<void, CrashRecoveryError> MarkCleanShutdown(
    const std::filesystem::path& sentinel_path) noexcept;

// [any thread; pure] Returns a conservative safe-mode copy of `settings` without mutating any
// files: disables `gamepad_enabled`, clamps `jobs.worker_count` into [1, 2], and clamps
// `frame.max_steps_per_frame` into [1, 2] while preserving all other settings.
[[nodiscard]] RuntimeSettings ApplySafeModeDefaults(const RuntimeSettings& settings) noexcept;
} // namespace omega::runtime
