#include "omega/runtime/crash_recovery_sentinel.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace omega::runtime
{
namespace
{
constexpr std::string_view kSchemaKey = "schema";
constexpr std::string_view kSchemaValue = "OOCRASH1";
constexpr std::string_view kStateKey = "state";
constexpr std::string_view kStateActiveValue = "active";
constexpr std::string_view kConsecutiveUncleanKey = "consecutive_unclean";
constexpr std::size_t kMaxTempReservationAttempts = 16U;

[[nodiscard]] CrashRecoveryError MakeError(
    const CrashRecoveryErrorCode code, const std::string_view message) noexcept
{
    try
    {
        return CrashRecoveryError{
            .code = code,
            .message = std::string(message),
        };
    }
    catch (...)
    {
        return CrashRecoveryError{
            .code = code,
            .message = {},
        };
    }
}

[[nodiscard]] bool IsNotFoundStatus(
    const std::filesystem::file_status st, const std::error_code ec) noexcept
{
    if (st.type() == std::filesystem::file_type::not_found)
        return !ec || ec == std::errc::no_such_file_or_directory;
    return ec == std::errc::no_such_file_or_directory;
}

[[nodiscard]] bool IsNonLinkDirectory(const std::filesystem::file_status st) noexcept
{
    return !std::filesystem::is_symlink(st) &&
           st.type() == std::filesystem::file_type::directory;
}

[[nodiscard]] bool IsNonLinkRegular(const std::filesystem::file_status st) noexcept
{
    return !std::filesystem::is_symlink(st) &&
           st.type() == std::filesystem::file_type::regular;
}

enum class PathChainState : std::uint8_t
{
    ExistingRegularLeaf = 0U,
    MissingLeaf,
    MissingParent,
    Unsafe,
};

struct PathChainCheck final
{
    PathChainState state = PathChainState::Unsafe;
    std::filesystem::path abs_path;
};

// Walks every component from root downward via symlink_status without following symlinks,
// NTFS junctions, or other reparse points, and strictly rejects empty paths and `..` traversal.
[[nodiscard]] PathChainCheck VerifySentinelPathChain(
    const std::filesystem::path& raw_path) noexcept
{
    try
    {
        if (raw_path.empty())
            return PathChainCheck{.state = PathChainState::Unsafe, .abs_path = {}};

        const std::filesystem::path filename = raw_path.filename();
        if (filename.empty() || filename == "." || filename == "..")
            return PathChainCheck{.state = PathChainState::Unsafe, .abs_path = {}};

        for (const auto& part : raw_path)
        {
            if (part == "..")
                return PathChainCheck{.state = PathChainState::Unsafe, .abs_path = {}};
        }

        std::error_code ec;
        std::filesystem::path abs_path = raw_path;
        if (!abs_path.is_absolute())
        {
            abs_path = std::filesystem::absolute(raw_path, ec);
            if (ec || !abs_path.is_absolute())
                return PathChainCheck{.state = PathChainState::Unsafe, .abs_path = {}};
        }

        std::vector<std::filesystem::path> components;
        for (const auto& part : abs_path.relative_path())
        {
            if (part == "..")
                return PathChainCheck{.state = PathChainState::Unsafe, .abs_path = {}};
            if (!part.empty() && part != ".")
                components.push_back(part);
        }
        if (components.empty())
            return PathChainCheck{.state = PathChainState::Unsafe, .abs_path = {}};

        std::filesystem::path current = abs_path.root_path();
        for (std::size_t index = 0U; index + 1U < components.size(); ++index)
        {
            current /= components[index];
            ec.clear();
            const auto st = std::filesystem::symlink_status(current, ec);
            if (IsNotFoundStatus(st, ec))
            {
                return PathChainCheck{
                    .state = PathChainState::MissingParent,
                    .abs_path = std::move(abs_path),
                };
            }
            if (ec || !IsNonLinkDirectory(st))
                return PathChainCheck{.state = PathChainState::Unsafe, .abs_path = {}};
        }

        current /= components.back();
        ec.clear();
        const auto leaf_status = std::filesystem::symlink_status(current, ec);
        if (IsNotFoundStatus(leaf_status, ec))
        {
            return PathChainCheck{
                .state = PathChainState::MissingLeaf,
                .abs_path = std::move(abs_path),
            };
        }
        if (ec || !IsNonLinkRegular(leaf_status))
            return PathChainCheck{.state = PathChainState::Unsafe, .abs_path = {}};

        return PathChainCheck{
            .state = PathChainState::ExistingRegularLeaf,
            .abs_path = std::move(abs_path),
        };
    }
    catch (...)
    {
        return PathChainCheck{.state = PathChainState::Unsafe, .abs_path = {}};
    }
}

[[nodiscard]] std::expected<std::uint8_t, CrashRecoveryError> ParseSentinelText(
    const std::string_view text) noexcept
{
    if (text.size() > kCrashSentinelMaxBytes)
    {
        return std::unexpected(MakeError(CrashRecoveryErrorCode::LimitExceeded,
            "crash recovery sentinel exceeds maximum 512-byte limit"));
    }
    if (text.empty())
    {
        return std::unexpected(MakeError(
            CrashRecoveryErrorCode::MalformedSentinel, "crash recovery sentinel is empty"));
    }
    for (const char ch : text)
    {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte == 0U || byte >= 0x7FU || (byte < 0x20U && byte != '\n' && byte != '\r'))
        {
            return std::unexpected(MakeError(CrashRecoveryErrorCode::MalformedSentinel,
                "crash recovery sentinel contains non-ASCII or control bytes"));
        }
    }

    bool seen_schema = false;
    bool seen_state = false;
    bool seen_consecutive = false;
    std::uint8_t consecutive_unclean = 0U;

    std::size_t cursor = 0U;
    while (cursor < text.size())
    {
        const std::size_t newline = text.find('\n', cursor);
        const bool has_newline = newline != std::string_view::npos;
        std::string_view line = text.substr(
            cursor, has_newline ? (newline - cursor) : (text.size() - cursor));
        cursor = has_newline ? (newline + 1U) : text.size();

        if (has_newline && !line.empty() && line.back() == '\r')
            line.remove_suffix(1U);
        if (line.find('\r') != std::string_view::npos)
        {
            return std::unexpected(MakeError(CrashRecoveryErrorCode::MalformedSentinel,
                "crash recovery sentinel contains stray carriage return"));
        }
        if (line.empty())
        {
            return std::unexpected(MakeError(CrashRecoveryErrorCode::MalformedSentinel,
                "crash recovery sentinel contains unexpected empty line"));
        }

        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos || eq == 0U || eq + 1U >= line.size())
        {
            return std::unexpected(MakeError(CrashRecoveryErrorCode::MalformedSentinel,
                "crash recovery sentinel line must use key=value syntax"));
        }
        const std::string_view key = line.substr(0U, eq);
        const std::string_view value = line.substr(eq + 1U);

        if (key == kSchemaKey)
        {
            if (seen_schema || value != kSchemaValue)
            {
                return std::unexpected(MakeError(CrashRecoveryErrorCode::MalformedSentinel,
                    "crash recovery sentinel schema is invalid or duplicated"));
            }
            seen_schema = true;
        }
        else if (key == kStateKey)
        {
            if (seen_state || value != kStateActiveValue)
            {
                return std::unexpected(MakeError(CrashRecoveryErrorCode::MalformedSentinel,
                    "crash recovery sentinel state is invalid or duplicated"));
            }
            seen_state = true;
        }
        else if (key == kConsecutiveUncleanKey)
        {
            if (seen_consecutive)
            {
                return std::unexpected(MakeError(CrashRecoveryErrorCode::MalformedSentinel,
                    "crash recovery sentinel duplicates consecutive_unclean"));
            }
            if (value.empty() || value.size() > 3U || value.front() == '0')
            {
                return std::unexpected(MakeError(CrashRecoveryErrorCode::MalformedSentinel,
                    "crash recovery sentinel counter must be a canonical integer in [1, 255]"));
            }
            for (const char digit : value)
            {
                if (digit < '0' || digit > '9')
                {
                    return std::unexpected(MakeError(CrashRecoveryErrorCode::MalformedSentinel,
                        "crash recovery sentinel counter contains non-digit bytes"));
                }
            }
            unsigned int parsed = 0U;
            const auto conversion =
                std::from_chars(value.data(), value.data() + value.size(), parsed, 10);
            if (conversion.ec != std::errc{} ||
                conversion.ptr != value.data() + value.size() || parsed < 1U || parsed > 255U)
            {
                return std::unexpected(MakeError(CrashRecoveryErrorCode::MalformedSentinel,
                    "crash recovery sentinel counter is outside [1, 255]"));
            }
            consecutive_unclean = static_cast<std::uint8_t>(parsed);
            seen_consecutive = true;
        }
        else
        {
            return std::unexpected(MakeError(CrashRecoveryErrorCode::MalformedSentinel,
                "crash recovery sentinel contains an unknown key"));
        }
    }

    if (!seen_schema || !seen_state || !seen_consecutive)
    {
        return std::unexpected(MakeError(CrashRecoveryErrorCode::MalformedSentinel,
            "crash recovery sentinel is missing required fields"));
    }
    return consecutive_unclean;
}

