#include "omega/runtime/runtime_settings.h"

#include "omega/content/retail_level_table.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace omega::runtime
{
namespace
{
constexpr std::array<std::string_view, 26> kKnownSettings{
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
    "graphics.preset",
    "graphics.internal_scale_percent",
    "graphics.enhanced_lighting",
    "graphics.actor_contact_shadows",
    "graphics.anisotropic_filtering",
    "graphics.filmic_tonemap",
    "graphics.pc_adapted_text",
    "graphics.ui_style",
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

    // Resolve graphics.preset first so selecting enhanced-pc sets the Enhanced PC
    // base bundle before any explicitly specified graphics.* sub-key overrides apply.
    settings.graphics = GraphicsSettings::MakeRetailPs2();
    if (const auto preset_value = config.GetString("graphics.preset"))
    {
        if (*preset_value == "ps2-classic")
        {
            settings.graphics = GraphicsSettings::MakeRetailPs2();
        }
        else if (*preset_value == "enhanced-pc")
        {
            settings.graphics = GraphicsSettings::MakeEnhancedPc();
        }
        else
        {
            return std::unexpected(
                "graphics.preset: must be ps2-classic or enhanced-pc");
        }
    }

    auto render_scale = ReadBoundedInteger(config, "graphics.internal_scale_percent",
        static_cast<std::int64_t>(settings.graphics.internal_scale_percent),
        static_cast<std::int64_t>(kMinRenderScalePercent),
        static_cast<std::int64_t>(kMaxRenderScalePercent));
    if (!render_scale)
        return std::unexpected(render_scale.error());
    settings.graphics.internal_scale_percent = static_cast<std::uint32_t>(*render_scale);

    const auto read_optional_bool = [&](const std::string_view key,
                                        bool& target) -> std::expected<void, std::string> {
        auto parsed = config.GetBool(key);
        if (!parsed)
            return std::unexpected(std::string(key) + ": " + parsed.error());
        if (parsed->has_value())
            target = **parsed;
        return {};
    };
    if (auto r = read_optional_bool("graphics.enhanced_lighting",
            settings.graphics.enhanced_lighting);
        !r)
        return std::unexpected(r.error());
    if (auto r = read_optional_bool("graphics.actor_contact_shadows",
            settings.graphics.actor_contact_shadows);
        !r)
        return std::unexpected(r.error());
    if (auto r = read_optional_bool("graphics.anisotropic_filtering",
            settings.graphics.anisotropic_filtering);
        !r)
        return std::unexpected(r.error());
    if (auto r = read_optional_bool("graphics.filmic_tonemap",
            settings.graphics.filmic_tonemap);
        !r)
        return std::unexpected(r.error());
    if (auto r = read_optional_bool("graphics.pc_adapted_text",
            settings.graphics.pc_adapted_text);
        !r)
        return std::unexpected(r.error());
    if (const auto ui_style_value = config.GetString("graphics.ui_style"))
    {
        if (*ui_style_value == "custom-ipca")
        {
            settings.graphics.ui_style = UiThemeStyle::CustomIpca;
        }
        else if (*ui_style_value == "vanilla-disc")
        {
            settings.graphics.ui_style = UiThemeStyle::VanillaDisc;
        }
        else
        {
            return std::unexpected(
                "graphics.ui_style: must be custom-ipca or vanilla-disc");
        }
    }
    return settings;
}

namespace
{
constexpr std::uint64_t kMaxSavedConfigBytes = 64ULL * 1024ULL;
constexpr std::string_view kAccessibilityUiScaleKey = "accessibility.ui_scale_percent";
constexpr std::string_view kAccessibilityHighContrastKey = "accessibility.high_contrast_hud";
constexpr std::string_view kAccessibilityToggleAimKey = "accessibility.toggle_aim";
constexpr std::string_view kAccessibilityToggleCrouchKey = "accessibility.toggle_crouch";
constexpr std::string_view kAccessibilityToggleSprintKey = "accessibility.toggle_sprint";
constexpr std::string_view kAccessibilityAudioCaptionsKey = "accessibility.audio_cue_captions";
constexpr std::string_view kGraphicsPresetKey = "graphics.preset";
constexpr std::string_view kGraphicsInternalScaleKey = "graphics.internal_scale_percent";
constexpr std::string_view kGraphicsEnhancedLightingKey = "graphics.enhanced_lighting";
constexpr std::string_view kGraphicsActorContactShadowsKey = "graphics.actor_contact_shadows";
constexpr std::string_view kGraphicsAnisotropicFilteringKey = "graphics.anisotropic_filtering";
constexpr std::string_view kGraphicsFilmicTonemapKey = "graphics.filmic_tonemap";
constexpr std::string_view kGraphicsPcAdaptedTextKey = "graphics.pc_adapted_text";
constexpr std::string_view kGraphicsUiStyleKey = "graphics.ui_style";

enum class ConfigPathCheck : std::uint8_t
{
    RegularFile = 0U,
    MissingLeaf,
    Unsafe,
};

[[nodiscard]] ConfigPathCheck InspectSafeConfigOutputPath(
    const std::filesystem::path& raw_path, const bool create_missing_parents) noexcept
{
    try
    {
        if (raw_path.empty())
            return ConfigPathCheck::Unsafe;
        const std::filesystem::path leaf = raw_path.filename();
        if (leaf.empty() || leaf == "." || leaf == "..")
            return ConfigPathCheck::Unsafe;
        for (const auto& part : raw_path)
        {
            if (part == "..")
                return ConfigPathCheck::Unsafe;
        }

        std::error_code ec;
        std::filesystem::path abs_path = raw_path;
        if (!abs_path.is_absolute())
        {
            const auto cwd = std::filesystem::current_path(ec);
            if (ec)
                return ConfigPathCheck::Unsafe;
            abs_path = cwd / abs_path;
        }

        std::vector<std::filesystem::path> components;
        for (const auto& part : abs_path.relative_path())
        {
            if (part == "..")
                return ConfigPathCheck::Unsafe;
            if (!part.empty() && part != ".")
                components.push_back(part);
        }
        if (components.empty())
            return ConfigPathCheck::Unsafe;

        std::filesystem::path current = abs_path.root_path();
        bool missing_ancestor = false;
        for (std::size_t i = 0U; i + 1U < components.size(); ++i)
        {
            current /= components[i];
            ec.clear();
            const auto st = std::filesystem::symlink_status(current, ec);
            if (ec)
            {
                if (ec == std::errc::no_such_file_or_directory)
                {
                    missing_ancestor = true;
                    break;
                }
                return ConfigPathCheck::Unsafe;
            }
            if (st.type() == std::filesystem::file_type::not_found)
            {
                missing_ancestor = true;
                break;
            }
            if (st.type() != std::filesystem::file_type::directory)
                return ConfigPathCheck::Unsafe;
        }

        if (missing_ancestor)
        {
            if (!create_missing_parents)
                return ConfigPathCheck::Unsafe;
            const std::filesystem::path parent = abs_path.parent_path();
            if (!parent.empty())
            {
                ec.clear();
                std::filesystem::create_directories(parent, ec);
                if (ec)
                    return ConfigPathCheck::Unsafe;
            }
            // Re-verify every ancestor directory after creation.
            current = abs_path.root_path();
            for (std::size_t i = 0U; i + 1U < components.size(); ++i)
            {
                current /= components[i];
                ec.clear();
                const auto st = std::filesystem::symlink_status(current, ec);
                if (ec || st.type() != std::filesystem::file_type::directory)
                    return ConfigPathCheck::Unsafe;
            }
        }

        current = abs_path;
        ec.clear();
        const auto leaf_st = std::filesystem::symlink_status(current, ec);
        if (ec)
        {
            if (ec == std::errc::no_such_file_or_directory)
                return ConfigPathCheck::MissingLeaf;
            return ConfigPathCheck::Unsafe;
        }
        if (leaf_st.type() == std::filesystem::file_type::not_found)
            return ConfigPathCheck::MissingLeaf;
        if (leaf_st.type() == std::filesystem::file_type::regular)
            return ConfigPathCheck::RegularFile;
        return ConfigPathCheck::Unsafe;
    }
    catch (...)
    {
        return ConfigPathCheck::Unsafe;
    }
}

void AppendConfigLine(
    std::string& out, const std::string_view key, const std::string_view value)
{
    out.append(key);
    out.append(" = ");
    out.append(value);
    out.push_back('\n');
}
} // namespace

std::expected<void, std::string> SaveRuntimeAccessibilitySettingsAtomically(
    const std::filesystem::path& config_path, const AccessibilitySettings& settings)
{
    if (settings.ui_scale_percent < kMinAccessibilityUiScalePercent ||
        settings.ui_scale_percent > kMaxAccessibilityUiScalePercent)
    {
        return std::unexpected(
            std::string("accessibility.ui_scale_percent must be in [100, 200]"));
    }

    const ConfigPathCheck initial_check =
        InspectSafeConfigOutputPath(config_path, /*create_missing_parents=*/true);
    if (initial_check == ConfigPathCheck::Unsafe)
    {
        return std::unexpected(
            std::string("runtime accessibility config path is unsafe or traverses a symlink"));
    }

    std::optional<ConfigStore> existing;
    if (initial_check == ConfigPathCheck::RegularFile)
    {
        std::error_code size_ec;
        const std::uintmax_t file_bytes = std::filesystem::file_size(config_path, size_ec);
        if (size_ec)
            return std::unexpected(std::string("unable to inspect runtime config file size"));
        if (file_bytes > kMaxSavedConfigBytes)
            return std::unexpected(std::string("runtime config file exceeds 64 KiB limit"));

        auto loaded = LoadConfigFile(config_path);
        if (!loaded)
            return std::unexpected("runtime config: " + loaded.error());
        existing = std::move(*loaded);
    }

    try
    {
        std::string candidate;
        bool wrote_ui_scale = false;
        bool wrote_high_contrast = false;
        bool wrote_toggle_aim = false;
        bool wrote_toggle_crouch = false;
        bool wrote_toggle_sprint = false;
        bool wrote_audio_captions = false;
        const bool non_default_ui_scale =
            settings.ui_scale_percent != kDefaultAccessibilityUiScalePercent;

        if (existing.has_value())
        {
            for (const ConfigEntry& entry : existing->entries())
            {
                if (entry.key == kAccessibilityUiScaleKey)
                {
                    if (non_default_ui_scale)
                    {
                        AppendConfigLine(candidate, kAccessibilityUiScaleKey,
                            std::to_string(settings.ui_scale_percent));
                        wrote_ui_scale = true;
                    }
                    continue;
                }
                if (entry.key == kAccessibilityHighContrastKey)
                {
                    if (settings.high_contrast_hud)
                    {
                        AppendConfigLine(candidate, kAccessibilityHighContrastKey, "true");
                        wrote_high_contrast = true;
                    }
                    continue;
                }
                if (entry.key == kAccessibilityToggleAimKey)
                {
                    if (settings.toggle_aim)
                    {
                        AppendConfigLine(candidate, kAccessibilityToggleAimKey, "true");
                        wrote_toggle_aim = true;
                    }
                    continue;
                }
                if (entry.key == kAccessibilityToggleCrouchKey)
                {
                    if (settings.toggle_crouch)
                    {
                        AppendConfigLine(candidate, kAccessibilityToggleCrouchKey, "true");
                        wrote_toggle_crouch = true;
                    }
                    continue;
                }
                if (entry.key == kAccessibilityToggleSprintKey)
                {
                    if (settings.toggle_sprint)
                    {
                        AppendConfigLine(candidate, kAccessibilityToggleSprintKey, "true");
                        wrote_toggle_sprint = true;
                    }
                    continue;
                }
                if (entry.key == kAccessibilityAudioCaptionsKey)
                {
                    if (settings.audio_cue_captions)
                    {
                        AppendConfigLine(candidate, kAccessibilityAudioCaptionsKey, "true");
                        wrote_audio_captions = true;
                    }
                    continue;
                }
                AppendConfigLine(candidate, entry.key, entry.value);
            }
        }

        if (non_default_ui_scale && !wrote_ui_scale)
        {
            AppendConfigLine(candidate, kAccessibilityUiScaleKey,
                std::to_string(settings.ui_scale_percent));
        }
        if (settings.high_contrast_hud && !wrote_high_contrast)
            AppendConfigLine(candidate, kAccessibilityHighContrastKey, "true");
        if (settings.toggle_aim && !wrote_toggle_aim)
            AppendConfigLine(candidate, kAccessibilityToggleAimKey, "true");
        if (settings.toggle_crouch && !wrote_toggle_crouch)
            AppendConfigLine(candidate, kAccessibilityToggleCrouchKey, "true");
        if (settings.toggle_sprint && !wrote_toggle_sprint)
            AppendConfigLine(candidate, kAccessibilityToggleSprintKey, "true");
        if (settings.audio_cue_captions && !wrote_audio_captions)
            AppendConfigLine(candidate, kAccessibilityAudioCaptionsKey, "true");

        if (candidate.size() > kMaxSavedConfigBytes)
            return std::unexpected(std::string("serialized runtime config exceeds 64 KiB limit"));

        auto validated = ParseConfigText(candidate);
        if (!validated)
            return std::unexpected("runtime config serialization: " + validated.error());

        std::string canonical;
        canonical.reserve(candidate.size());
        for (const ConfigEntry& entry : validated->entries())
            AppendConfigLine(canonical, entry.key, entry.value);

        static std::atomic<std::uint64_t> temp_counter{0U};
        const std::uint64_t stamp = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        const std::uint64_t seq = temp_counter.fetch_add(1U, std::memory_order_relaxed);
        std::filesystem::path temp_path = config_path;
        temp_path += ".a11y.tmp." + std::to_string(stamp) + "." + std::to_string(seq);

        std::error_code ec;
        const auto temp_st = std::filesystem::symlink_status(temp_path, ec);
        if (!ec && temp_st.type() != std::filesystem::file_type::not_found)
        {
            return std::unexpected(
                std::string("runtime accessibility temporary path already exists"));
        }

        {
            std::ofstream output(temp_path, std::ios::binary | std::ios::trunc);
            if (!output)
            {
                return std::unexpected(
                    std::string("unable to open temporary runtime accessibility config file"));
            }
            if (!canonical.empty())
            {
                output.write(
                    canonical.data(), static_cast<std::streamsize>(canonical.size()));
            }
            output.flush();
            if (!output.good())
            {
                output.close();
                std::error_code rm_ec;
                std::filesystem::remove(temp_path, rm_ec);
                return std::unexpected(
                    std::string("failed writing temporary runtime accessibility config file"));
            }
        }

        if (InspectSafeConfigOutputPath(config_path, /*create_missing_parents=*/false) ==
            ConfigPathCheck::Unsafe)
        {
            std::error_code rm_ec;
            std::filesystem::remove(temp_path, rm_ec);
            return std::unexpected(
                std::string("runtime accessibility config path changed before commit"));
        }

        ec.clear();
        std::filesystem::rename(temp_path, config_path, ec);
        if (ec)
        {
            std::error_code rm_ec;
            std::filesystem::remove(temp_path, rm_ec);
            return std::unexpected(
                std::string("failed committing runtime accessibility config file"));
        }
        return {};
    }
    catch (...)
    {
        return std::unexpected(
            std::string("unable to persist runtime accessibility configuration"));
    }
}

std::expected<void, std::string> SaveRuntimeGraphicsSettingsAtomically(
    const std::filesystem::path& config_path, const GraphicsSettings& settings)
{
    if (settings.preset != RenderingPreset::RetailPs2 &&
        settings.preset != RenderingPreset::EnhancedPc)
    {
        return std::unexpected(std::string("graphics.preset is invalid"));
    }
    if (settings.internal_scale_percent < kMinRenderScalePercent ||
        settings.internal_scale_percent > kMaxRenderScalePercent)
    {
        return std::unexpected(
            std::string("graphics.internal_scale_percent must be in [100, 200]"));
    }
    if (settings.ui_style != UiThemeStyle::CustomIpca &&
        settings.ui_style != UiThemeStyle::VanillaDisc)
    {
        return std::unexpected(std::string("graphics.ui_style is invalid"));
    }

    const ConfigPathCheck initial_check =
        InspectSafeConfigOutputPath(config_path, /*create_missing_parents=*/true);
    if (initial_check == ConfigPathCheck::Unsafe)
    {
        return std::unexpected(
            std::string("runtime graphics config path is unsafe or traverses a symlink"));
    }

    std::optional<ConfigStore> existing;
    if (initial_check == ConfigPathCheck::RegularFile)
    {
        std::error_code size_ec;
        const std::uintmax_t file_bytes = std::filesystem::file_size(config_path, size_ec);
        if (size_ec)
            return std::unexpected(std::string("unable to inspect runtime config file size"));
        if (file_bytes > kMaxSavedConfigBytes)
            return std::unexpected(std::string("runtime config file exceeds 64 KiB limit"));

        auto loaded = LoadConfigFile(config_path);
        if (!loaded)
            return std::unexpected("runtime config: " + loaded.error());
        existing = std::move(*loaded);
    }

    try
    {
        const GraphicsSettings base = settings.preset == RenderingPreset::EnhancedPc
                                          ? GraphicsSettings::MakeEnhancedPc()
                                          : GraphicsSettings::MakeRetailPs2();
        const bool write_preset = settings.preset != RenderingPreset::RetailPs2;
        const bool write_scale = settings.internal_scale_percent != base.internal_scale_percent;
        const bool write_lighting = settings.enhanced_lighting != base.enhanced_lighting;
        const bool write_shadows = settings.actor_contact_shadows != base.actor_contact_shadows;
        const bool write_aniso = settings.anisotropic_filtering != base.anisotropic_filtering;
        const bool write_filmic = settings.filmic_tonemap != base.filmic_tonemap;
        const bool write_pc_text = settings.pc_adapted_text != base.pc_adapted_text;
        const bool write_ui_style = settings.ui_style != base.ui_style;

        std::string candidate;
        bool wrote_preset = false;
        bool wrote_scale = false;
        bool wrote_lighting = false;
        bool wrote_shadows = false;
        bool wrote_aniso = false;
        bool wrote_filmic = false;
        bool wrote_pc_text = false;
        bool wrote_ui_style = false;

        if (existing.has_value())
        {
            for (const ConfigEntry& entry : existing->entries())
            {
                if (entry.key == kGraphicsPresetKey)
                {
                    if (write_preset)
                    {
                        AppendConfigLine(
                            candidate, kGraphicsPresetKey, RenderingPresetName(settings.preset));
                        wrote_preset = true;
                    }
                    continue;
                }
                if (entry.key == kGraphicsInternalScaleKey)
                {
                    if (write_scale)
                    {
                        AppendConfigLine(candidate, kGraphicsInternalScaleKey,
                            std::to_string(settings.internal_scale_percent));
                        wrote_scale = true;
                    }
                    continue;
                }
                if (entry.key == kGraphicsEnhancedLightingKey)
                {
                    if (write_lighting)
                    {
                        AppendConfigLine(candidate, kGraphicsEnhancedLightingKey,
                            settings.enhanced_lighting ? "true" : "false");
                        wrote_lighting = true;
                    }
                    continue;
                }
                if (entry.key == kGraphicsActorContactShadowsKey)
                {
                    if (write_shadows)
                    {
                        AppendConfigLine(candidate, kGraphicsActorContactShadowsKey,
                            settings.actor_contact_shadows ? "true" : "false");
                        wrote_shadows = true;
                    }
                    continue;
                }
                if (entry.key == kGraphicsAnisotropicFilteringKey)
                {
                    if (write_aniso)
                    {
                        AppendConfigLine(candidate, kGraphicsAnisotropicFilteringKey,
                            settings.anisotropic_filtering ? "true" : "false");
                        wrote_aniso = true;
                    }
                    continue;
                }
                if (entry.key == kGraphicsFilmicTonemapKey)
                {
                    if (write_filmic)
                    {
                        AppendConfigLine(candidate, kGraphicsFilmicTonemapKey,
                            settings.filmic_tonemap ? "true" : "false");
                        wrote_filmic = true;
                    }
                    continue;
                }
                if (entry.key == kGraphicsPcAdaptedTextKey)
                {
                    if (write_pc_text)
                    {
                        AppendConfigLine(candidate, kGraphicsPcAdaptedTextKey,
                            settings.pc_adapted_text ? "true" : "false");
                        wrote_pc_text = true;
                    }
                    continue;
                }
                if (entry.key == kGraphicsUiStyleKey)
                {
                    if (write_ui_style)
                    {
                        AppendConfigLine(
                            candidate, kGraphicsUiStyleKey, UiThemeStyleName(settings.ui_style));
                        wrote_ui_style = true;
                    }
                    continue;
                }
                AppendConfigLine(candidate, entry.key, entry.value);
            }
        }

        if (write_preset && !wrote_preset)
            AppendConfigLine(candidate, kGraphicsPresetKey, RenderingPresetName(settings.preset));
        if (write_scale && !wrote_scale)
        {
            AppendConfigLine(candidate, kGraphicsInternalScaleKey,
                std::to_string(settings.internal_scale_percent));
        }
        if (write_lighting && !wrote_lighting)
        {
            AppendConfigLine(candidate, kGraphicsEnhancedLightingKey,
                settings.enhanced_lighting ? "true" : "false");
        }
        if (write_shadows && !wrote_shadows)
        {
            AppendConfigLine(candidate, kGraphicsActorContactShadowsKey,
                settings.actor_contact_shadows ? "true" : "false");
        }
        if (write_aniso && !wrote_aniso)
        {
            AppendConfigLine(candidate, kGraphicsAnisotropicFilteringKey,
                settings.anisotropic_filtering ? "true" : "false");
        }
        if (write_filmic && !wrote_filmic)
        {
            AppendConfigLine(candidate, kGraphicsFilmicTonemapKey,
                settings.filmic_tonemap ? "true" : "false");
        }
        if (write_pc_text && !wrote_pc_text)
        {
            AppendConfigLine(candidate, kGraphicsPcAdaptedTextKey,
                settings.pc_adapted_text ? "true" : "false");
        }
        if (write_ui_style && !wrote_ui_style)
        {
            AppendConfigLine(candidate, kGraphicsUiStyleKey, UiThemeStyleName(settings.ui_style));
        }

        if (candidate.size() > kMaxSavedConfigBytes)
            return std::unexpected(std::string("serialized runtime config exceeds 64 KiB limit"));

        auto validated = ParseConfigText(candidate);
        if (!validated)
            return std::unexpected("runtime config serialization: " + validated.error());

        std::string canonical;
        canonical.reserve(candidate.size());
        for (const ConfigEntry& entry : validated->entries())
            AppendConfigLine(canonical, entry.key, entry.value);

        static std::atomic<std::uint64_t> temp_counter{0U};
        const std::uint64_t stamp = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        const std::uint64_t seq = temp_counter.fetch_add(1U, std::memory_order_relaxed);
        std::filesystem::path temp_path = config_path;
        temp_path += ".gfx.tmp." + std::to_string(stamp) + "." + std::to_string(seq);

        std::error_code ec;
        const auto temp_st = std::filesystem::symlink_status(temp_path, ec);
        if (!ec && temp_st.type() != std::filesystem::file_type::not_found)
        {
            return std::unexpected(
                std::string("runtime graphics temporary path already exists"));
        }

        {
            std::ofstream output(temp_path, std::ios::binary | std::ios::trunc);
            if (!output)
            {
                return std::unexpected(
                    std::string("unable to open temporary runtime graphics config file"));
            }
            if (!canonical.empty())
            {
                output.write(canonical.data(), static_cast<std::streamsize>(canonical.size()));
            }
            output.flush();
            if (!output.good())
            {
                output.close();
                std::error_code rm_ec;
                std::filesystem::remove(temp_path, rm_ec);
                return std::unexpected(
                    std::string("failed writing temporary runtime graphics config file"));
            }
        }

        if (InspectSafeConfigOutputPath(config_path, /*create_missing_parents=*/false) ==
            ConfigPathCheck::Unsafe)
        {
            std::error_code rm_ec;
            std::filesystem::remove(temp_path, rm_ec);
            return std::unexpected(
                std::string("runtime graphics config path changed before commit"));
        }

        ec.clear();
        std::filesystem::rename(temp_path, config_path, ec);
        if (ec)
        {
            std::error_code rm_ec;
            std::filesystem::remove(temp_path, rm_ec);
            return std::unexpected(
                std::string("failed committing runtime graphics config file"));
        }
        return {};
    }
    catch (...)
    {
        return std::unexpected(
            std::string("unable to persist runtime graphics configuration"));
    }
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
