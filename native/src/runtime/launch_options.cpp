#include "omega/runtime/launch_options.h"

#include "omega/content/retail_level_table.h"
#include "omega/runtime/run_capture_session.h"

#include <algorithm>
#include <charconv>
#include <limits>
#include <string>
#include <system_error>
#include <utility>

namespace omega::runtime
{
namespace
{
constexpr std::string_view kFramesPrefix = "--frames=";
constexpr std::string_view kScreenshotFramePrefix = "--screenshot-frame=";
constexpr std::string_view kDataRootPrefix = "--data-root=";
constexpr std::string_view kLevelPrefix = "--level=";
constexpr std::string_view kOpeningMoviePrefix = "--opening-movie=";
constexpr std::string_view kOpeningMovieMemberPrefix = "--opening-movie-member=";
constexpr std::string_view kCookedPackagePrefix = "--cooked-package=";
constexpr std::string_view kConfigPrefix = "--config=";
constexpr std::string_view kInputProfilePrefix = "--input-profile=";
constexpr std::string_view kSetPrefix = "--set=";
constexpr std::string_view kMpHostPrefix = "--mp-host=";
constexpr std::string_view kMpJoinPrefix = "--mp-join=";
constexpr std::string_view kMpNamePrefix = "--mp-name=";
constexpr std::size_t kMaximumDiagnosticOptionNameBytes = 64U;
static_assert(kMaximumRunCaptureSessionFrames <=
              static_cast<std::size_t>(std::numeric_limits<int>::max()));

[[nodiscard]] std::string CaptureRunFrameRangeError()
{
    return "--capture-run requires --frames in the range 1.." +
           std::to_string(kMaximumRunCaptureSessionFrames);
}

[[nodiscard]] std::string_view TrimConfigBlanks(std::string_view value) noexcept
{
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
        value.remove_prefix(1U);
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t'))
        value.remove_suffix(1U);
    return value;
}

[[nodiscard]] bool IsSafeDiagnosticOptionName(
    const std::string_view value) noexcept
{
    if (value.size() < 3U || value.size() > kMaximumDiagnosticOptionNameBytes ||
        !value.starts_with("--"))
        return false;

    const auto is_ascii_alphanumeric = [](const unsigned char character) {
        const bool upper = character >= static_cast<unsigned char>('A') &&
                           character <= static_cast<unsigned char>('Z');
        const bool lower = character >= static_cast<unsigned char>('a') &&
                           character <= static_cast<unsigned char>('z');
        const bool digit = character >= static_cast<unsigned char>('0') &&
                           character <= static_cast<unsigned char>('9');
        return upper || lower || digit;
    };

    if (!is_ascii_alphanumeric(static_cast<unsigned char>(value[2U])))
        return false;
    for (const unsigned char character : value.substr(3U))
    {
        if (!is_ascii_alphanumeric(character) && character != '-')
            return false;
    }
    return is_ascii_alphanumeric(static_cast<unsigned char>(value.back()));
}

[[nodiscard]] std::string UnknownOptionError(const std::string_view argument)
{
    const std::size_t separator = argument.find('=');
    const std::string_view option_name = argument.substr(0U, separator);
    if (IsSafeDiagnosticOptionName(option_name))
        return "unknown option: " + std::string(option_name);
    return "unknown option";
}

[[nodiscard]] bool ParseStrictUnsignedInRange(const std::string_view text,
    const std::uint32_t min_value, const std::uint32_t max_value,
    std::uint32_t& out_value) noexcept
{
    if (text.empty())
        return false;
    if (text.size() > 1U && text[0U] == '0')
        return false;

    std::uint32_t value = 0U;
    for (const char ch : text)
    {
        if (ch < '0' || ch > '9')
            return false;
        const std::uint32_t digit = static_cast<std::uint32_t>(ch - '0');
        if (digit > max_value || value > (max_value - digit) / 10U)
            return false;
        value = value * 10U + digit;
    }
    if (value < min_value || value > max_value)
        return false;
    out_value = value;
    return true;
}

[[nodiscard]] std::optional<LaunchMpJoinTarget> ParseMpJoinTarget(
    const std::string_view value) noexcept
{
    const std::size_t colon = value.find(':');
    if (colon == std::string_view::npos ||
        value.find(':', colon + 1U) != std::string_view::npos)
    {
        return std::nullopt;
    }

    const std::string_view host_part = value.substr(0U, colon);
    const std::string_view port_part = value.substr(colon + 1U);
    if (host_part.empty() || host_part.size() > 15U || port_part.empty())
        return std::nullopt;

    std::uint32_t parsed_port = 0U;
    if (!ParseStrictUnsignedInRange(port_part, 1U, 65535U, parsed_port))
        return std::nullopt;

    LaunchMpJoinTarget target{};
    target.port = static_cast<std::uint16_t>(parsed_port);

    std::size_t cursor = 0U;
    for (std::size_t part = 0U; part < 4U; ++part)
    {
        std::size_t end = host_part.find('.', cursor);
        if (part < 3U)
        {
            if (end == std::string_view::npos)
                return std::nullopt;
        }
        else
        {
            if (end != std::string_view::npos)
                return std::nullopt;
            end = host_part.size();
        }

        std::uint32_t octet = 0U;
        if (!ParseStrictUnsignedInRange(
                host_part.substr(cursor, end - cursor), 0U, 255U, octet))
        {
            return std::nullopt;
        }
        target.ipv4_octets[part] = static_cast<std::uint8_t>(octet);
        cursor = end + 1U;
    }

    const bool is_unspecified = target.ipv4_octets[0U] == 0U &&
                                target.ipv4_octets[1U] == 0U &&
                                target.ipv4_octets[2U] == 0U &&
                                target.ipv4_octets[3U] == 0U;
    const bool is_broadcast = target.ipv4_octets[0U] == 255U &&
                              target.ipv4_octets[1U] == 255U &&
                              target.ipv4_octets[2U] == 255U &&
                              target.ipv4_octets[3U] == 255U;
    const bool is_multicast = (target.ipv4_octets[0U] & 0xF0U) == 0xE0U;
    if (is_unspecified || is_broadcast || is_multicast)
        return std::nullopt;

    return target;
}

[[nodiscard]] bool IsValidLaunchInputProfilePath(
    const std::string_view value) noexcept
{
    if (value.empty() || value.size() > kMaxLaunchInputProfilePathBytes)
        return false;
    for (const char ch : value)
    {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte < 0x20U || byte == 0x7FU)
            return false;
    }
    return true;
}

[[nodiscard]] bool IsValidLaunchMpPlayerName(
    const std::string_view value) noexcept
{
    if (value.empty() || value.size() > kMaxLaunchMpPlayerNameBytes)
        return false;
    for (const char ch : value)
    {
        const auto byte = static_cast<unsigned char>(ch);
        const bool upper = byte >= static_cast<unsigned char>('A') &&
                           byte <= static_cast<unsigned char>('Z');
        const bool lower = byte >= static_cast<unsigned char>('a') &&
                           byte <= static_cast<unsigned char>('z');
        const bool digit = byte >= static_cast<unsigned char>('0') &&
                           byte <= static_cast<unsigned char>('9');
        if (!upper && !lower && !digit && ch != '_' && ch != '-')
            return false;
    }
    return true;
}
} // namespace