[[nodiscard]] std::expected<CrashRecoveryInspection, CrashRecoveryError> ReadExistingSentinel(
    const std::filesystem::path& sentinel_path) noexcept
{
    try
    {
        std::error_code ec;
        const std::uintmax_t reported_size = std::filesystem::file_size(sentinel_path, ec);
        if (ec)
        {
            return std::unexpected(MakeError(
                CrashRecoveryErrorCode::IoError, "unable to inspect crash recovery sentinel size"));
        }
        if (reported_size > kCrashSentinelMaxBytes)
        {
            return std::unexpected(MakeError(CrashRecoveryErrorCode::LimitExceeded,
                "crash recovery sentinel file exceeds maximum 512-byte limit"));
        }

        std::ifstream input(sentinel_path, std::ios::binary);
        if (!input)
        {
            return std::unexpected(MakeError(
                CrashRecoveryErrorCode::IoError, "unable to open crash recovery sentinel file"));
        }

        // Single bounded read (+1 sentinel byte detects concurrent growth past 512 bytes).
        std::array<char, kCrashSentinelMaxBytes + 1U> scratch{};
        std::size_t total_read = 0U;
        while (total_read < scratch.size())
        {
            input.read(scratch.data() + total_read,
                static_cast<std::streamsize>(scratch.size() - total_read));
            const std::streamsize got = input.gcount();
            if (got <= 0)
                break;
            total_read += static_cast<std::size_t>(got);
            if (input.eof())
                break;
        }
        if (input.bad())
        {
            return std::unexpected(MakeError(
                CrashRecoveryErrorCode::IoError, "failed reading crash recovery sentinel file"));
        }
        if (total_read > kCrashSentinelMaxBytes)
        {
            return std::unexpected(MakeError(CrashRecoveryErrorCode::LimitExceeded,
                "crash recovery sentinel file exceeds maximum 512-byte limit"));
        }

        const auto parsed = ParseSentinelText(std::string_view(scratch.data(), total_read));
        if (!parsed)
            return std::unexpected(parsed.error());

        return CrashRecoveryInspection{
            .sentinel_present = true,
            .prior_unclean_exit = true,
            .consecutive_unclean_starts = *parsed,
            .recommend_safe_mode = true,
        };
    }
    catch (...)
    {
        return std::unexpected(MakeError(
            CrashRecoveryErrorCode::IoError, "crash recovery sentinel read failed unexpectedly"));
    }
}

