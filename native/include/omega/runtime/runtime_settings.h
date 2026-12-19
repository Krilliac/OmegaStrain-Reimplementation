#pragma once

#include "omega/runtime/config_service.h"
#include "omega/runtime/frame_scheduler.h"
#include "omega/runtime/input_tracker.h"
#include "omega/runtime/job_service.h"
#include "omega/runtime/launch_options.h"
#include "omega/runtime/log_service.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace omega::runtime
{
// Synthetic-shell defaults. They are native runtime engineering choices, not measurements or
// claims about the retail engine's timing, queue depths, or worker topology.
inline constexpr std::size_t kDefaultLogRingCapacity = 256U;
inline constexpr std::size_t kDefaultMaxPendingJobs = 1024U;
inline constexpr std::chrono::nanoseconds kDefaultSimulationStep{16'666'667};
inline constexpr std::uint32_t kDefaultMaxStepsPerFrame = 8U;
inline constexpr std::chrono::nanoseconds kDefaultMaxFrameDelta{
    std::chrono::milliseconds{250}};
inline constexpr std::size_t kDefaultMaxInputEventsPerFrame = 1024U;
inline constexpr std::uint32_t kMinAccessibilityUiScalePercent = 100U;
inline constexpr std::uint32_t kMaxAccessibilityUiScalePercent = 200U;
inline constexpr std::uint32_t kDefaultAccessibilityUiScalePercent = 100U;
inline constexpr std::uint32_t kMinRenderScalePercent = 100U;
inline constexpr std::uint32_t kMaxRenderScalePercent = 200U;
inline constexpr std::uint32_t kDefaultRenderScalePercent = 100U;

enum class RenderingPreset : std::uint8_t
{
    RetailPs2 = 0U,
    EnhancedPc = 1U,
};

[[nodiscard]] constexpr std::string_view RenderingPresetName(
    const RenderingPreset preset) noexcept
{
    return preset == RenderingPreset::EnhancedPc ? "enhanced-pc" : "ps2-classic";
}

enum class UiThemeStyle : std::uint8_t
{
    CustomIpca = 0U,
    VanillaDisc = 1U,
};

[[nodiscard]] constexpr std::string_view UiThemeStyleName(
    const UiThemeStyle style) noexcept
{
    return style == UiThemeStyle::VanillaDisc ? "vanilla-disc" : "custom-ipca";
}

struct GraphicsSettings
{
    RenderingPreset preset = RenderingPreset::RetailPs2;
    std::uint32_t internal_scale_percent = kDefaultRenderScalePercent;
    bool enhanced_lighting = false;
    bool actor_contact_shadows = false;
    bool anisotropic_filtering = false;
    bool filmic_tonemap = false;
    bool pc_adapted_text = true;
    UiThemeStyle ui_style = UiThemeStyle::CustomIpca;

    [[nodiscard]] static constexpr GraphicsSettings MakeRetailPs2() noexcept
    {
        return GraphicsSettings{
            .preset = RenderingPreset::RetailPs2,
            .internal_scale_percent = 100U,
            .enhanced_lighting = false,
            .actor_contact_shadows = false,
            .anisotropic_filtering = false,
            .filmic_tonemap = false,
            .pc_adapted_text = true,
            .ui_style = UiThemeStyle::CustomIpca,
        };
    }

    [[nodiscard]] static constexpr GraphicsSettings MakeEnhancedPc() noexcept
    {
        return GraphicsSettings{
            .preset = RenderingPreset::EnhancedPc,
            .internal_scale_percent = 200U,
            .enhanced_lighting = true,
            .actor_contact_shadows = true,
            .anisotropic_filtering = true,
            .filmic_tonemap = true,
            .pc_adapted_text = true,
            .ui_style = UiThemeStyle::CustomIpca,
        };
    }

    [[nodiscard]] bool operator==(const GraphicsSettings&) const = default;
};

struct AccessibilitySettings
{
    std::uint32_t ui_scale_percent = kDefaultAccessibilityUiScalePercent;
    bool high_contrast_hud = false;
    bool toggle_aim = false;
    bool toggle_crouch = false;
    bool toggle_sprint = false;
    bool audio_cue_captions = false;

    [[nodiscard]] bool operator==(const AccessibilitySettings&) const = default;
};

struct RuntimeSettings
{
    LogSeverity minimum_log_severity = LogSeverity::Info;
    std::size_t log_ring_capacity = kDefaultLogRingCapacity;
    JobServiceConfig jobs{
        .worker_count = DefaultJobWorkerCount(),
        .max_pending_jobs = kDefaultMaxPendingJobs,
    };
    FrameSchedulerConfig frame{
        .simulation_step = kDefaultSimulationStep,
        .max_steps_per_frame = kDefaultMaxStepsPerFrame,
        .max_frame_delta = kDefaultMaxFrameDelta,
    };
    std::size_t max_input_events_per_frame = kDefaultMaxInputEventsPerFrame;
    // Controller discovery is opt-in. Keyboard and mouse remain the complete
    // default host path even when SDL gamepad support is unavailable.
    bool gamepad_enabled = false;
    // Project-owned M8 accessibility preferences. All defaults leave existing
    // HUD layout, palettes, and hold-style input behavior bit-exact.
    AccessibilitySettings accessibility{};
    // Project-owned rendering preset and visual enhancements. Defaults match
    // PS2 Classic presentation bit-for-bit.
    GraphicsSettings graphics{};
};

struct ContentLaunchProfile
{
    std::filesystem::path data_root;
    std::optional<std::string> level_code;
    // Exact owner-supplied member within the fixed opening-movie archive. The
    // runtime never discovers, guesses, or logs this value.
    std::optional<std::string> opening_movie_member;
};

enum class ContentLaunchProfileErrorCode : std::uint8_t
{
    MissingDataRoot = 0U,
    InvalidDataRoot,
    InvalidLevelCode,
    InvalidOpeningMovieMember,
    InvalidOptions,
};

[[nodiscard]] constexpr std::string_view ContentLaunchProfileErrorCodeName(
    const ContentLaunchProfileErrorCode code) noexcept
{
    switch (code)
    {
    case ContentLaunchProfileErrorCode::MissingDataRoot:
        return "missing-data-root";
    case ContentLaunchProfileErrorCode::InvalidDataRoot:
        return "invalid-data-root";
    case ContentLaunchProfileErrorCode::InvalidLevelCode:
        return "invalid-level-code";
    case ContentLaunchProfileErrorCode::InvalidOpeningMovieMember:
        return "invalid-opening-movie-member";
    case ContentLaunchProfileErrorCode::InvalidOptions:
        return "invalid-options";
    }
    return "unknown";
}

struct ContentLaunchProfileError
{
    ContentLaunchProfileErrorCode code = ContentLaunchProfileErrorCode::InvalidOptions;
    std::string message;
};

// [game thread, startup] Loads only an explicitly selected project-owned configuration file, or
// an empty store when no path was supplied, then applies validated --set overrides in source
// order. This overload is ambient-free and performs no default-profile discovery. Failure
// diagnostics use fixed source categories and never interpolate source paths, keys, or values.
[[nodiscard]] std::expected<ConfigStore, std::string> LoadRuntimeConfig(
    const LaunchOptions& options);

// [game thread, startup] Selects an explicit --config path ahead of the supplied default-profile
// candidate. A missing default is an empty store; a reported non-regular final entry is rejected
// without following it. The caller remains responsible for environment capture and lexical path
// discovery. Failure diagnostics never interpolate source paths, keys, or values.
[[nodiscard]] std::expected<ConfigStore, std::string> LoadRuntimeConfig(
    const LaunchOptions& options,
    const std::optional<std::filesystem::path>& default_profile_path);

// [any thread; reentrant] Resolves the strict store into validated service settings. Unknown keys
// and values outside the service-owned bounds are rejected rather than ignored or clamped.
// Diagnostics may name only compile-time-known public settings; raw keys and values are omitted.
[[nodiscard]] std::expected<RuntimeSettings, std::string> ResolveRuntimeSettings(
    const ConfigStore& config);

// [game thread, startup] Validates the effective configuration content tuple before considering
// direct launch options. A direct data-root/optional-level pair then wins atomically and never
// inherits a configured level. No filesystem access or ambient profile discovery occurs here.
[[nodiscard]] std::expected<std::optional<ContentLaunchProfile>, ContentLaunchProfileError>
ResolveContentLaunchProfile(const LaunchOptions& options, const ConfigStore& config);

// [any thread; externally serialized per path] Validates `settings`, preserves unrelated entries
// from an existing regular config file (<= 64 KiB), writes only non-default `accessibility.*`
// keys (stripping keys equal to defaults), and atomically replaces `config_path` via a sibling
// temporary file. Rejects empty paths, `..` traversal, and ancestor/leaf symlinks without echoing
// raw host paths in error diagnostics.
[[nodiscard]] std::expected<void, std::string> SaveRuntimeAccessibilitySettingsAtomically(
    const std::filesystem::path& config_path, const AccessibilitySettings& settings);

// [any thread; externally serialized per path] Validates `settings`, preserves unrelated entries
// from an existing regular config file (<= 64 KiB), writes only non-default `graphics.*` keys
// relative to the active preset (stripping keys equal to defaults), and atomically replaces
// `config_path` via a sibling temporary file. Rejects empty paths, `..` traversal, and
// ancestor/leaf symlinks without echoing raw host paths in error diagnostics.
[[nodiscard]] std::expected<void, std::string> SaveRuntimeGraphicsSettingsAtomically(
    const std::filesystem::path& config_path, const GraphicsSettings& settings);
} // namespace omega::runtime
