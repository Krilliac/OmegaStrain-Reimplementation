#pragma once

#include "omega/runtime/front_end_presentation_gate.h"

#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace omega::runtime
{
inline constexpr std::size_t kMaxLaunchConfigOverrides = 256U;

struct LaunchConfigOverride
{
    std::string key;
    std::string value;
};

struct LaunchOptions
{
    int frame_limit = -1;
    int screenshot_frame = -1;
    std::optional<std::filesystem::path> data_root;
    std::optional<std::string> level_code;
    std::optional<std::filesystem::path> opening_movie_path;
    std::optional<std::string> opening_movie_member;
    std::optional<std::filesystem::path> cooked_package_path;
    std::optional<std::filesystem::path> config_path;
    std::vector<LaunchConfigOverride> config_overrides;
    bool capture_run = false;
    bool replay_capture = false;
    bool probe_only = false;
    bool start_diagnostic_play = false;
    bool canonical_level_view = false;
    bool sandbox_3d = false;
    FrontEndPresentationMode front_end_presentation_mode =
        FrontEndPresentationMode::RetailRequired;
    bool show_help = false;
};

// [any thread; reentrant] Parses arguments after argv[0]. No filesystem access occurs here.
// Failure diagnostics never contain positional or option values; an unknown diagnostic may
// retain only a bounded, syntactically validated long-option name.
[[nodiscard]] std::expected<LaunchOptions, std::string> ParseLaunchOptions(
    std::span<const std::string_view> arguments);

[[nodiscard]] std::string_view LaunchUsage() noexcept;
} // namespace omega::runtime