[[nodiscard]] std::expected<void, CrashRecoveryError> WriteSentinelAtomically(
    const std::filesystem::path& sentinel_path, const std::uint8_t consecutive_unclean) noexcept
{
    try
    {
        const std::string payload =
            "schema=OOCRASH1\nstate=active\nconsecutive_unclean=" +
            std::to_string(static_cast<unsigned int>(consecutive_unclean)) + "\n";
        if (payload.size() > kCrashSentinelMaxBytes)
        {
            return std::unexpected(MakeError(CrashRecoveryErrorCode::LimitExceeded,
                "serialized crash recovery sentinel exceeds maximum byte limit"));
        }

        static std::atomic<std::uint64_t> temp_counter{0U};
        const std::uint64_t stamp = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());

        std::filesystem::path temp_path;
        {
            std::ofstream output;
            for (std::size_t attempt = 0U; attempt < kMaxTempReservationAttempts; ++attempt)
            {
                const std::uint64_t seq = temp_counter.fetch_add(1U, std::memory_order_relaxed);
                std::filesystem::path candidate = sentinel_path;
                candidate += ".sentinel.tmp." + std::to_string(stamp) + "." + std::to_string(seq);

                // Exclusive open (C++23 std::ios::noreplace) eliminates the check-then-open
                // symlink clobber TOCTOU window: if the path exists (including as a symlink),
                // open fails without following or truncating it, and the next suffix is tried.
                output.open(candidate, std::ios::binary | std::ios::out | std::ios::noreplace);
                if (output.is_open())
                {
                    temp_path = std::move(candidate);
                    break;
                }
                output.clear();
            }
            if (!output.is_open())
            {
                return std::unexpected(MakeError(CrashRecoveryErrorCode::IoError,
                    "unable to reserve temporary crash recovery sentinel file"));
            }

            output.write(payload.data(), static_cast<std::streamsize>(payload.size()));
            output.flush();
            const bool write_ok = output.good();
            output.close();
            if (!write_ok || !output)
            {
                std::error_code rm_ec;
                std::filesystem::remove(temp_path, rm_ec);
                return std::unexpected(MakeError(CrashRecoveryErrorCode::IoError,
                    "failed writing temporary crash recovery sentinel file"));
            }
        }

        const PathChainCheck pre_commit_check = VerifySentinelPathChain(sentinel_path);
        if (pre_commit_check.state != PathChainState::MissingLeaf &&
            pre_commit_check.state != PathChainState::ExistingRegularLeaf)
        {
            std::error_code rm_ec;
            std::filesystem::remove(temp_path, rm_ec);
            return std::unexpected(MakeError(CrashRecoveryErrorCode::UnsafePath,
                "crash recovery sentinel path changed before atomic commit"));
        }

        std::error_code ec;
        const auto temp_st = std::filesystem::symlink_status(temp_path, ec);
        if (ec || !IsNonLinkRegular(temp_st))
        {
            std::error_code rm_ec;
            std::filesystem::remove(temp_path, rm_ec);
            return std::unexpected(MakeError(CrashRecoveryErrorCode::UnsafePath,
                "temporary crash recovery sentinel file is no longer a regular file"));
        }

        ec.clear();
        std::filesystem::rename(temp_path, pre_commit_check.abs_path, ec);
        if (ec)
        {
            std::error_code rm_ec;
            std::filesystem::remove(temp_path, rm_ec);
            return std::unexpected(MakeError(CrashRecoveryErrorCode::IoError,
                "failed committing crash recovery sentinel file"));
        }

        return {};
    }
    catch (...)
    {
        return std::unexpected(MakeError(
            CrashRecoveryErrorCode::IoError, "crash recovery sentinel write failed unexpectedly"));
    }
}
} // namespace

