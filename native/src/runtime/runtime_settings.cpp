#include "omega/runtime/runtime_settings.h"

#include "omega/content/retail_level_table.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>

namespace omega::runtime
{
namespace
{
constexpr std::array<std::string_view, 18> kKnownSettings{
    "log.minimum_severity",
    "log.ring_capacity",
    "jobs.worker_count",
    "jobs.max_pending_jobs",
    "frame.simulation_step_ns",
    "frame.max_steps_per_frame",
    "frame.max_delta_ns",
    "input.max_events_per_frame",
    "input.gamepad_enabled",
    "content.data_root",
    "content.level_code",
    "content.opening_movie_member",
    "accessibility.ui_scale_percent",
    "accessibility.high_contrast_hud",
    "accessibility.toggle_aim",
    "accessibility.toggle_crouch",
    "accessibility.toggle_sprint",
    "accessibility.audio_cue_captions",
};

constexpr std::string_view kContentDataRootKey = "content.data_root";
constexpr std::string_view kContentLevelCodeKey = "content.level_code";
constexpr std::string_view kContentOpeningMovieMemberKey =
    "content.opening_movie_member";
constexpr std::string_view kMissingDataRootMessage =
    "content.data_root is required when content.level_code is set";
constexpr std::string_view kInvalidDataRootMessage =
    "content.data_root must be a non-empty valid path";
constexpr std::string_view kInvalidLevelCodeMessage =
    "content.level_code must name one of the known level codes";
constexpr std::string_view kInvalidOpeningMovieMemberMessage =
    "content.opening_movie_member must be a non-empty bounded value";
constexpr std::string_view kInvalidOptionsMessage =
    "direct content launch options are inconsistent";
constexpr std::string_view kExplicitProfileErrorPrefix =
    "runtime configuration explicit profile: ";
constexpr std::string_view kDefaultProfileErrorPrefix =
    "runtime configuration default profile: ";
constexpr std::string_view kDefaultProfileResolutionError =
    "unable to resolve default config path";

[[nodiscard]] ContentLaunchProfileError MakeContentLaunchProfileError(
    const ContentLaunchProfileErrorCode code)
{
    std::string_view message;
    switch (code)
    {
    case ContentLaunchProfileErrorCode::MissingDataRoot:
        message = kMissingDataRootMessage;
        break;
    case ContentLaunchProfileErrorCode::InvalidDataRoot:
        message = kInvalidDataRootMessage;
        break;
    case ContentLaunchProfileErrorCode::InvalidLevelCode:
        message = kInvalidLevelCodeMessage;
        break;
    case ContentLaunchProfileErrorCode::InvalidOpeningMovieMember:
        message = kInvalidOpeningMovieMemberMessage;
        break;
    case ContentLaunchProfileErrorCode::InvalidOptions:
        message = kInvalidOptionsMessage;
        break;
    }
    return ContentLaunchProfileError{.code = code, .message = std::string(message)};
}

// A level code is accepted only when it names an entry of the decoded reference
// level table. This deliberately replaces the previous "any 1 to 32 ASCII
// alphanumeric bytes" rule, which accepted a typo and then used it verbatim as
// a directory name, so the failure surfaced late and unhelpfully inside I/O.
// The membership check is allocation-free and ASCII case-insensitive, so it is
// applied before normalization. There is no escape hatch for synthetic codes:
// a code this runtime rejects is not a code its tests should assert acceptance
// of, and an exemption would hole the fast-fail guarantee being added.
[[nodiscard]] bool IsValidContentLevelCode(const std::string_view value) noexcept
{
    return content::IsRetailLevelCode(value);
}

[[nodiscard]] std::string NormalizeContentLevelCode(const std::string_view value)
{
    std::string normalized;
    normalized.reserve(value.size());
    for (const unsigned char character : value)
    {
        const bool lower = character >= static_cast<unsigned char>('a') &&
                           character <= static_cast<unsigned char>('z');
        normalized.push_back(
            static_cast<char>(lower ? character - ('a' - 'A') : character));
    }
    return normalized;
}

[[nodiscard]] std::filesystem::path ContentPathFromUtf8(const std::string_view value)
{
#if defined(_WIN32)
    // Runtime configuration is a byte-oriented UTF-8 contract. Constructing a Windows path
    // directly from char bytes would instead use the active ANSI code page and make a path
    // selected by the native launcher fail as soon as it contains a non-ASCII character.
    std::u8string utf8(value.size(), u8'\0');
    std::transform(value.begin(), value.end(), utf8.begin(), [](const char byte)
    {
        return static_cast<char8_t>(static_cast<unsigned char>(byte));
    });
    return std::filesystem::path(utf8);
#else
    return std::filesystem::path(value);
#endif
}

[[nodiscard]] std::expected<std::optional<ContentLaunchProfile>, ContentLaunchProfileError>
ResolveConfiguredContentLaunchProfile(const ConfigStore& config)
{
    const auto configured_root = config.GetString(kContentDataRootKey);
    const auto configured_level = config.GetString(kContentLevelCodeKey);
    const auto configured_opening_movie_member =
        config.GetString(kContentOpeningMovieMemberKey);
    if (!configured_root && !configured_level && !configured_opening_movie_member)
        return std::optional<ContentLaunchProfile>{};
    if (!configured_root)
    {
        return std::unexpected(
            MakeContentLaunchProfileError(ContentLaunchProfileErrorCode::MissingDataRoot));
    }

    std::filesystem::path data_root;
    try
    {
        data_root = ContentPathFromUtf8(*configured_root);
    }
    catch (...)
    {
        return std::unexpected(
            MakeContentLaunchProfileError(ContentLaunchProfileErrorCode::InvalidDataRoot));
    }
    if (data_root.empty())
    {
        return std::unexpected(
            MakeContentLaunchProfileError(ContentLaunchProfileErrorCode::InvalidDataRoot));
    }

    std::optional<std::string> level_code;
    if (configured_level)
    {
        if (!IsValidContentLevelCode(*configured_level))
        {
            return std::unexpected(
                MakeContentLaunchProfileError(ContentLaunchProfileErrorCode::InvalidLevelCode));
        }
        level_code = NormalizeContentLevelCode(*configured_level);
    }
    std::optional<std::string> opening_movie_member;
    if (configured_opening_movie_member)
    {
        if (configured_opening_movie_member->empty() ||
            configured_opening_movie_member->size() > kMaxConfigValueBytes)
        {
            return std::unexpected(MakeContentLaunchProfileError(
                ContentLaunchProfileErrorCode::InvalidOpeningMovieMember));
        }
        opening_movie_member = std::string(*configured_opening_movie_member);
    }
    return std::optional<ContentLaunchProfile>{ContentLaunchProfile{
        .data_root = std::move(data_root),
        .level_code = std::move(level_code),
        .opening_movie_member = std::move(opening_movie_member),
    }};
}

[[nodiscard]] std::expected<std::int64_t, std::string> ReadBoundedInteger(
    const ConfigStore& config, const std::string_view key, const std::int64_t default_value,
    const std::int64_t minimum, const std::int64_t maximum)
{
    auto value = config.GetInt64(key);
    if (!value)
        return std::unexpected(std::string(key) + ": " + value.error());
    const std::int64_t resolved = value->value_or(default_value);
    if (resolved < minimum || resolved > maximum)
    {
        return std::unexpected(std::string(key) + " must be in [" +
                               std::to_string(minimum) + ", " + std::to_string(maximum) + "]");
    }
    return resolved;
}

[[nodiscard]] std::expected<LogSeverity, std::string> ReadMinimumSeverity(
    const ConfigStore& config)
{
    const auto value = config.GetString("log.minimum_severity");
    if (!value)
        return LogSeverity::Info;
    if (*value == "trace")
        return LogSeverity::Trace;
    if (*value == "debug")
        return LogSeverity::Debug;
    if (*value == "info")
        return LogSeverity::Info;
    if (*value == "warning")
        return LogSeverity::Warning;
    if (*value == "error")
        return LogSeverity::Error;
    return std::unexpected(
        "log.minimum_severity must be one of trace, debug, info, warning, or error");
}

[[nodiscard]] std::expected<ConfigStore, std::string> ApplyRuntimeConfigOverrides(
    ConfigStore config, const LaunchOptions& options)
{
    for (const LaunchConfigOverride& override : options.config_overrides)
    {
        auto applied = config.ApplyOverride(override.key, override.value);
        if (!applied)
            return std::unexpected("--set override: " + applied.error());
    }
    return config;
}
} // namespace

std::expected<ConfigStore, std::string> LoadRuntimeConfig(const LaunchOptions& options)
{
    auto loaded = options.config_path ? LoadConfigFile(*options.config_path) : ParseConfigText("");
    if (!loaded)
    {
        const std::string_view prefix =
            options.config_path ? kExplicitProfileErrorPrefix : kDefaultProfileErrorPrefix;
        return std::unexpected(std::string(prefix) + loaded.error());
    }

    return ApplyRuntimeConfigOverrides(std::move(*loaded), options);
}

std::expected<ConfigStore, std::string> LoadRuntimeConfig(
    const LaunchOptions& options,
    const std::optional<std::filesystem::path>& default_profile_path)
{
    // Explicit selection is both higher priority and a hard ambient-inspection bypass.
    if (options.config_path || !default_profile_path)
        return LoadRuntimeConfig(options);

    try
    {
        std::error_code inspection_error;
        const std::filesystem::file_status profile_status =
            std::filesystem::symlink_status(*default_profile_path, inspection_error);
        if (inspection_error)
        {
            if (inspection_error == std::errc::no_such_file_or_directory)
                return LoadRuntimeConfig(options);
            return std::unexpected(std::string(kDefaultProfileErrorPrefix) +
                                   "unable to inspect config file");
        }
        if (profile_status.type() == std::filesystem::file_type::not_found)
            return LoadRuntimeConfig(options);
        if (profile_status.type() != std::filesystem::file_type::regular)
        {
            return std::unexpected(std::string(kDefaultProfileErrorPrefix) +
                                   "config path is not a regular file");
        }

        auto loaded = LoadConfigFile(*default_profile_path);
        if (!loaded)
        {
            return std::unexpected(
                std::string(kDefaultProfileErrorPrefix) + loaded.error());
        }
        return ApplyRuntimeConfigOverrides(std::move(*loaded), options);
    }
    catch (...)
    {
        return std::unexpected(std::string(kDefaultProfileErrorPrefix) +
                               std::string(kDefaultProfileResolutionError));
    }
}

std::expected<RuntimeSettings, std::string> ResolveRuntimeSettings(const ConfigStore& config)
{
    for (const ConfigEntry& entry : config.entries())
    {
        if (std::ranges::find(kKnownSettings, entry.key) == kKnownSettings.end())
            return std::unexpected("unknown runtime setting");
    }

    RuntimeSettings settings;
    auto severity = ReadMinimumSeverity(config);
    if (!severity)
        return std::unexpected(severity.error());
    settings.minimum_log_severity = *severity;

    auto ring_capacity = ReadBoundedInteger(config, "log.ring_capacity",
        static_cast<std::int64_t>(kDefaultLogRingCapacity), RingLogSink::kMinCapacity,
        RingLogSink::kMaxCapacity);
    if (!ring_capacity)
        return std::unexpected(ring_capacity.error());
    settings.log_ring_capacity = static_cast<std::size_t>(*ring_capacity);

    auto worker_count = ReadBoundedInteger(config, "jobs.worker_count",
        static_cast<std::int64_t>(DefaultJobWorkerCount()), JobService::kMinWorkerCount,
        JobService::kMaxWorkerCount);
    if (!worker_count)
        return std::unexpected(worker_count.error());
    settings.jobs.worker_count = static_cast<std::size_t>(*worker_count);

    auto pending_jobs = ReadBoundedInteger(config, "jobs.max_pending_jobs",
        static_cast<std::int64_t>(kDefaultMaxPendingJobs), 1,
        JobService::kMaxPendingJobsLimit);
    if (!pending_jobs)
        return std::unexpected(pending_jobs.error());
    settings.jobs.max_pending_jobs = static_cast<std::size_t>(*pending_jobs);

    auto simulation_step = ReadBoundedInteger(config, "frame.simulation_step_ns",
        kDefaultSimulationStep.count(), kMinimumSimulationStep.count(),
        kMaximumSimulationStep.count());
    if (!simulation_step)
        return std::unexpected(simulation_step.error());
    settings.frame.simulation_step = std::chrono::nanoseconds{*simulation_step};

    auto max_steps = ReadBoundedInteger(config, "frame.max_steps_per_frame",
        kDefaultMaxStepsPerFrame, 1, kMaximumStepsPerFrame);
    if (!max_steps)
        return std::unexpected(max_steps.error());
    settings.frame.max_steps_per_frame = static_cast<std::uint32_t>(*max_steps);

    auto max_delta = ReadBoundedInteger(config, "frame.max_delta_ns",
        kDefaultMaxFrameDelta.count(), settings.frame.simulation_step.count(),
        kMaximumFrameDelta.count());
    if (!max_delta)
        return std::unexpected(max_delta.error());
    settings.frame.max_frame_delta = std::chrono::nanoseconds{*max_delta};

    auto input_events = ReadBoundedInteger(config, "input.max_events_per_frame",
        static_cast<std::int64_t>(kDefaultMaxInputEventsPerFrame), 1,
        static_cast<std::int64_t>(InputTracker::kMaxEventsPerFrameLimit));
    if (!input_events)
        return std::unexpected(input_events.error());
    settings.max_input_events_per_frame = static_cast<std::size_t>(*input_events);

    auto gamepad_enabled = config.GetBool("input.gamepad_enabled");
    if (!gamepad_enabled)
        return std::unexpected("input.gamepad_enabled: " + gamepad_enabled.error());
    settings.gamepad_enabled = gamepad_enabled->value_or(false);

    auto ui_scale = ReadBoundedInteger(config, "accessibility.ui_scale_percent",
        static_cast<std::int64_t>(kDefaultAccessibilityUiScalePercent),
        static_cast<std::int64_t>(kMinAccessibilityUiScalePercent),
        static_cast<std::int64_t>(kMaxAccessibilityUiScalePercent));
    if (!ui_scale)
        return std::unexpected(ui_scale.error());
    settings.accessibility.ui_scale_percent = static_cast<std::uint32_t>(*ui_scale);

    const auto read_bool = [&](const std::string_view key,
                               bool& target) -> std::expected<void, std::string> {
        auto parsed = config.GetBool(key);
        if (!parsed)
            return std::unexpected(std::string(key) + ": " + parsed.error());
        target = parsed->value_or(false);
        return {};
    };
    if (auto r = read_bool("accessibility.high_contrast_hud",
            settings.accessibility.high_contrast_hud);
        !r)
        return std::unexpected(r.error());
    if (auto r = read_bool("accessibility.toggle_aim", settings.accessibility.toggle_aim); !r)
        return std::unexpected(r.error());
    if (auto r = read_bool("accessibility.toggle_crouch", settings.accessibility.toggle_crouch); !r)
        return std::unexpected(r.error());
    if (auto r = read_bool("accessibility.toggle_sprint", settings.accessibility.toggle_sprint); !r)
        return std::unexpected(r.error());
    if (auto r = read_bool("accessibility.audio_cue_captions",
            settings.accessibility.audio_cue_captions);
        !r)
        return std::unexpected(r.error());
    return settings;
}

std::expected<std::optional<ContentLaunchProfile>, ContentLaunchProfileError>
ResolveContentLaunchProfile(const LaunchOptions& options, const ConfigStore& config)
{
    // Validate the effective file-plus-override tuple even when a direct CLI pair will win.
    auto configured = ResolveConfiguredContentLaunchProfile(config);
    if (!configured)
        return std::unexpected(std::move(configured).error());

    if (options.level_code && !options.data_root)
    {
        return std::unexpected(
            MakeContentLaunchProfileError(ContentLaunchProfileErrorCode::InvalidOptions));
    }
    if (!options.data_root)
    {
        if (configured->has_value())
        {
            if (options.opening_movie_path || options.opening_movie_member)
            {
                // Direct movie selectors are already validated by the launch
                // parser and atomically override the configured member.
                (*configured)->opening_movie_member.reset();
            }
            else if ((*configured)->opening_movie_member &&
                     (options.probe_only || options.capture_run ||
                         options.start_diagnostic_play))
            {
                return std::unexpected(MakeContentLaunchProfileError(
                    ContentLaunchProfileErrorCode::InvalidOptions));
            }
        }
        return configured;
    }
    if (options.data_root->empty() ||
        (options.level_code && !IsValidContentLevelCode(*options.level_code)))
    {
        return std::unexpected(
            MakeContentLaunchProfileError(ContentLaunchProfileErrorCode::InvalidOptions));
    }

    std::optional<std::string> level_code;
    if (options.level_code)
        level_code = NormalizeContentLevelCode(*options.level_code);
    return std::optional<ContentLaunchProfile>{ContentLaunchProfile{
        .data_root = *options.data_root,
        .level_code = std::move(level_code),
        .opening_movie_member = std::nullopt,
    }};
}
} // namespace omega::runtime
