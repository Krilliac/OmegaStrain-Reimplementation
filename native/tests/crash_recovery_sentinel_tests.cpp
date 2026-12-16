#include "omega/runtime/crash_recovery_sentinel.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

namespace
{
using omega::runtime::ApplySafeModeDefaults;
using omega::runtime::BeginCrashRecoverySession;
using omega::runtime::CrashRecoveryErrorCode;
using omega::runtime::CrashRecoveryErrorCodeName;
using omega::runtime::CrashRecoveryInspection;
using omega::runtime::InspectCrashRecoverySentinel;
using omega::runtime::kCrashSentinelMaxBytes;
using omega::runtime::LogSeverity;
using omega::runtime::MarkCleanShutdown;
using omega::runtime::RuntimeSettings;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] bool WriteBytes(const std::filesystem::path& path, const std::string_view bytes)
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output)
        return false;
    if (!bytes.empty())
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return output.good();
}

[[nodiscard]] std::optional<std::string> ReadBytes(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
        return std::nullopt;
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

[[nodiscard]] std::optional<std::size_t> CountDirectoryEntries(
    const std::filesystem::path& directory)
{
    std::error_code ec;
    std::filesystem::directory_iterator cursor(directory, ec);
    const std::filesystem::directory_iterator end;
    if (ec)
        return std::nullopt;
    std::size_t count = 0U;
    while (cursor != end)
    {
        ++count;
        cursor.increment(ec);
        if (ec)
            return std::nullopt;
    }
    return count;
}

void TestCleanLifecycleLeavesZeroResidualFiles(const std::filesystem::path& work_dir)
{
    static_assert(kCrashSentinelMaxBytes == 512U);
    static_assert(std::is_trivially_copyable_v<CrashRecoveryInspection>);
    static_assert(std::is_standard_layout_v<CrashRecoveryInspection>);
    static_assert(CrashRecoveryErrorCodeName(CrashRecoveryErrorCode::UnsafePath) == "unsafe-path");
    static_assert(CrashRecoveryErrorCodeName(CrashRecoveryErrorCode::MalformedSentinel) ==
                  "malformed-sentinel");
    static_assert(
        CrashRecoveryErrorCodeName(CrashRecoveryErrorCode::LimitExceeded) == "limit-exceeded");
    static_assert(CrashRecoveryErrorCodeName(CrashRecoveryErrorCode::IoError) == "io-error");

    const std::filesystem::path profile_dir = work_dir / "clean_profile";
    const std::filesystem::path sentinel_path = profile_dir / "openomega-session.sentinel";

    // Inspecting before the profile directory even exists resolves cleanly to absent.
    const auto missing = InspectCrashRecoverySentinel(sentinel_path);
    Check(missing.has_value() && !missing->sentinel_present && !missing->prior_unclean_exit &&
              missing->consecutive_unclean_starts == 0U && !missing->recommend_safe_mode,
        "missing sentinel in absent parent dir resolves cleanly as no prior crash");

    // Clean start creates sentinel on disk and reports no prior unclean exit.
    const auto started = BeginCrashRecoverySession(sentinel_path);
    Check(started.has_value() && started->sentinel_present && !started->prior_unclean_exit &&
              started->consecutive_unclean_starts == 1U && !started->recommend_safe_mode,
        "clean start writes active sentinel with count 1 and does not trigger safe mode");

    std::error_code ec;
    Check(std::filesystem::exists(sentinel_path, ec) && !ec,
        "active session sentinel exists on disk");
    Check(CountDirectoryEntries(profile_dir) == std::optional<std::size_t>{1U},
        "atomic sentinel write leaves zero sibling temporary files");
    const auto raw = ReadBytes(sentinel_path);
    Check(raw.has_value() &&
              *raw == "schema=OOCRASH1\nstate=active\nconsecutive_unclean=1\n",
        "written sentinel matches strict ASCII OOCRASH1 schema");

    // Inspecting while active observes the active sentinel.
    const auto active = InspectCrashRecoverySentinel(sentinel_path);
    Check(active.has_value() && active->sentinel_present && active->prior_unclean_exit &&
              active->consecutive_unclean_starts == 1U && active->recommend_safe_mode,
        "inspecting active sentinel reports prior unclean state");

    // Clean shutdown MUST remove the sentinel file completely (zero residual files).
    const auto shutdown = MarkCleanShutdown(sentinel_path);
    Check(shutdown.has_value(), "MarkCleanShutdown succeeds on active sentinel");
    Check(!std::filesystem::exists(sentinel_path, ec) && !ec,
        "MarkCleanShutdown deletes sentinel file from disk");
    Check(CountDirectoryEntries(profile_dir) == std::optional<std::size_t>{0U},
        "profile directory has zero residual files after clean shutdown");

    // Idempotent MarkCleanShutdown when already absent.
    Check(MarkCleanShutdown(sentinel_path).has_value(),
        "MarkCleanShutdown succeeds when sentinel is already absent");
    const auto after_clean = InspectCrashRecoverySentinel(sentinel_path);
    Check(after_clean.has_value() && !after_clean->sentinel_present &&
              !after_clean->prior_unclean_exit && after_clean->consecutive_unclean_starts == 0U &&
              !after_clean->recommend_safe_mode,
        "inspection after clean shutdown reports absent sentinel");
}

void TestSimulatedCrashEscalationAndSaturation(const std::filesystem::path& work_dir)
{
    const std::filesystem::path crash_dir = work_dir / "crash_profile";
    std::error_code ec;
    std::filesystem::create_directories(crash_dir, ec);
    Check(!ec, "created crash escalation test directory");
    const std::filesystem::path sentinel_path = crash_dir / "openomega-session.sentinel";

    // Start 1: clean start, then simulate crash by skipping MarkCleanShutdown.
    const auto run1 = BeginCrashRecoverySession(sentinel_path);
    Check(run1.has_value() && !run1->prior_unclean_exit && !run1->recommend_safe_mode &&
              run1->consecutive_unclean_starts == 1U,
        "first start reports clean prior state and count 1");

    // Start 2: detects prior crash, recommends safe mode, increments counter to 2.
    const auto run2 = BeginCrashRecoverySession(sentinel_path);
    Check(run2.has_value() && run2->sentinel_present && run2->prior_unclean_exit &&
              run2->recommend_safe_mode && run2->consecutive_unclean_starts == 2U,
        "second start after crash reports prior_unclean_exit, recommend_safe_mode, and count 2");
    const auto after_run2 = InspectCrashRecoverySentinel(sentinel_path);
    Check(after_run2.has_value() && after_run2->consecutive_unclean_starts == 2U,
        "on-disk sentinel counter updated to 2");

    // Start 3: increments to 3.
    const auto run3 = BeginCrashRecoverySession(sentinel_path);
    Check(run3.has_value() && run3->prior_unclean_exit && run3->recommend_safe_mode &&
              run3->consecutive_unclean_starts == 3U,
        "third consecutive unclean start reports count 3");

    // Saturation check at 255 (must not wrap around to 0).
    Check(WriteBytes(sentinel_path, "schema=OOCRASH1\nstate=active\nconsecutive_unclean=255\n"),
        "seeded sentinel at uint8 saturation boundary 255");
    const auto saturated = BeginCrashRecoverySession(sentinel_path);
    Check(saturated.has_value() && saturated->prior_unclean_exit &&
              saturated->recommend_safe_mode && saturated->consecutive_unclean_starts == 255U,
        "consecutive unclean counter clamps at 255 without overflow");

    // Clean shutdown resets the cycle completely.
    Check(MarkCleanShutdown(sentinel_path).has_value(),
        "MarkCleanShutdown clears saturated crash sentinel");
    Check(!std::filesystem::exists(sentinel_path, ec) && !ec,
        "sentinel removed after recovery clean shutdown");
    const auto recovered = BeginCrashRecoverySession(sentinel_path);
    Check(recovered.has_value() && !recovered->prior_unclean_exit &&
              !recovered->recommend_safe_mode && recovered->consecutive_unclean_starts == 1U,
        "session after clean shutdown starts fresh at count 1");
    Check(MarkCleanShutdown(sentinel_path).has_value(),
        "cleanup MarkCleanShutdown succeeds");
}

void TestCorruptAndOversizedSentinelsTriggerSafeMode(const std::filesystem::path& work_dir)
{
    const std::filesystem::path corrupt_dir = work_dir / "corrupt_profile";
    std::error_code ec;
    std::filesystem::create_directories(corrupt_dir, ec);
    Check(!ec, "created corrupt sentinel test directory");
    const std::filesystem::path sentinel_path =
        corrupt_dir / "canary_secret_session.sentinel";

    // Truncated half-written sentinel.
    Check(WriteBytes(sentinel_path, "schema=OOCRASH1\nstate=act"),
        "wrote truncated sentinel fixture");
    const auto truncated_inspect = InspectCrashRecoverySentinel(sentinel_path);
    Check(!truncated_inspect &&
              truncated_inspect.error().code == CrashRecoveryErrorCode::MalformedSentinel &&
              truncated_inspect.error().message.find("canary_") == std::string::npos,
        "InspectCrashRecoverySentinel rejects truncated sentinel without leaking path");

    // BeginCrashRecoverySession treats corrupt existing file as 1 prior unclean start.
    const auto recovered_from_truncated = BeginCrashRecoverySession(sentinel_path);
    Check(recovered_from_truncated.has_value() && recovered_from_truncated->prior_unclean_exit &&
              recovered_from_truncated->recommend_safe_mode &&
              recovered_from_truncated->consecutive_unclean_starts == 2U,
        "BeginCrashRecoverySession activates safe mode on truncated sentinel and repairs file");
    const auto repaired_inspect = InspectCrashRecoverySentinel(sentinel_path);
    Check(repaired_inspect.has_value() && repaired_inspect->consecutive_unclean_starts == 2U,
        "repaired sentinel parses cleanly after recovery");

    // Non-active state, zero counter, unknown key, and binary bytes are all rejected as malformed.
    Check(WriteBytes(sentinel_path, "schema=OOCRASH1\nstate=clean\nconsecutive_unclean=1\n"),
        "wrote non-active sentinel fixture");
    const auto non_active = InspectCrashRecoverySentinel(sentinel_path);
    Check(!non_active && non_active.error().code == CrashRecoveryErrorCode::MalformedSentinel,
        "non-active state is rejected as MalformedSentinel");

    Check(WriteBytes(sentinel_path, "schema=OOCRASH1\nstate=active\nconsecutive_unclean=0\n"),
        "wrote zero-count sentinel fixture");
    const auto zero_count = InspectCrashRecoverySentinel(sentinel_path);
    Check(!zero_count && zero_count.error().code == CrashRecoveryErrorCode::MalformedSentinel,
        "zero consecutive_unclean is rejected as MalformedSentinel");

    const std::string binary_garbage("canary_raw_secret\0\xff", 19U);
    Check(WriteBytes(sentinel_path, binary_garbage), "wrote binary garbage sentinel fixture");
    const auto binary_inspect = InspectCrashRecoverySentinel(sentinel_path);
    Check(!binary_inspect &&
              binary_inspect.error().code == CrashRecoveryErrorCode::MalformedSentinel &&
              binary_inspect.error().message.find("canary_") == std::string::npos,
        "binary sentinel fails with MalformedSentinel without leaking bytes");

    // Oversized sentinel (> 512 B) fails inspection with LimitExceeded and triggers safe mode on
    // next BeginCrashRecoverySession.
    const std::string oversized(kCrashSentinelMaxBytes + 1U, 'A');
    Check(WriteBytes(sentinel_path, oversized), "wrote oversized sentinel fixture");
    const auto oversized_inspect = InspectCrashRecoverySentinel(sentinel_path);
    Check(!oversized_inspect &&
              oversized_inspect.error().code == CrashRecoveryErrorCode::LimitExceeded &&
              oversized_inspect.error().message.find("canary_") == std::string::npos,
        "oversized sentinel fails with LimitExceeded without path leak");
    const auto recovered_from_oversized = BeginCrashRecoverySession(sentinel_path);
    Check(recovered_from_oversized.has_value() && recovered_from_oversized->prior_unclean_exit &&
              recovered_from_oversized->recommend_safe_mode &&
              recovered_from_oversized->consecutive_unclean_starts == 2U,
        "BeginCrashRecoverySession activates safe mode on oversized sentinel");
    Check(MarkCleanShutdown(sentinel_path).has_value(), "removed repaired sentinel cleanly");
}

void TestPathTraversalAndLinkSecurity(const std::filesystem::path& work_dir)
{
    std::error_code ec;
    const std::filesystem::path sub_dir = work_dir / "sec_sub";
    std::filesystem::create_directories(sub_dir, ec);
    Check(!ec, "created security test subdirectory");

    // Empty path rejected on all operations.
    {
        const auto inspect_empty = InspectCrashRecoverySentinel({});
        const auto begin_empty = BeginCrashRecoverySession({});
        const auto clean_empty = MarkCleanShutdown({});
        Check(!inspect_empty && inspect_empty.error().code == CrashRecoveryErrorCode::UnsafePath,
            "InspectCrashRecoverySentinel rejects empty path");
        Check(!begin_empty && begin_empty.error().code == CrashRecoveryErrorCode::UnsafePath,
            "BeginCrashRecoverySession rejects empty path");
        Check(!clean_empty && clean_empty.error().code == CrashRecoveryErrorCode::UnsafePath,
            "MarkCleanShutdown rejects empty path");
    }

    // `..` parent traversal rejected without leaking path or mutating disk.
    {
        const std::filesystem::path traversal =
            sub_dir / ".." / "canary_PrivateUser_traversal.sentinel";
        const auto inspect_res = InspectCrashRecoverySentinel(traversal);
        Check(!inspect_res && inspect_res.error().code == CrashRecoveryErrorCode::UnsafePath &&
                  inspect_res.error().message.find("canary_") == std::string::npos &&
                  inspect_res.error().message.find("PrivateUser") == std::string::npos,
            "InspectCrashRecoverySentinel rejects '..' traversal without path leak");

        const auto begin_res = BeginCrashRecoverySession(traversal);
        Check(!begin_res && begin_res.error().code == CrashRecoveryErrorCode::UnsafePath &&
                  begin_res.error().message.find("canary_") == std::string::npos,
            "BeginCrashRecoverySession rejects '..' traversal without path leak");
        Check(!std::filesystem::exists(work_dir / "canary_PrivateUser_traversal.sentinel", ec),
            "rejected '..' BeginCrashRecoverySession creates no file");

        const auto clean_res = MarkCleanShutdown(traversal);
        Check(!clean_res && clean_res.error().code == CrashRecoveryErrorCode::UnsafePath &&
                  clean_res.error().message.find("canary_") == std::string::npos,
            "MarkCleanShutdown rejects '..' traversal without path leak");
    }

    // Directory path rejected on all operations without removing directory.
    {
        const auto inspect_dir = InspectCrashRecoverySentinel(sub_dir);
        const auto begin_dir = BeginCrashRecoverySession(sub_dir);
        const auto clean_dir = MarkCleanShutdown(sub_dir);
        Check(!inspect_dir && inspect_dir.error().code == CrashRecoveryErrorCode::UnsafePath,
            "InspectCrashRecoverySentinel rejects directory path");
        Check(!begin_dir && begin_dir.error().code == CrashRecoveryErrorCode::UnsafePath,
            "BeginCrashRecoverySession rejects directory path");
        Check(!clean_dir && clean_dir.error().code == CrashRecoveryErrorCode::UnsafePath,
            "MarkCleanShutdown rejects directory path");
        Check(std::filesystem::is_directory(sub_dir, ec) && !ec,
            "rejected MarkCleanShutdown leaves directory intact");
    }

    // Ancestor directory junction / symlink rejected on all operations.
    {
        const std::filesystem::path real_target = work_dir / "real_link_target";
        const std::filesystem::path link_dir = work_dir / "link_ancestor";
        std::filesystem::create_directories(real_target, ec);
        const std::filesystem::path seeded_sentinel = real_target / "seeded.sentinel";
        Check(BeginCrashRecoverySession(seeded_sentinel).has_value(),
            "seeded sentinel inside real target directory");

        bool link_created = false;
#if defined(_WIN32)
        const std::string cmd = "cmd /c mklink /J \"" + link_dir.string() + "\" \"" +
                                real_target.string() + "\" >nul 2>&1";
        link_created = (std::system(cmd.c_str()) == 0);
#else
        std::filesystem::create_directory_symlink(real_target, link_dir, ec);
        link_created = !ec;
#endif
        Check(link_created, "created test directory junction/symlink");
        if (link_created)
        {
            const std::filesystem::path via_link = link_dir / "seeded.sentinel";
            const auto link_inspect = InspectCrashRecoverySentinel(via_link);
            Check(!link_inspect &&
                      link_inspect.error().code == CrashRecoveryErrorCode::UnsafePath,
                "InspectCrashRecoverySentinel rejects ancestor junction/symlink");

            const auto link_begin = BeginCrashRecoverySession(link_dir / "via_link_new.sentinel");
            Check(!link_begin && link_begin.error().code == CrashRecoveryErrorCode::UnsafePath,
                "BeginCrashRecoverySession rejects ancestor junction/symlink");
            Check(!std::filesystem::exists(real_target / "via_link_new.sentinel", ec),
                "BeginCrashRecoverySession does not write through junction/symlink");

            const auto link_clean = MarkCleanShutdown(via_link);
            Check(!link_clean && link_clean.error().code == CrashRecoveryErrorCode::UnsafePath,
                "MarkCleanShutdown rejects ancestor junction/symlink");
            Check(std::filesystem::exists(seeded_sentinel, ec) && !ec,
                "MarkCleanShutdown does not delete file through junction/symlink");

#if defined(_WIN32)
            const std::string rm_cmd = "cmd /c rmdir \"" + link_dir.string() + "\" >nul 2>&1";
            (void)std::system(rm_cmd.c_str());
#else
            std::filesystem::remove(link_dir, ec);
#endif
        }
    }
}

void TestApplySafeModeDefaults()
{
    RuntimeSettings aggressive{};
    aggressive.minimum_log_severity = LogSeverity::Debug;
    aggressive.log_ring_capacity = 512U;
    aggressive.jobs.worker_count = 12U;
    aggressive.jobs.max_pending_jobs = 2048U;
    aggressive.frame.simulation_step = std::chrono::milliseconds{8};
    aggressive.frame.max_steps_per_frame = 8U;
    aggressive.frame.max_frame_delta = std::chrono::milliseconds{100};
    aggressive.max_input_events_per_frame = 2048U;
    aggressive.gamepad_enabled = true;

    const RuntimeSettings safe = ApplySafeModeDefaults(aggressive);
    Check(!safe.gamepad_enabled, "ApplySafeModeDefaults disables gamepad_enabled");
    Check(safe.jobs.worker_count == 2U, "ApplySafeModeDefaults clamps worker_count to <= 2");
    Check(safe.frame.max_steps_per_frame == 2U,
        "ApplySafeModeDefaults clamps max_steps_per_frame to <= 2");
    Check(safe.minimum_log_severity == LogSeverity::Debug && safe.log_ring_capacity == 512U &&
              safe.jobs.max_pending_jobs == 2048U &&
              safe.frame.simulation_step == std::chrono::milliseconds{8} &&
              safe.frame.max_frame_delta == std::chrono::milliseconds{100} &&
              safe.max_input_events_per_frame == 2048U,
        "ApplySafeModeDefaults preserves unrelated user runtime settings");
    Check(aggressive.gamepad_enabled && aggressive.jobs.worker_count == 12U &&
              aggressive.frame.max_steps_per_frame == 8U,
        "ApplySafeModeDefaults does not mutate caller settings");

    RuntimeSettings already_conservative{};
    already_conservative.jobs.worker_count = 1U;
    already_conservative.frame.max_steps_per_frame = 1U;
    already_conservative.gamepad_enabled = false;
    const RuntimeSettings preserved = ApplySafeModeDefaults(already_conservative);
    Check(!preserved.gamepad_enabled && preserved.jobs.worker_count == 1U &&
              preserved.frame.max_steps_per_frame == 1U,
        "ApplySafeModeDefaults preserves worker_count=1 and max_steps_per_frame=1");

    RuntimeSettings zeroed{};
    zeroed.jobs.worker_count = 0U;
    zeroed.frame.max_steps_per_frame = 0U;
    const RuntimeSettings floored = ApplySafeModeDefaults(zeroed);
    Check(floored.jobs.worker_count == 1U && floored.frame.max_steps_per_frame == 1U,
        "ApplySafeModeDefaults floors zero values to valid minimum 1");
}
} // namespace

int main()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path work_dir =
        std::filesystem::temp_directory_path() /
        ("omega_crash_recovery_sentinel_test_" + std::to_string(stamp));
    std::error_code ec;
    std::filesystem::remove_all(work_dir, ec);
    std::filesystem::create_directories(work_dir, ec);
    Check(!ec, "created temporary crash recovery sentinel test directory");

    if (!ec)
    {
        TestCleanLifecycleLeavesZeroResidualFiles(work_dir);
        TestSimulatedCrashEscalationAndSaturation(work_dir);
        TestCorruptAndOversizedSentinelsTriggerSafeMode(work_dir);
        TestPathTraversalAndLinkSecurity(work_dir);
    }
    TestApplySafeModeDefaults();

    std::filesystem::remove_all(work_dir, ec);

    if (g_failures != 0)
    {
        std::cerr << g_failures << " crash recovery sentinel test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_crash_recovery_sentinel_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