std::string LaunchMpJoinTarget::CanonicalHost() const
{
    return std::to_string(ipv4_octets[0U]) + '.' +
           std::to_string(ipv4_octets[1U]) + '.' +
           std::to_string(ipv4_octets[2U]) + '.' +
           std::to_string(ipv4_octets[3U]);
}

std::expected<LaunchOptions, std::string> ParseLaunchOptions(
    const std::span<const std::string_view> arguments)
{
    LaunchOptions result;
    bool saw_frames = false;
    bool saw_screenshot_frame = false;
    bool saw_data_root = false;
    bool saw_level = false;
    bool saw_opening_movie = false;
    bool saw_opening_movie_member = false;
    bool saw_cooked_package = false;
    bool saw_config = false;
    bool saw_input_profile = false;
    bool saw_capture_run = false;
    bool saw_replay_capture = false;
    bool saw_probe_only = false;
    bool saw_headless = false;
    bool saw_diagnostic_summary = false;
    bool saw_start_diagnostic_play = false;
    bool saw_canonical_level_view = false;
    bool saw_sandbox_3d = false;
    bool saw_mp_host = false;
    bool saw_mp_join = false;
    bool saw_mp_name = false;
    bool saw_developer_diagnostics = false;
    bool saw_help = false;

    for (const std::string_view argument : arguments)
    {
        if (argument.starts_with(kFramesPrefix))
        {
            if (saw_frames)
                return std::unexpected("--frames may be specified only once");
            saw_frames = true;
            const std::string_view value = argument.substr(kFramesPrefix.size());
            int parsed = -1;
            const auto conversion = std::from_chars(
                value.data(), value.data() + value.size(), parsed);
            if (value.empty() || conversion.ec != std::errc{} ||
                conversion.ptr != value.data() + value.size() || parsed < 0)
                return std::unexpected("--frames requires a non-negative integer");
            result.frame_limit = parsed;
            continue;
        }
        if (argument.starts_with(kScreenshotFramePrefix))
        {
            if (saw_screenshot_frame)
                return std::unexpected(
                    "--screenshot-frame may be specified only once");
            saw_screenshot_frame = true;
            const std::string_view value =
                argument.substr(kScreenshotFramePrefix.size());
            int parsed = 0;
            const auto conversion = std::from_chars(
                value.data(), value.data() + value.size(), parsed);
            if (value.empty() || conversion.ec != std::errc{} ||
                conversion.ptr != value.data() + value.size() || parsed < 1)
                return std::unexpected(
                    "--screenshot-frame requires a positive integer");
            result.screenshot_frame = parsed;
            continue;
        }
        if (argument.starts_with(kDataRootPrefix))
        {
            if (saw_data_root)
                return std::unexpected("--data-root may be specified only once");
            saw_data_root = true;
            const std::string_view value = argument.substr(kDataRootPrefix.size());
            if (value.empty())
                return std::unexpected("--data-root requires a path");
            result.data_root = std::filesystem::path(value);
            continue;
        }
        if (argument.starts_with(kLevelPrefix))
        {
            if (saw_level)
                return std::unexpected("--level may be specified only once");
            saw_level = true;
            const std::string_view value = argument.substr(kLevelPrefix.size());
            // Reject an unknown level here, at the earliest boundary, rather
            // than letting a typo reach content I/O and fail late as a missing
            // directory. The diagnostic deliberately does not echo the input.
            const auto level_index = content::FindRetailLevelIndex(value);
            if (!level_index)
                return std::unexpected("--level requires a known level code");
            // The table entry is the canonical uppercase spelling, so matching
            // it is what normalizes the caller's case.
            result.level_code = std::string(content::RetailLevelCodeAt(*level_index));
            continue;
        }
        if (argument.starts_with(kOpeningMoviePrefix))
        {
            if (saw_opening_movie)
                return std::unexpected("--opening-movie may be specified only once");
            saw_opening_movie = true;
            const std::string_view value = argument.substr(kOpeningMoviePrefix.size());
            if (value.empty())
                return std::unexpected("--opening-movie requires a path");
            result.opening_movie_path = std::filesystem::path(value);
            continue;
        }
        if (argument.starts_with(kOpeningMovieMemberPrefix))
        {
            if (saw_opening_movie_member)
                return std::unexpected(
                    "--opening-movie-member may be specified only once");
            saw_opening_movie_member = true;
            const std::string_view value =
                argument.substr(kOpeningMovieMemberPrefix.size());
            if (value.empty())
                return std::unexpected("--opening-movie-member requires a name");
            result.opening_movie_member = std::string(value);
            continue;
        }
        if (argument.starts_with(kCookedPackagePrefix))
        {
            if (saw_cooked_package)
                return std::unexpected(
                    "--cooked-package may be specified only once");
            saw_cooked_package = true;
            const std::string_view value =
                argument.substr(kCookedPackagePrefix.size());
            if (value.empty())
                return std::unexpected("--cooked-package requires a path");
            result.cooked_package_path = std::filesystem::path(value);
            continue;
        }
        if (argument.starts_with(kConfigPrefix))
        {
            if (saw_config)
                return std::unexpected("--config may be specified only once");
            saw_config = true;
            const std::string_view value = argument.substr(kConfigPrefix.size());
            if (value.empty())
                return std::unexpected("--config requires a path");
            result.config_path = std::filesystem::path(value);
            continue;
        }
        if (argument.starts_with(kInputProfilePrefix))
        {
            if (saw_input_profile)
                return std::unexpected("--input-profile may be specified only once");
            saw_input_profile = true;
            const std::string_view value =
                argument.substr(kInputProfilePrefix.size());
            if (!IsValidLaunchInputProfilePath(value))
                return std::unexpected("--input-profile requires a valid path");
            result.input_profile_path = std::filesystem::path(value);
            continue;
        }
        if (argument.starts_with(kSetPrefix))
        {
            if (result.config_overrides.size() >= kMaxLaunchConfigOverrides)
                return std::unexpected("too many --set overrides");
            const std::string_view assignment = argument.substr(kSetPrefix.size());
            const std::size_t separator = assignment.find('=');
            if (separator == std::string_view::npos)
                return std::unexpected("--set requires KEY=VALUE");

            const std::string_view key = TrimConfigBlanks(assignment.substr(0U, separator));
            const std::string_view value = TrimConfigBlanks(assignment.substr(separator + 1U));
            if (key.empty())
                return std::unexpected("--set requires KEY=VALUE");

            LaunchConfigOverride override{
                .key = std::string(key),
                .value = std::string(value),
            };
            const auto duplicate = std::ranges::find(
                result.config_overrides, override.key, &LaunchConfigOverride::key);
            if (duplicate != result.config_overrides.end())
                return std::unexpected("--set key may be specified only once");
            result.config_overrides.push_back(std::move(override));
            continue;
        }
        if (argument == "--probe-only")
        {
            if (saw_probe_only)
                return std::unexpected("--probe-only may be specified only once");
            saw_probe_only = true;
            result.probe_only = true;
            continue;
        }
        if (argument == "--fixed-capture-step")
        {
            if (result.fixed_capture_step)
                return std::unexpected(
                    "--fixed-capture-step may be specified only once");
            result.fixed_capture_step = true;
            continue;
        }
        if (argument == "--headless")
        {
            if (saw_headless)
                return std::unexpected("--headless may be specified only once");
            saw_headless = true;
            result.headless = true;
            continue;
        }
        if (argument == "--diagnostic-summary")
        {
            if (saw_diagnostic_summary)
            {
                return std::unexpected(
                    "--diagnostic-summary may be specified only once");
            }
            saw_diagnostic_summary = true;
            result.diagnostic_summary = true;
            continue;
        }
        if (argument == "--developer-diagnostics")
        {
            if (saw_developer_diagnostics)
            {
                return std::unexpected(
                    "--developer-diagnostics may be specified only once");
            }
            saw_developer_diagnostics = true;
            result.front_end_presentation_mode =
                FrontEndPresentationMode::DeveloperDiagnostics;
            continue;
        }
        if (argument == "--start-diagnostic-play")
        {
            if (saw_start_diagnostic_play)
            {
                return std::unexpected(
                    "--start-diagnostic-play may be specified only once");
            }
            saw_start_diagnostic_play = true;
            result.start_diagnostic_play = true;
            continue;
        }
        if (argument == "--canonical-level-view")
        {
            if (saw_canonical_level_view)
            {
                return std::unexpected(
                    "--canonical-level-view may be specified only once");
            }
            saw_canonical_level_view = true;
            result.canonical_level_view = true;
            continue;
        }
        if (argument == "--3d-sandbox")
        {
            if (saw_sandbox_3d)
            {
                return std::unexpected(
                    "--3d-sandbox may be specified only once");
            }
            saw_sandbox_3d = true;
            result.sandbox_3d = true;
            continue;
        }
        if (argument == "--mp-host")
        {
            if (saw_mp_host)
                return std::unexpected("--mp-host may be specified only once");
            saw_mp_host = true;
            result.mp_host_port = kDefaultMpHostPort;
            continue;
        }
        if (argument.starts_with(kMpHostPrefix))
        {
            if (saw_mp_host)
                return std::unexpected("--mp-host may be specified only once");
            saw_mp_host = true;
            const std::string_view value = argument.substr(kMpHostPrefix.size());
            std::uint32_t parsed_port = 0U;
            if (!ParseStrictUnsignedInRange(value, 1U, 65535U, parsed_port))
            {
                return std::unexpected(
                    "--mp-host requires a port in the range 1..65535");
            }
            result.mp_host_port = static_cast<std::uint16_t>(parsed_port);
            continue;
        }
        if (argument.starts_with(kMpJoinPrefix))
        {
            if (saw_mp_join)
                return std::unexpected("--mp-join may be specified only once");
            saw_mp_join = true;
            const std::string_view value = argument.substr(kMpJoinPrefix.size());
            const auto parsed_target = ParseMpJoinTarget(value);
            if (!parsed_target)
            {
                return std::unexpected(
                    "--mp-join requires a valid IPv4 HOST:PORT with port in the range 1..65535");
            }
            result.mp_join_target = *parsed_target;
            continue;
        }
        if (argument.starts_with(kMpNamePrefix))
        {
            if (saw_mp_name)
                return std::unexpected("--mp-name may be specified only once");
            saw_mp_name = true;
            const std::string_view value = argument.substr(kMpNamePrefix.size());
            if (!IsValidLaunchMpPlayerName(value))
            {
                return std::unexpected(
                    "--mp-name requires 1..24 characters from [A-Za-z0-9_-]");
            }
            result.mp_player_name = std::string(value);
            continue;
        }
        if (argument == "--capture-run")
        {
            if (saw_capture_run)
                return std::unexpected("--capture-run may be specified only once");
            saw_capture_run = true;
            result.capture_run = true;
            continue;
        }
        if (argument == "--replay-capture")
        {
            if (saw_replay_capture)
                return std::unexpected("--replay-capture may be specified only once");
            saw_replay_capture = true;
            result.replay_capture = true;
            continue;
        }
        if (argument == "--help" || argument == "-h")
        {
            if (saw_help)
                return std::unexpected("help may be requested only once");
            saw_help = true;
            result.show_help = true;
            continue;
        }
        return std::unexpected(UnknownOptionError(argument));
    }

    if (result.level_code && !result.data_root)
        return std::unexpected("--level requires --data-root");
    if (result.probe_only && saw_frames)
        return std::unexpected("--probe-only cannot be combined with --frames");
    if (result.probe_only && saw_screenshot_frame)
        return std::unexpected(
            "--probe-only cannot be combined with --screenshot-frame");
    if (result.probe_only && result.opening_movie_path)
        return std::unexpected("--probe-only cannot be combined with --opening-movie");
    if (result.probe_only && result.opening_movie_member)
        return std::unexpected(
            "--probe-only cannot be combined with --opening-movie-member");
    if (result.probe_only && result.start_diagnostic_play)
        return std::unexpected(
            "--probe-only cannot be combined with --start-diagnostic-play");
    if (result.probe_only && result.canonical_level_view)
        return std::unexpected(
            "--probe-only cannot be combined with --canonical-level-view");
    if (result.probe_only && result.sandbox_3d)
        return std::unexpected(
            "--probe-only cannot be combined with --3d-sandbox");
    if (result.probe_only && result.cooked_package_path)
        return std::unexpected(
            "--probe-only cannot be combined with --cooked-package");
    if (result.probe_only && result.mp_host_port)
        return std::unexpected(
            "--probe-only cannot be combined with --mp-host");
    if (result.probe_only && result.mp_join_target)
        return std::unexpected(
            "--probe-only cannot be combined with --mp-join");
    if (result.probe_only && result.mp_player_name)
        return std::unexpected(
            "--probe-only cannot be combined with --mp-name");
    if (result.probe_only && result.input_profile_path)
        return std::unexpected(
            "--probe-only cannot be combined with --input-profile");
    if (result.probe_only && saw_developer_diagnostics)
        return std::unexpected(
            "--probe-only cannot be combined with --developer-diagnostics");
    if (result.probe_only && result.headless)
        return std::unexpected(
            "--probe-only cannot be combined with --headless");
    if (result.probe_only && result.diagnostic_summary)
        return std::unexpected(
            "--probe-only cannot be combined with --diagnostic-summary");
    if (result.show_help && arguments.size() != 1U)
        return std::unexpected("--help cannot be combined with other options");
    if (result.opening_movie_path && result.opening_movie_member)
        return std::unexpected(
            "--opening-movie and --opening-movie-member are mutually exclusive");
    if (result.start_diagnostic_play && result.opening_movie_path)
        return std::unexpected(
            "--start-diagnostic-play cannot be combined with --opening-movie");
    if (result.start_diagnostic_play && result.opening_movie_member)
        return std::unexpected(
            "--start-diagnostic-play cannot be combined with --opening-movie-member");
    if (result.opening_movie_path && result.capture_run)
        return std::unexpected("--opening-movie cannot be combined with --capture-run");
    if (result.opening_movie_member && result.capture_run)
        return std::unexpected(
            "--opening-movie-member cannot be combined with --capture-run");
    if (result.start_diagnostic_play && result.capture_run)
        return std::unexpected(
            "--start-diagnostic-play cannot be combined with --capture-run");
    if (result.diagnostic_summary && result.capture_run)
        return std::unexpected(
            "--diagnostic-summary cannot be combined with --capture-run");
    if (result.canonical_level_view && result.capture_run)
        return std::unexpected(
            "--canonical-level-view cannot be combined with --capture-run");
    if (result.sandbox_3d && result.capture_run)
        return std::unexpected(
            "--3d-sandbox cannot be combined with --capture-run");
    if (result.sandbox_3d && result.canonical_level_view)
        return std::unexpected(
            "--3d-sandbox cannot be combined with --canonical-level-view");
    if (result.cooked_package_path && result.capture_run)
        return std::unexpected(
            "--cooked-package cannot be combined with --capture-run");
    if (result.cooked_package_path && result.canonical_level_view)
        return std::unexpected(
            "--cooked-package cannot be combined with --canonical-level-view");
    if (result.mp_host_port && result.mp_join_target)
        return std::unexpected(
            "--mp-host and --mp-join are mutually exclusive");
    if (result.mp_host_port && result.capture_run)
        return std::unexpected(
            "--mp-host cannot be combined with --capture-run");
    if (result.mp_join_target && result.capture_run)
        return std::unexpected(
            "--mp-join cannot be combined with --capture-run");
    if (result.mp_player_name && result.capture_run)
        return std::unexpected(
            "--mp-name cannot be combined with --capture-run");
    if (result.mp_host_port && result.canonical_level_view)
        return std::unexpected(
            "--mp-host cannot be combined with --canonical-level-view");
    if (result.mp_join_target && result.canonical_level_view)
        return std::unexpected(
            "--mp-join cannot be combined with --canonical-level-view");
    if (result.mp_player_name && result.canonical_level_view)
        return std::unexpected(
            "--mp-name cannot be combined with --canonical-level-view");
    if (result.cooked_package_path && result.level_code)
        return std::unexpected(
            "--cooked-package cannot be combined with --level");
    if (result.cooked_package_path && result.data_root)
        return std::unexpected(
            "--cooked-package cannot be combined with --data-root");
    if (saw_screenshot_frame && result.capture_run)
        return std::unexpected(
            "--screenshot-frame cannot be combined with --capture-run");
    if (result.replay_capture && !result.capture_run)
        return std::unexpected("--replay-capture requires --capture-run");
    if (result.capture_run && !saw_frames)
        return std::unexpected("--capture-run requires --frames");
    if (result.capture_run &&
        (result.frame_limit == 0 ||
            static_cast<std::size_t>(result.frame_limit) >
                kMaximumRunCaptureSessionFrames))
        return std::unexpected(CaptureRunFrameRangeError());
    if (result.capture_run && !saw_developer_diagnostics)
        return std::unexpected(
            "--capture-run requires --developer-diagnostics");
    if (result.start_diagnostic_play && !saw_developer_diagnostics)
        return std::unexpected(
            "--start-diagnostic-play requires --developer-diagnostics");
    if (result.diagnostic_summary && !saw_developer_diagnostics)
        return std::unexpected(
            "--diagnostic-summary requires --developer-diagnostics");
    if (result.canonical_level_view && !saw_developer_diagnostics)
        return std::unexpected(
            "--canonical-level-view requires --developer-diagnostics");
    if (result.sandbox_3d && !saw_developer_diagnostics)
        return std::unexpected(
            "--3d-sandbox requires --developer-diagnostics");
    if (result.cooked_package_path && !saw_developer_diagnostics)
        return std::unexpected(
            "--cooked-package requires --developer-diagnostics");
    if (result.cooked_package_path && !result.sandbox_3d)
        return std::unexpected(
            "--cooked-package requires --3d-sandbox");
    if (result.mp_host_port && !saw_developer_diagnostics)
        return std::unexpected(
            "--mp-host requires --developer-diagnostics");
    if (result.mp_host_port && !result.sandbox_3d)
        return std::unexpected(
            "--mp-host requires --3d-sandbox");
    if (result.mp_join_target && !saw_developer_diagnostics)
        return std::unexpected(
            "--mp-join requires --developer-diagnostics");
    if (result.mp_join_target && !result.sandbox_3d)
        return std::unexpected(
            "--mp-join requires --3d-sandbox");
    if (result.mp_player_name && !result.mp_host_port && !result.mp_join_target)
        return std::unexpected(
            "--mp-name requires --mp-host or --mp-join");
    if (result.start_diagnostic_play && saw_frames && result.frame_limit == 0)
        return std::unexpected(
            "--start-diagnostic-play cannot be combined with --frames=0");
    if (result.fixed_capture_step)
    {
        if (result.probe_only)
            return std::unexpected("--fixed-capture-step cannot be combined with --probe-only");
        if (result.opening_movie_path || result.opening_movie_member)
            return std::unexpected("--fixed-capture-step cannot be combined with opening movies");
        if (result.capture_run || result.replay_capture)
            return std::unexpected(
                "--fixed-capture-step cannot be combined with capture or replay");
        if (result.mp_host_port || result.mp_join_target || result.mp_player_name)
            return std::unexpected("--fixed-capture-step requires offline play");
        if (!saw_developer_diagnostics)
            return std::unexpected("--fixed-capture-step requires --developer-diagnostics");
        if (!result.sandbox_3d)
            return std::unexpected("--fixed-capture-step requires --3d-sandbox");
        if (!result.start_diagnostic_play)
            return std::unexpected("--fixed-capture-step requires --start-diagnostic-play");
        if (!saw_frames)
            return std::unexpected("--fixed-capture-step requires --frames");
        if (!saw_screenshot_frame)
            return std::unexpected("--fixed-capture-step requires --screenshot-frame");
        if (result.screenshot_frame > result.frame_limit)
            return std::unexpected("--fixed-capture-step requires --screenshot-frame <= --frames");
    }
    return result;
}

std::string_view LaunchUsage() noexcept
{
    return "usage: openomega [-h|--help]\n"
           "       openomega [--config=PATH] [--input-profile=PATH] [--set=KEY=VALUE ...] "
           "[--frames=N [--capture-run [--replay-capture]]] "
           "[--screenshot-frame=N] [--fixed-capture-step] [--headless] "
           "[--data-root=PATH [--level=CODE]] [--probe-only] "
           "[--opening-movie=PATH | --opening-movie-member=NAME] "
           "[--developer-diagnostics [--start-diagnostic-play] [--diagnostic-summary] "
           "[--canonical-level-view | --3d-sandbox [--cooked-package=PATH] "
           "[--mp-host[=PORT] | --mp-join=HOST:PORT] [--mp-name=NAME]]]\n";
}
} // namespace omega::runtime
