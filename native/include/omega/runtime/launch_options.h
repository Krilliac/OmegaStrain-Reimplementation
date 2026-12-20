#pragma once

#include "omega/runtime/front_end_presentation_gate.h"

#include <array>
#include <cstdint>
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
inline constexpr std::size_t kMaxLaunchInputProfilePathBytes = 4096U;
inline constexpr std::size_t kMaxLaunchMpPlayerNameBytes = 24U;
inline constexpr std::uint16_t kDefaultMpHostPort = 27960U;

struct LaunchConfigOverride
{
    std::string key;
    std::string value;
};

struct LaunchMpJoinTarget
{
    std::array<std::uint8_t, 4U> ipv4_octets{0U, 0U, 0U, 0U};
    std::uint16_t port = 0U;

    [[nodiscard]] std::string CanonicalHost() const;

    bool operator==(const LaunchMpJoinTarget&) const noexcept = default;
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
    std::optional<std::filesystem::path> input_profile_path;
    std::vector<LaunchConfigOverride> config_overrides;
    bool capture_run = false;
    bool replay_capture = false;
    bool fixed_capture_step = false;
    bool headless = false;
    bool diagnostic_summary = false;
    bool probe_only = false;
    bool start_diagnostic_play = false;
    bool canonical_level_view = false;
    bool sandbox_3d = false;
    std::optional<std::uint16_t> mp_host_port;
    std::optional<LaunchMpJoinTarget> mp_join_target;
    std::optional<std::string> mp_player_name;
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