std::expected<CrashRecoveryInspection, CrashRecoveryError> InspectCrashRecoverySentinel(
    const std::filesystem::path& sentinel_path) noexcept
{
    const PathChainCheck path_check = VerifySentinelPathChain(sentinel_path);
    switch (path_check.state)
    {
    case PathChainState::Unsafe:
        return std::unexpected(MakeError(CrashRecoveryErrorCode::UnsafePath,
            "crash recovery sentinel path is unsafe or traverses a symbolic link"));
    case PathChainState::MissingParent:
    case PathChainState::MissingLeaf:
        return CrashRecoveryInspection{};
    case PathChainState::ExistingRegularLeaf:
        return ReadExistingSentinel(path_check.abs_path);
    }
    return std::unexpected(MakeError(CrashRecoveryErrorCode::UnsafePath,
        "crash recovery sentinel path could not be verified"));
}

std::expected<CrashRecoveryInspection, CrashRecoveryError> BeginCrashRecoverySession(
    const std::filesystem::path& sentinel_path) noexcept
{
    PathChainCheck path_check = VerifySentinelPathChain(sentinel_path);
    if (path_check.state == PathChainState::Unsafe)
    {
        return std::unexpected(MakeError(CrashRecoveryErrorCode::UnsafePath,
            "crash recovery sentinel path is unsafe or traverses a symbolic link"));
    }

    if (path_check.state == PathChainState::MissingParent)
    {
        try
        {
            const std::filesystem::path parent = path_check.abs_path.parent_path();
            if (!parent.empty())
            {
                std::error_code ec;
                std::filesystem::create_directories(parent, ec);
                if (ec)
                {
                    return std::unexpected(MakeError(CrashRecoveryErrorCode::IoError,
                        "unable to create crash recovery sentinel directory"));
                }
            }
        }
        catch (...)
        {
            return std::unexpected(MakeError(CrashRecoveryErrorCode::IoError,
                "unable to create crash recovery sentinel directory"));
        }

        path_check = VerifySentinelPathChain(path_check.abs_path);
        if (path_check.state == PathChainState::Unsafe)
        {
            return std::unexpected(MakeError(CrashRecoveryErrorCode::UnsafePath,
                "crash recovery sentinel path is unsafe or traverses a symbolic link"));
        }
        if (path_check.state == PathChainState::MissingParent)
        {
            return std::unexpected(MakeError(CrashRecoveryErrorCode::IoError,
                "unable to resolve crash recovery sentinel parent directory"));
        }
    }

    std::uint8_t prev_unclean = 0U;
    if (path_check.state == PathChainState::ExistingRegularLeaf)
    {
        const auto existing = ReadExistingSentinel(path_check.abs_path);
        if (existing)
        {
            prev_unclean = existing->consecutive_unclean_starts;
        }
        else if (existing.error().code == CrashRecoveryErrorCode::MalformedSentinel ||
                 existing.error().code == CrashRecoveryErrorCode::LimitExceeded)
        {
            // Treat a corrupt, truncated, or oversized existing sentinel as at least one prior
            // unclean exit so a mid-write crash still activates safe mode.
            prev_unclean = 1U;
        }
        else
        {
            return std::unexpected(existing.error());
        }
    }

    const bool prior_unclean = prev_unclean > 0U;
    const std::uint8_t next_unclean =
        prev_unclean == 255U ? 255U : static_cast<std::uint8_t>(prev_unclean + 1U);

    const auto written = WriteSentinelAtomically(path_check.abs_path, next_unclean);
    if (!written)
        return std::unexpected(written.error());

    return CrashRecoveryInspection{
        .sentinel_present = true,
        .prior_unclean_exit = prior_unclean,
        .consecutive_unclean_starts = next_unclean,
        .recommend_safe_mode = prior_unclean,
    };
}

std::expected<void, CrashRecoveryError> MarkCleanShutdown(
    const std::filesystem::path& sentinel_path) noexcept
{
    const PathChainCheck path_check = VerifySentinelPathChain(sentinel_path);
    switch (path_check.state)
    {
    case PathChainState::Unsafe:
        return std::unexpected(MakeError(CrashRecoveryErrorCode::UnsafePath,
            "crash recovery sentinel path is unsafe or traverses a symbolic link"));
    case PathChainState::MissingParent:
    case PathChainState::MissingLeaf:
        return {};
    case PathChainState::ExistingRegularLeaf:
        break;
    }

    try
    {
        std::error_code ec;
        std::filesystem::remove(path_check.abs_path, ec);
        if (ec && ec != std::errc::no_such_file_or_directory)
        {
            return std::unexpected(MakeError(CrashRecoveryErrorCode::IoError,
                "unable to remove crash recovery sentinel file"));
        }
        return {};
    }
    catch (...)
    {
        return std::unexpected(MakeError(CrashRecoveryErrorCode::IoError,
            "unable to remove crash recovery sentinel file"));
    }
}

RuntimeSettings ApplySafeModeDefaults(const RuntimeSettings& settings) noexcept
{
    RuntimeSettings safe = settings;
    safe.gamepad_enabled = false;
    safe.jobs.worker_count = std::clamp<std::size_t>(
        safe.jobs.worker_count, JobService::kMinWorkerCount, kSafeModeMaxWorkerCount);
    safe.frame.max_steps_per_frame =
        std::clamp<std::uint32_t>(safe.frame.max_steps_per_frame, 1U, kSafeModeMaxStepsPerFrame);
    return safe;
}
} // namespace omega::runtime
