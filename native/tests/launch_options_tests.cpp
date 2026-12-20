#include "omega/runtime/launch_options.h"
#include "omega/runtime/run_capture_session.h"

#include <array>
#include <initializer_list>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace
{
int failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

std::expected<omega::runtime::LaunchOptions, std::string> Parse(
    const std::initializer_list<std::string_view> arguments)
{
    return omega::runtime::ParseLaunchOptions(
        std::vector<std::string_view>(arguments));
}

void CheckError(const std::expected<omega::runtime::LaunchOptions, std::string>& result,
    const std::string_view expected, const std::string_view message)
{
    Check(!result && result.error() == expected, message);
}

void CheckSanitizedError(
    const std::expected<omega::runtime::LaunchOptions, std::string>& result,
    const std::string_view expected,
    const std::initializer_list<std::string_view> forbidden_values,
    const std::string_view message)
{
    bool sanitized = !result && result.error() == expected;
    if (!result)
    {
        for (const std::string_view forbidden : forbidden_values)
            sanitized = sanitized && result.error().find(forbidden) == std::string::npos;
    }
    Check(sanitized, message);
}
} // namespace

int LaunchOptionsFailureCount()
{
    auto defaults = Parse({});
    Check(defaults && defaults->frame_limit == -1 &&
              defaults->screenshot_frame == -1 && !defaults->data_root &&
              !defaults->level_code && !defaults->opening_movie_path &&
              !defaults->opening_movie_member &&
              !defaults->cooked_package_path &&
              !defaults->config_path &&
              !defaults->input_profile_path &&
              defaults->config_overrides.empty() && !defaults->capture_run &&
              !defaults->replay_capture && !defaults->fixed_capture_step && !defaults->probe_only &&
              !defaults->start_diagnostic_play &&
              !defaults->canonical_level_view &&
              !defaults->sandbox_3d &&
              !defaults->mp_host_port &&
              !defaults->mp_join_target &&
              !defaults->mp_player_name &&
              defaults->front_end_presentation_mode ==
                  omega::runtime::FrontEndPresentationMode::RetailRequired &&
              !defaults->show_help,
        "empty launch arguments require a retail-derived post-launch presentation");

    auto developer = Parse({"--developer-diagnostics"});
    Check(developer && developer->front_end_presentation_mode ==
                           omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        "project-authored presentation requires the explicit developer-only route");
    CheckError(Parse({"--developer-diagnostics", "--developer-diagnostics"}),
        "--developer-diagnostics may be specified only once",
        "developer diagnostics are an exact once-only launch token");
    auto diagnostic_start =
        Parse({"--developer-diagnostics", "--start-diagnostic-play"});
    Check(diagnostic_start && diagnostic_start->start_diagnostic_play &&
              diagnostic_start->front_end_presentation_mode ==
                  omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        "the exact diagnostic-play token publishes one typed developer launch request");
    CheckError(Parse({"--start-diagnostic-play", "--developer-diagnostics",
                         "--start-diagnostic-play"}),
        "--start-diagnostic-play may be specified only once",
        "the diagnostic-play request is exact and once-only in either option order");
    CheckError(Parse({"--start-diagnostic-play"}),
        "--start-diagnostic-play requires --developer-diagnostics",
        "normal retail-required launch cannot activate the project diagnostic scene");
    constexpr std::string_view diagnostic_zero_frame_error =
        "--start-diagnostic-play cannot be combined with --frames=0";
    CheckError(Parse({"--developer-diagnostics", "--start-diagnostic-play",
                         "--frames=0"}),
        diagnostic_zero_frame_error,
        "a typed diagnostic start cannot be consumed by the zero-frame shortcut");
    CheckError(Parse({"--frames=0", "--start-diagnostic-play",
                         "--developer-diagnostics"}),
        diagnostic_zero_frame_error,
        "zero-frame diagnostic start remains rejected in reverse option order");
    auto diagnostic_screenshot = Parse({"--start-diagnostic-play",
        "--screenshot-frame=1", "--frames=1", "--developer-diagnostics"});
    Check(diagnostic_screenshot && diagnostic_screenshot->start_diagnostic_play &&
              diagnostic_screenshot->screenshot_frame == 1 &&
              diagnostic_screenshot->frame_limit == 1,
        "the typed diagnostic start composes with its intended headless screenshot route");

    const std::vector<std::string_view> fixed_arguments{
        "--developer-diagnostics", "--3d-sandbox", "--start-diagnostic-play",
        "--frames=3", "--screenshot-frame=2", "--fixed-capture-step"};
    const auto fixed = omega::runtime::ParseLaunchOptions(fixed_arguments);
    Check(fixed && fixed->fixed_capture_step && fixed->sandbox_3d &&
              fixed->start_diagnostic_play && fixed->frame_limit == 3 &&
              fixed->screenshot_frame == 2 && !fixed->data_root &&
              !fixed->capture_run && !fixed->replay_capture,
        "explicit offline synthetic sandbox capture accepts fixed stepping");
    const auto mounted_fixed = Parse({"--fixed-capture-step", "--data-root=OwnedData",
        "--level=minsk", "--screenshot-frame=1", "--frames=1",
        "--start-diagnostic-play", "--3d-sandbox", "--developer-diagnostics"});
    Check(mounted_fixed && mounted_fixed->fixed_capture_step &&
              mounted_fixed->data_root && mounted_fixed->level_code == "MINSK",
        "mounted fixed stepping accepts the first and final screenshot frame");
    constexpr std::array<std::string_view, 5U> missing_fixed_errors{
        "--start-diagnostic-play requires --developer-diagnostics",
        "--fixed-capture-step requires --3d-sandbox",
        "--fixed-capture-step requires --start-diagnostic-play",
        "--fixed-capture-step requires --frames",
        "--fixed-capture-step requires --screenshot-frame"};
    for (std::size_t index = 0U; index < missing_fixed_errors.size(); ++index)
    {
        auto missing_arguments = fixed_arguments;
        missing_arguments.erase(missing_arguments.begin() +
            static_cast<std::vector<std::string_view>::difference_type>(index));
        CheckError(omega::runtime::ParseLaunchOptions(missing_arguments),
            missing_fixed_errors[index],
            "fixed stepping requires every prerequisite explicitly without enabling it");
    }
    CheckError(Parse({"--fixed-capture-step"}),
        "--fixed-capture-step requires --developer-diagnostics",
        "fixed stepping alone does not enable developer diagnostics");
    auto ordinary_arguments = fixed_arguments;
    ordinary_arguments.pop_back();
    const auto ordinary = omega::runtime::ParseLaunchOptions(ordinary_arguments);
    Check(ordinary && !ordinary->fixed_capture_step,
        "existing finite sandbox screenshots retain ordinary stepping by default");
    constexpr std::array<std::string_view, 8U> fixed_conflicts{
        "--mp-host", "--mp-join=127.0.0.1:27960", "--capture-run",
        "--replay-capture", "--opening-movie=Owned.pss",
        "--opening-movie-member=Owned.pss", "--probe-only", "--canonical-level-view"};
    for (const std::string_view conflict : fixed_conflicts)
    {
        auto conflicting_arguments = fixed_arguments;
        conflicting_arguments.push_back(conflict);
        Check(!omega::runtime::ParseLaunchOptions(conflicting_arguments),
            "fixed stepping rejects multiplayer, capture, movies, probes and canonical views");
    }
    CheckError(Parse({"--fixed-capture-step", "--fixed-capture-step"}),
        "--fixed-capture-step may be specified only once",
        "fixed stepping is once-only before prerequisite validation");
    Check(!Parse({"--fixed-capture-step=true"}),
        "fixed stepping accepts only the exact boolean flag");
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox",
        "--start-diagnostic-play", "--frames=1", "--screenshot-frame=2",
        "--fixed-capture-step"}),
        "--fixed-capture-step requires --screenshot-frame <= --frames",
        "fixed stepping cannot request a screenshot beyond the final frame");
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox",
        "--start-diagnostic-play", "--frames=0", "--screenshot-frame=1",
        "--fixed-capture-step"}), diagnostic_zero_frame_error,
        "fixed stepping preserves the existing zero-frame diagnostic error");
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox",
        "--start-diagnostic-play", "--frames=1", "--screenshot-frame=0",
        "--fixed-capture-step"}), "--screenshot-frame requires a positive integer",
        "fixed stepping preserves the existing positive screenshot requirement");
    CheckError(Parse({"--help", "--fixed-capture-step"}),
        "--help cannot be combined with other options",
        "standalone help validation precedes fixed-step prerequisites");

    auto canonical_view =
        Parse({"--developer-diagnostics", "--canonical-level-view"});
    Check(canonical_view && canonical_view->canonical_level_view &&
              canonical_view->front_end_presentation_mode ==
                  omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        "canonical level view requires and composes with developer diagnostics");
    auto canonical_view_start = Parse({"--developer-diagnostics",
        "--start-diagnostic-play", "--canonical-level-view", "--frames=1"});
    Check(canonical_view_start && canonical_view_start->canonical_level_view &&
              canonical_view_start->start_diagnostic_play &&
              canonical_view_start->frame_limit == 1,
        "canonical level view composes with direct diagnostic play launch");
    CheckError(Parse({"--canonical-level-view", "--developer-diagnostics",
                         "--canonical-level-view"}),
        "--canonical-level-view may be specified only once",
        "canonical level view is an exact once-only launch token");
    CheckError(Parse({"--canonical-level-view"}),
        "--canonical-level-view requires --developer-diagnostics",
        "retail-required launch rejects canonical level view fail-closed");
    CheckError(Parse({"--canonical-level-view=true", "--developer-diagnostics"}),
        "unknown option: --canonical-level-view",
        "canonical level view is an exact boolean token without an attached value");
    CheckError(Parse({"--probe-only", "--canonical-level-view",
                         "--developer-diagnostics"}),
        "--probe-only cannot be combined with --canonical-level-view",
        "headless probing cannot enable canonical level view");
    CheckError(Parse({"--developer-diagnostics", "--canonical-level-view",
                         "--probe-only"}),
        "--probe-only cannot be combined with --canonical-level-view",
        "canonical level view and probe remain mutually exclusive in reverse order");
    CheckError(Parse({"--developer-diagnostics", "--canonical-level-view",
                         "--capture-run", "--frames=1"}),
        "--canonical-level-view cannot be combined with --capture-run",
        "deterministic capture rejects canonical level view");
    CheckError(Parse({"--replay-capture", "--frames=1", "--capture-run",
                         "--canonical-level-view", "--developer-diagnostics"}),
        "--canonical-level-view cannot be combined with --capture-run",
        "capture replay rejects canonical level view in reverse option order");
    CheckError(Parse({"--canonical-level-view", "--developer-diagnostics",
                         "--help"}),
        "--help cannot be combined with other options",
        "standalone help cannot mask canonical level view");

    auto sandbox_3d = Parse({"--developer-diagnostics", "--3d-sandbox"});
    Check(sandbox_3d && sandbox_3d->sandbox_3d &&
              !sandbox_3d->canonical_level_view &&
              sandbox_3d->front_end_presentation_mode ==
                  omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        "3D sandbox requires and composes with developer diagnostics");
    auto sandbox_3d_start = Parse({"--developer-diagnostics",
        "--start-diagnostic-play", "--3d-sandbox", "--frames=1"});
    Check(sandbox_3d_start && sandbox_3d_start->sandbox_3d &&
              sandbox_3d_start->start_diagnostic_play &&
              sandbox_3d_start->frame_limit == 1,
        "3D sandbox composes with direct diagnostic play launch");
    CheckError(Parse({"--3d-sandbox", "--developer-diagnostics",
                         "--3d-sandbox"}),
        "--3d-sandbox may be specified only once",
        "3D sandbox is an exact once-only launch token");
    CheckError(Parse({"--3d-sandbox"}),
        "--3d-sandbox requires --developer-diagnostics",
        "retail-required launch rejects 3D sandbox fail-closed");
    CheckError(Parse({"--3d-sandbox=true", "--developer-diagnostics"}),
        "unknown option: --3d-sandbox",
        "3D sandbox is an exact boolean token without an attached value");
    CheckError(Parse({"--probe-only", "--3d-sandbox",
                         "--developer-diagnostics"}),
        "--probe-only cannot be combined with --3d-sandbox",
        "headless probing cannot enable 3D sandbox");
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox",
                         "--probe-only"}),
        "--probe-only cannot be combined with --3d-sandbox",
        "3D sandbox and probe remain mutually exclusive in reverse order");
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox",
                         "--capture-run", "--frames=1"}),
        "--3d-sandbox cannot be combined with --capture-run",
        "deterministic capture rejects 3D sandbox");
    CheckError(Parse({"--replay-capture", "--frames=1", "--capture-run",
                         "--3d-sandbox", "--developer-diagnostics"}),
        "--3d-sandbox cannot be combined with --capture-run",
        "capture replay rejects 3D sandbox in reverse option order");
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox",
                         "--canonical-level-view"}),
        "--3d-sandbox cannot be combined with --canonical-level-view",
        "3D sandbox and canonical level view are mutually exclusive");
    CheckError(Parse({"--canonical-level-view", "--3d-sandbox",
                         "--developer-diagnostics"}),
        "--3d-sandbox cannot be combined with --canonical-level-view",
        "canonical level view and 3D sandbox remain mutually exclusive in reverse order");
    CheckError(Parse({"--3d-sandbox", "--developer-diagnostics", "--help"}),
        "--help cannot be combined with other options",
        "standalone help cannot mask 3D sandbox");

    auto cooked_sandbox = Parse({"--developer-diagnostics", "--3d-sandbox",
        "--cooked-package=D:/Synthetic/sandbox.oocook"});
    Check(cooked_sandbox && cooked_sandbox->sandbox_3d &&
              cooked_sandbox->cooked_package_path &&
              cooked_sandbox->cooked_package_path->generic_string() ==
                  "D:/Synthetic/sandbox.oocook",
        "cooked package composes with --developer-diagnostics --3d-sandbox");
    CheckError(Parse({"--cooked-package="}),
        "--cooked-package requires a path",
        "empty cooked package path is rejected");
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox",
                         "--cooked-package=a.oocook", "--cooked-package=b.oocook"}),
        "--cooked-package may be specified only once",
        "duplicate cooked package options are rejected");
    CheckSanitizedError(
        Parse({"--cooked-package=C:/Private/secret.oocook"}),
        "--cooked-package requires --developer-diagnostics",
        {"C:/Private/secret.oocook"},
        "retail-required launch rejects cooked package without echoing path");
    CheckSanitizedError(
        Parse({"--developer-diagnostics", "--cooked-package=C:/Private/secret.oocook"}),
        "--cooked-package requires --3d-sandbox",
        {"C:/Private/secret.oocook"},
        "cooked package requires --3d-sandbox without echoing path");
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox", "--probe-only",
                         "--cooked-package=a.oocook"}),
        "--probe-only cannot be combined with --3d-sandbox",
        "probe-only rejects 3D sandbox with cooked package");
    CheckError(Parse({"--probe-only", "--cooked-package=a.oocook"}),
        "--probe-only cannot be combined with --cooked-package",
        "probe-only rejects cooked package directly");
    CheckError(Parse({"--developer-diagnostics", "--capture-run", "--frames=1",
                         "--cooked-package=a.oocook"}),
        "--cooked-package cannot be combined with --capture-run",
        "capture-run rejects cooked package");
    CheckError(Parse({"--developer-diagnostics", "--canonical-level-view",
                         "--cooked-package=a.oocook"}),
        "--cooked-package cannot be combined with --canonical-level-view",
        "canonical-level-view rejects cooked package");
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox",
                         "--data-root=A", "--cooked-package=a.oocook"}),
        "--cooked-package cannot be combined with --data-root",
        "cooked package is mutually exclusive with --data-root");
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox",
                         "--data-root=A", "--level=minsk", "--cooked-package=a.oocook"}),
        "--cooked-package cannot be combined with --level",
        "cooked package is mutually exclusive with --level");

    auto mp_host_default =
        Parse({"--developer-diagnostics", "--3d-sandbox", "--mp-host"});
    Check(mp_host_default && mp_host_default->sandbox_3d &&
              mp_host_default->mp_host_port ==
                  omega::runtime::kDefaultMpHostPort &&
              !mp_host_default->mp_join_target,
        "--mp-host defaults to UDP port 27960 inside --developer-diagnostics --3d-sandbox");
    auto mp_host_custom = Parse({"--developer-diagnostics", "--3d-sandbox",
        "--mp-host=28123", "--cooked-package=D:/Synthetic/sandbox.oocook"});
    Check(mp_host_custom && mp_host_custom->mp_host_port == 28123U &&
              mp_host_custom->cooked_package_path.has_value(),
        "--mp-host=PORT composes with --3d-sandbox and --cooked-package");
    auto mp_host_min =
        Parse({"--developer-diagnostics", "--3d-sandbox", "--mp-host=1"});
    Check(mp_host_min && mp_host_min->mp_host_port == 1U,
        "--mp-host accepts minimum port 1");
    auto mp_host_max =
        Parse({"--developer-diagnostics", "--3d-sandbox", "--mp-host=65535"});
    Check(mp_host_max && mp_host_max->mp_host_port == 65535U,
        "--mp-host accepts maximum port 65535");

    auto mp_join_loopback = Parse({"--developer-diagnostics", "--3d-sandbox",
        "--mp-join=127.0.0.1:27960"});
    Check(mp_join_loopback && !mp_join_loopback->mp_host_port &&
              mp_join_loopback->mp_join_target &&
              mp_join_loopback->mp_join_target->ipv4_octets ==
                  std::array<std::uint8_t, 4U>{127U, 0U, 0U, 1U} &&
              mp_join_loopback->mp_join_target->port == 27960U &&
              mp_join_loopback->mp_join_target->CanonicalHost() == "127.0.0.1",
        "--mp-join parses canonical loopback IPv4 and port");
    auto mp_join_lan = Parse({"--developer-diagnostics", "--3d-sandbox",
        "--mp-join=192.168.10.42:65535"});
    Check(mp_join_lan && mp_join_lan->mp_join_target &&
              mp_join_lan->mp_join_target->ipv4_octets ==
                  std::array<std::uint8_t, 4U>{192U, 168U, 10U, 42U} &&
              mp_join_lan->mp_join_target->port == 65535U &&
              mp_join_lan->mp_join_target->CanonicalHost() == "192.168.10.42",
        "--mp-join parses canonical LAN IPv4 and port 65535");

    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox", "--mp-host",
                         "--mp-host"}),
        "--mp-host may be specified only once",
        "duplicate bare --mp-host is rejected");
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox", "--mp-host",
                         "--mp-host=28000"}),
        "--mp-host may be specified only once",
        "bare --mp-host followed by --mp-host=PORT is rejected");
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox",
                         "--mp-host=28000", "--mp-host"}),
        "--mp-host may be specified only once",
        "--mp-host=PORT followed by bare --mp-host is rejected");
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox",
                         "--mp-join=127.0.0.1:27960",
                         "--mp-join=127.0.0.1:27961"}),
        "--mp-join may be specified only once",
        "duplicate --mp-join is rejected");
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox", "--mp-join"}),
        "unknown option: --mp-join",
        "bare --mp-join without value is rejected");

    constexpr std::string_view mp_host_port_error =
        "--mp-host requires a port in the range 1..65535";
    const std::array<std::string_view, 14U> invalid_mp_host_args = {
        "--mp-host=",
        "--mp-host=0",
        "--mp-host=00",
        "--mp-host=01",
        "--mp-host=027960",
        "--mp-host=65536",
        "--mp-host=4294967297",
        "--mp-host=99999999999999999999",
        "--mp-host=-1",
        "--mp-host=+27960",
        "--mp-host= 27960",
        "--mp-host=27960 ",
        "--mp-host=27960\x7f",
        "--mp-host=PrivateSecretPort",
    };
    for (const std::string_view bad_arg : invalid_mp_host_args)
    {
        CheckSanitizedError(
            Parse({"--developer-diagnostics", "--3d-sandbox", bad_arg}),
            mp_host_port_error, {"PrivateSecretPort", "4294967297"},
            "invalid --mp-host port is rejected without echoing value");
    }

    constexpr std::string_view mp_join_error =
        "--mp-join requires a valid IPv4 HOST:PORT with port in the range 1..65535";
    const std::array<std::string_view, 22U> invalid_mp_join_args = {
        "--mp-join=",
        "--mp-join=:27960",
        "--mp-join=127.0.0.1",
        "--mp-join=127.0.0.1:",
        "--mp-join=127.0.0.1:0",
        "--mp-join=127.0.0.1:01",
        "--mp-join=127.0.0.1:65536",
        "--mp-join=127.0.0.1:4294967297",
        "--mp-join=127.00.0.1:27960",
        "--mp-join=01.0.0.1:27960",
        "--mp-join=256.0.0.1:27960",
        "--mp-join=127.0.1:27960",
        "--mp-join=127.0.0.1.2:27960",
        "--mp-join=127.0.0.1:27960:1",
        "--mp-join= 127.0.0.1:27960",
        "--mp-join=127.0.0.1:27960 ",
        "--mp-join=127.0.0.1:27960\n",
        "--mp-join=127.0.0.1:27960\x7f",
        "--mp-join=PrivateHost.internal:27960",
        "--mp-join=0.0.0.0:27960",
        "--mp-join=255.255.255.255:27960",
        "--mp-join=224.0.0.1:27960",
    };
    for (const std::string_view bad_arg : invalid_mp_join_args)
    {
        CheckSanitizedError(
            Parse({"--developer-diagnostics", "--3d-sandbox", bad_arg}),
            mp_join_error, {"PrivateHost.internal", "4294967297"},
            "invalid --mp-join endpoint is rejected without echoing value");
    }

    CheckError(Parse({"--mp-host"}),
        "--mp-host requires --developer-diagnostics",
        "--mp-host requires --developer-diagnostics");
    CheckError(Parse({"--developer-diagnostics", "--mp-host"}),
        "--mp-host requires --3d-sandbox",
        "--mp-host requires --3d-sandbox");
    CheckError(Parse({"--mp-join=127.0.0.1:27960"}),
        "--mp-join requires --developer-diagnostics",
        "--mp-join requires --developer-diagnostics");
    CheckError(
        Parse({"--developer-diagnostics", "--mp-join=127.0.0.1:27960"}),
        "--mp-join requires --3d-sandbox",
        "--mp-join requires --3d-sandbox");
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox", "--mp-host",
                         "--mp-join=127.0.0.1:27960"}),
        "--mp-host and --mp-join are mutually exclusive",
        "--mp-host and --mp-join are mutually exclusive");
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox",
                         "--mp-join=127.0.0.1:27960", "--mp-host=28000"}),
        "--mp-host and --mp-join are mutually exclusive",
        "--mp-join and --mp-host remain mutually exclusive in reverse order");
    CheckError(Parse({"--probe-only", "--mp-host"}),
        "--probe-only cannot be combined with --mp-host",
        "--probe-only rejects --mp-host");
    CheckError(Parse({"--probe-only", "--mp-join=127.0.0.1:27960"}),
        "--probe-only cannot be combined with --mp-join",
        "--probe-only rejects --mp-join");
    CheckError(Parse({"--developer-diagnostics", "--capture-run", "--frames=1",
                         "--mp-host"}),
        "--mp-host cannot be combined with --capture-run",
        "--capture-run rejects --mp-host");
    CheckError(Parse({"--developer-diagnostics", "--capture-run", "--frames=1",
                         "--mp-join=127.0.0.1:27960"}),
        "--mp-join cannot be combined with --capture-run",
        "--capture-run rejects --mp-join");
    CheckError(Parse({"--developer-diagnostics", "--canonical-level-view",
                         "--mp-host"}),
        "--mp-host cannot be combined with --canonical-level-view",
        "--canonical-level-view rejects --mp-host");
    CheckError(Parse({"--developer-diagnostics", "--canonical-level-view",
                         "--mp-join=127.0.0.1:27960"}),
        "--mp-join cannot be combined with --canonical-level-view",
        "--canonical-level-view rejects --mp-join");
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox", "--mp-host",
                         "--help"}),
        "--help cannot be combined with other options",
        "standalone help cannot mask --mp-host");

    // --input-profile=PATH tests
    auto with_input_profile =
        Parse({"--input-profile=D:/Synthetic/input_bindings.cfg"});
    Check(with_input_profile && with_input_profile->input_profile_path &&
              with_input_profile->input_profile_path->generic_string() ==
                  "D:/Synthetic/input_bindings.cfg",
        "--input-profile preserves valid path without filesystem access");
    auto sandbox_with_input_profile = Parse({"--developer-diagnostics",
        "--3d-sandbox", "--input-profile=D:/Synthetic/custom.cfg",
        "--mp-host=28123", "--mp-name=Agent_01-X"});
    Check(sandbox_with_input_profile &&
              sandbox_with_input_profile->input_profile_path &&
              sandbox_with_input_profile->mp_host_port == 28123U &&
              sandbox_with_input_profile->mp_player_name == "Agent_01-X",
        "--input-profile and --mp-name compose with --mp-host");
    auto join_with_mp_name = Parse({"--developer-diagnostics", "--3d-sandbox",
        "--mp-join=127.0.0.1:27960", "--mp-name=Bravo24CharsMaxName_1234"});
    Check(join_with_mp_name && join_with_mp_name->mp_join_target &&
              join_with_mp_name->mp_player_name == "Bravo24CharsMaxName_1234",
        "--mp-name accepts exact 24-character sanitized name with --mp-join");
    CheckError(Parse({"--input-profile"}),
        "unknown option: --input-profile",
        "bare --input-profile without value is rejected");
    CheckError(Parse({"--input-profile=a.cfg", "--input-profile=b.cfg"}),
        "--input-profile may be specified only once",
        "duplicate --input-profile is rejected");
    CheckSanitizedError(Parse({"--input-profile="}),
        "--input-profile requires a valid path", {},
        "empty --input-profile is rejected");
    CheckSanitizedError(
        Parse({"--input-profile=C:/Private/secret\n.cfg"}),
        "--input-profile requires a valid path", {"C:/Private/secret"},
        "--input-profile rejects newline control char without echoing path");
    CheckSanitizedError(
        Parse({"--input-profile=C:/Private/secret\x7f.cfg"}),
        "--input-profile requires a valid path", {"C:/Private/secret"},
        "--input-profile rejects DEL control char without echoing path");
    {
        const std::string oversized_input_profile =
            "--input-profile=" +
            std::string(omega::runtime::kMaxLaunchInputProfilePathBytes + 1U, 'a');
        const std::array oversized_args{std::string_view(oversized_input_profile)};
        CheckSanitizedError(omega::runtime::ParseLaunchOptions(oversized_args),
            "--input-profile requires a valid path", {"aaaaaaaa"},
            "--input-profile rejects paths above 4096-byte ceiling without echo");
    }
    CheckError(Parse({"--probe-only", "--input-profile=custom.cfg"}),
        "--probe-only cannot be combined with --input-profile",
        "--probe-only rejects --input-profile");

    // --mp-name=NAME tests
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox", "--mp-host",
                         "--mp-name"}),
        "unknown option: --mp-name",
        "bare --mp-name without value is rejected");
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox", "--mp-host",
                         "--mp-name=Alpha", "--mp-name=Bravo"}),
        "--mp-name may be specified only once",
        "duplicate --mp-name is rejected");
    constexpr std::string_view mp_name_error =
        "--mp-name requires 1..24 characters from [A-Za-z0-9_-]";
    const std::array<std::string_view, 8U> invalid_mp_name_args = {
        "--mp-name=",
        "--mp-name=TwentyFiveCharactersLong1",
        "--mp-name=Bad Space",
        "--mp-name=Bad.Dot",
        "--mp-name=Bad/Slash",
        "--mp-name=PrivateSecret!",
        "--mp-name=Ctrl\nName",
        "--mp-name=Del\x7fName",
    };
    for (const std::string_view bad_name : invalid_mp_name_args)
    {
        CheckSanitizedError(
            Parse({"--developer-diagnostics", "--3d-sandbox", "--mp-host",
                bad_name}),
            mp_name_error, {"PrivateSecret", "TwentyFiveCharactersLong1"},
            "invalid --mp-name is rejected without echoing value");
    }
    CheckError(Parse({"--mp-name=Alpha"}),
        "--mp-name requires --mp-host or --mp-join",
        "--mp-name alone requires --mp-host or --mp-join");
    CheckError(Parse({"--developer-diagnostics", "--3d-sandbox",
                         "--mp-name=Alpha"}),
        "--mp-name requires --mp-host or --mp-join",
        "--mp-name in 3d-sandbox still requires --mp-host or --mp-join");
    CheckError(Parse({"--probe-only", "--mp-name=Alpha"}),
        "--probe-only cannot be combined with --mp-name",
        "--probe-only rejects --mp-name");
    CheckError(Parse({"--developer-diagnostics", "--capture-run", "--frames=1",
                         "--mp-name=Alpha"}),
        "--mp-name cannot be combined with --capture-run",
        "--capture-run rejects --mp-name");
    CheckError(Parse({"--developer-diagnostics", "--canonical-level-view",
                         "--mp-name=Alpha"}),
        "--mp-name cannot be combined with --canonical-level-view",
        "--canonical-level-view rejects --mp-name");

    auto content = Parse({"--data-root=D:/Owned Game", "--level=minsk", "--probe-only"});
    Check(content && content->frame_limit == -1 && content->data_root &&
              content->data_root->generic_string() == "D:/Owned Game" &&
              content->level_code == "MINSK" && content->probe_only,
        "content, level, and probe options compose without filesystem access");
    auto rendered = Parse(
        {"--data-root=D:/Owned Game", "--level=minsk", "--frames=120"});
    Check(rendered && rendered->frame_limit == 120 && !rendered->probe_only,
        "content-backed rendering accepts an explicit frame limit");
    Check(rendered && !rendered->capture_run && !rendered->replay_capture,
        "ordinary finite rendering does not silently enable capture or replay");
    Check(Parse({"--data-root=D:/Owned Game"}).has_value(),
        "a data root may be validated without selecting a level");

    auto opening_movie = Parse({"--opening-movie=C:/Owned Media/opening.pss"});
    Check(opening_movie && opening_movie->opening_movie_path &&
              opening_movie->opening_movie_path->generic_string() ==
                  "C:/Owned Media/opening.pss",
        "an explicit opening movie path is preserved without filesystem access");
    auto opening_movie_member = Parse({"--opening-movie-member=IntroSynthetic.pss"});
    Check(opening_movie_member && opening_movie_member->opening_movie_member ==
              "IntroSynthetic.pss" && !opening_movie_member->opening_movie_path,
        "an explicit opening movie archive member is preserved without filesystem access");

    auto configured = Parse({"--config=D:/OpenOmega/runtime.cfg",
        "--set=log.minimum_severity=debug", "--set=frame.max_steps_per_frame=4"});
    Check(configured && configured->config_path &&
              configured->config_path->generic_string() == "D:/OpenOmega/runtime.cfg" &&
              configured->config_overrides.size() == 2U &&
              configured->config_overrides[0].key == "log.minimum_severity" &&
              configured->config_overrides[0].value == "debug" &&
              configured->config_overrides[1].key == "frame.max_steps_per_frame" &&
              configured->config_overrides[1].value == "4",
        "configuration file and bounded command-line overrides preserve source order");
    auto empty_value = Parse({"--set=debug.label="});
    Check(empty_value && empty_value->config_overrides.size() == 1U &&
              empty_value->config_overrides[0].value.empty(),
        "configuration overrides preserve legal empty values");

    Check(!Parse({"--frames=-1"}), "negative frame limits are rejected");
    CheckError(Parse({"--capture-run", "--frames=-1"}),
        "--frames requires a non-negative integer",
        "invalid frame syntax retains precedence over capture range validation");
    Check(!Parse({"--frames=999999999999999999999"}),
        "overflowing frame limits are rejected");
    Check(!Parse({"--frames=1", "--frames=2"}),
        "duplicate frame limits are rejected");

    auto screenshot = Parse({"--frames=5", "--screenshot-frame=3"});
    Check(screenshot && screenshot->screenshot_frame == 3 &&
              screenshot->frame_limit == 5,
        "a headless screenshot frame composes with a finite frame limit");
    auto screenshot_only = Parse({"--screenshot-frame=1"});
    Check(screenshot_only && screenshot_only->screenshot_frame == 1,
        "a headless screenshot frame does not itself require a frame limit");
    CheckError(Parse({"--screenshot-frame=0"}),
        "--screenshot-frame requires a positive integer",
        "a zero screenshot frame is rejected");
    CheckError(Parse({"--screenshot-frame=-1"}),
        "--screenshot-frame requires a positive integer",
        "a negative screenshot frame is rejected");
    CheckError(Parse({"--screenshot-frame="}),
        "--screenshot-frame requires a positive integer",
        "an empty screenshot frame value is rejected");
    CheckError(Parse({"--screenshot-frame=x"}),
        "--screenshot-frame requires a positive integer",
        "a non-integer screenshot frame is rejected");
    Check(!Parse({"--screenshot-frame=99999999999999999999"}),
        "an overflowing screenshot frame is rejected");
    CheckError(Parse({"--screenshot-frame=1", "--screenshot-frame=2"}),
        "--screenshot-frame may be specified only once",
        "duplicate screenshot frames are rejected");
    CheckError(Parse({"--data-root=A", "--probe-only", "--screenshot-frame=1"}),
        "--probe-only cannot be combined with --screenshot-frame",
        "headless probing exits before the GPU and cannot capture a frame");
    constexpr std::string_view screenshot_capture_error =
        "--screenshot-frame cannot be combined with --capture-run";
    CheckError(Parse({"--frames=3", "--capture-run", "--developer-diagnostics",
                         "--screenshot-frame=2"}),
        screenshot_capture_error,
        "deterministic capture rejects a screenshot request it cannot service");
    CheckError(Parse({"--screenshot-frame=2", "--developer-diagnostics",
                         "--replay-capture", "--capture-run", "--frames=3"}),
        screenshot_capture_error,
        "capture replay rejects screenshot requests in reverse argument order");
    constexpr std::string_view diagnostic_start_capture_error =
        "--start-diagnostic-play cannot be combined with --capture-run";
    CheckError(Parse({"--developer-diagnostics", "--start-diagnostic-play",
                         "--capture-run", "--frames=1"}),
        diagnostic_start_capture_error,
        "capture rejects pre-input diagnostic launch state absent from its trace schema");
    CheckError(Parse({"--replay-capture", "--frames=1", "--capture-run",
                         "--start-diagnostic-play", "--developer-diagnostics"}),
        diagnostic_start_capture_error,
        "capture replay rejects diagnostic launch state in reverse option order");

    const std::string maximum_frames = "--frames=" +
        std::to_string(omega::runtime::kMaximumRunCaptureSessionFrames);
    const std::string above_maximum_frames = "--frames=" +
        std::to_string(omega::runtime::kMaximumRunCaptureSessionFrames + 1U);
    const std::array maximum_capture_arguments{
        std::string_view(maximum_frames), std::string_view("--capture-run"),
        std::string_view("--developer-diagnostics")};
    auto maximum_capture = omega::runtime::ParseLaunchOptions(maximum_capture_arguments);
    Check(maximum_capture && maximum_capture->capture_run &&
              !maximum_capture->replay_capture &&
              maximum_capture->frame_limit == static_cast<int>(
                  omega::runtime::kMaximumRunCaptureSessionFrames),
        "capture-only accepts the exact shared session maximum");

    const std::array maximum_replay_arguments{
        std::string_view("--replay-capture"), std::string_view(maximum_frames),
        std::string_view("--capture-run"),
        std::string_view("--developer-diagnostics")};
    auto maximum_replay =
        omega::runtime::ParseLaunchOptions(maximum_replay_arguments);
    Check(maximum_replay && maximum_replay->capture_run &&
              maximum_replay->replay_capture &&
              maximum_replay->frame_limit == static_cast<int>(
                  omega::runtime::kMaximumRunCaptureSessionFrames),
        "capture replay accepts the exact shared session maximum");

    auto capture_first = Parse(
        {"--capture-run", "--frames=1", "--developer-diagnostics"});
    Check(capture_first && capture_first->capture_run &&
              !capture_first->replay_capture && capture_first->frame_limit == 1,
        "capture accepts its minimum frame count before the frame option");
    auto frames_first = Parse(
        {"--frames=7", "--developer-diagnostics", "--capture-run"});
    Check(frames_first && frames_first->capture_run &&
              !frames_first->replay_capture && frames_first->frame_limit == 7,
        "capture accepts the frame option before the capture flag");

    auto replay_first =
        Parse({"--replay-capture", "--capture-run", "--frames=1",
            "--developer-diagnostics"});
    Check(replay_first && replay_first->capture_run &&
              replay_first->replay_capture && replay_first->frame_limit == 1,
        "capture replay accepts replay before capture at the minimum frame count");
    auto capture_first_replay =
        Parse({"--frames=7", "--capture-run", "--replay-capture",
            "--developer-diagnostics"});
    Check(capture_first_replay && capture_first_replay->capture_run &&
              capture_first_replay->replay_capture &&
              capture_first_replay->frame_limit == 7,
        "capture replay accepts capture before replay");

    CheckError(Parse({"--capture-run", "--frames=1"}),
        "--capture-run requires --developer-diagnostics",
        "project diagnostic capture cannot run through normal retail-required mode");

    CheckError(Parse({"--capture-run", "--capture-run", "--frames=1"}),
        "--capture-run may be specified only once",
        "duplicate capture flags have a stable once-only error");
    CheckError(Parse({"--replay-capture", "--replay-capture", "--capture-run",
                         "--frames=1"}),
        "--replay-capture may be specified only once",
        "duplicate capture replay flags have a stable once-only error");
    CheckError(Parse({"--frames=1", "--replay-capture"}),
        "--replay-capture requires --capture-run",
        "capture replay requires the explicit capture mode");
    CheckError(Parse({"--replay-capture", "--capture-run"}),
        "--capture-run requires --frames",
        "capture replay inherits capture's explicit frame requirement");
    CheckError(Parse({"--replay-capture", "--capture-run", "--frames=-1"}),
        "--frames requires a non-negative integer",
        "capture replay preserves frame syntax validation priority");
    CheckError(Parse({"--capture-run"}), "--capture-run requires --frames",
        "capture requires an explicit frame option");
    const std::string capture_range_error =
        "--capture-run requires --frames in the range 1.." +
        std::to_string(omega::runtime::kMaximumRunCaptureSessionFrames);
    CheckError(Parse({"--frames=0", "--capture-run"}), capture_range_error,
        "capture rejects an explicitly empty run");
    CheckError(Parse({"--replay-capture", "--capture-run", "--frames=0"}),
        capture_range_error,
        "capture replay inherits capture's nonempty frame requirement");
    const std::array above_maximum_capture_arguments{
        std::string_view("--capture-run"), std::string_view(above_maximum_frames)};
    CheckError(omega::runtime::ParseLaunchOptions(above_maximum_capture_arguments),
        capture_range_error, "capture rejects a frame count above the shared session maximum");
    const std::array above_maximum_replay_arguments{
        std::string_view(above_maximum_frames), std::string_view("--replay-capture"),
        std::string_view("--capture-run")};
    CheckError(omega::runtime::ParseLaunchOptions(above_maximum_replay_arguments),
        capture_range_error,
        "capture replay inherits capture's shared session maximum");
    CheckError(Parse({"--capture-run=true", "--frames=1"}),
        "unknown option: --capture-run",
        "capture is an exact boolean token and does not accept an attached value");
    CheckError(Parse({"--replay-capture=true", "--capture-run", "--frames=1"}),
        "unknown option: --replay-capture",
        "capture replay is an exact boolean token without an attached value");
    CheckError(Parse({"--start-diagnostic-play=true", "--developer-diagnostics"}),
        "unknown option: --start-diagnostic-play",
        "diagnostic play start is an exact boolean token without an attached value");

    auto ordinary_zero = Parse({"--frames=0"});
    Check(ordinary_zero && ordinary_zero->frame_limit == 0 &&
              !ordinary_zero->capture_run && !ordinary_zero->replay_capture,
        "ordinary zero-frame startup retains its existing behavior");
    const std::array above_maximum_ordinary_arguments{
        std::string_view(above_maximum_frames)};
    auto above_maximum_ordinary =
        omega::runtime::ParseLaunchOptions(above_maximum_ordinary_arguments);
    Check(above_maximum_ordinary && !above_maximum_ordinary->capture_run &&
              !above_maximum_ordinary->replay_capture &&
              above_maximum_ordinary->frame_limit == static_cast<int>(
                  omega::runtime::kMaximumRunCaptureSessionFrames + 1U),
        "ordinary finite runs retain frame counts above the capture maximum");
    Check(!Parse({"--data-root="}), "empty data-root values are rejected");
    Check(!Parse({"--data-root=A", "--data-root=B"}),
        "duplicate data roots are rejected");
    CheckError(Parse({"--opening-movie="}), "--opening-movie requires a path",
        "empty opening movie paths are rejected");
    CheckError(Parse({"--opening-movie=A", "--opening-movie=B"}),
        "--opening-movie may be specified only once",
        "opening movie paths are once-only");
    CheckError(Parse({"--opening-movie-member="}),
        "--opening-movie-member requires a name",
        "empty opening movie member names are rejected");
    CheckError(Parse({"--opening-movie-member=A", "--opening-movie-member=B"}),
        "--opening-movie-member may be specified only once",
        "opening movie archive members are once-only");
    constexpr std::string_view opening_source_ambiguity_error =
        "--opening-movie and --opening-movie-member are mutually exclusive";
    CheckSanitizedError(Parse({"--opening-movie=C:/Private/movie.pss",
                            "--opening-movie-member=PrivateMember.pss"}),
        opening_source_ambiguity_error,
        {"C:/Private/movie.pss", "PrivateMember.pss"},
        "path plus archive-member selection is rejected without echoing either identity");
    CheckSanitizedError(Parse({"--opening-movie-member=PrivateMember.pss",
                            "--opening-movie=C:/Private/movie.pss"}),
        opening_source_ambiguity_error,
        {"C:/Private/movie.pss", "PrivateMember.pss"},
        "archive-member plus path selection is rejected in reverse order without identity data");
    constexpr std::string_view diagnostic_start_movie_error =
        "--start-diagnostic-play cannot be combined with --opening-movie";
    CheckError(Parse({"--developer-diagnostics", "--start-diagnostic-play",
                         "--opening-movie=C:/Owned Media/opening.pss"}),
        diagnostic_start_movie_error,
        "a direct diagnostic start cannot defer behind explicit movie playback");
    CheckError(Parse({"--opening-movie=C:/Owned Media/opening.pss",
                         "--start-diagnostic-play", "--developer-diagnostics"}),
        diagnostic_start_movie_error,
        "movie playback cannot overwrite a direct diagnostic start in reverse order");
    constexpr std::string_view diagnostic_start_movie_member_error =
        "--start-diagnostic-play cannot be combined with --opening-movie-member";
    CheckError(Parse({"--start-diagnostic-play",
                         "--opening-movie-member=IntroSynthetic.pss",
                         "--developer-diagnostics"}),
        diagnostic_start_movie_member_error,
        "a direct diagnostic start cannot defer behind archive movie playback");
    CheckError(Parse({"--developer-diagnostics",
                         "--opening-movie-member=IntroSynthetic.pss",
                         "--start-diagnostic-play"}),
        diagnostic_start_movie_member_error,
        "archive movie playback cannot overwrite a diagnostic start in reverse order");
    constexpr std::string_view opening_capture_error =
        "--opening-movie cannot be combined with --capture-run";
    CheckError(Parse({"--opening-movie=C:/Owned Media/opening.pss", "--capture-run", "--frames=1"}),
               opening_capture_error, "opening movie playback cannot enter deterministic capture");
    CheckError(Parse({"--frames=1", "--capture-run", "--opening-movie=C:/Owned Media/opening.pss"}),
               opening_capture_error,
               "capture cannot initialize opening movie playback in reverse argument order");
    CheckError(Parse({"--replay-capture", "--opening-movie=C:/Owned Media/opening.pss",
                      "--frames=1", "--capture-run"}),
               opening_capture_error,
               "capture replay remains isolated from unrepresented opening movie state");
    constexpr std::string_view opening_member_capture_error =
        "--opening-movie-member cannot be combined with --capture-run";
    CheckError(Parse({"--opening-movie-member=IntroSynthetic.pss", "--capture-run",
                         "--frames=1"}),
        opening_member_capture_error,
        "archive-backed opening movie playback cannot enter deterministic capture");
    CheckError(Parse({"--replay-capture", "--frames=1", "--capture-run",
                         "--opening-movie-member=IntroSynthetic.pss"}),
        opening_member_capture_error,
        "capture replay remains isolated from archive-backed movie state");
    Check(!Parse({"--config="}), "empty config paths are rejected");
    Check(!Parse({"--config=A", "--config=B"}), "duplicate config paths are rejected");
    Check(!Parse({"--set=missing_separator"}), "configuration overrides require an equals sign");
    Check(!Parse({"--set==missing_key"}), "configuration overrides require a key");
    CheckError(Parse({"--set=jobs.worker_count=1", "--set=jobs.worker_count=2"}),
        "--set key may be specified only once",
        "duplicate configuration override keys are rejected with a fixed diagnostic");
    CheckSanitizedError(
        Parse({"--set=privateuser.secretvault=PrivateUser-first-secret",
            "--set=privateuser.secretvault =SecretVault-second-secret"}),
        "--set key may be specified only once",
        {"privateuser.secretvault", "PrivateUser-first-secret", "SecretVault-second-secret"},
        "trimmed duplicate override diagnostics omit secret-looking keys and values");
    CheckSanitizedError(
        Parse({"--set=credentials.api_token=sk-live-first-secret",
            "--set=credentials.api_token=sk-live-second-secret"}),
        "--set key may be specified only once",
        {"credentials.api_token", "sk-live-first-secret", "sk-live-second-secret"},
        "duplicate override diagnostics omit secret-looking keys and values");
    Check(!Parse({"--level=MINSK"}), "level selection requires an explicit data root");
    Check(!Parse({"--data-root=A", "--level=../MINSK"}),
        "unsafe level components are rejected by the launch boundary");
    // A well-formed alphanumeric code that names no table entry must also fail
    // here: the boundary validates membership, not byte shape, so a typo cannot
    // reach content I/O and resurface later as a missing directory.
    CheckError(Parse({"--data-root=A", "--level=MINSK2"}),
        "--level requires a known level code",
        "an alphanumeric level that names no table entry is rejected at the boundary");
    auto deferred_probe_root = Parse({"--probe-only"});
    Check(deferred_probe_root && deferred_probe_root->probe_only &&
              !deferred_probe_root->data_root && !deferred_probe_root->level_code,
        "headless probing defers data-root validation until configuration is merged");
    Check(!Parse({"--probe-only", "--probe-only", "--data-root=A"}),
        "duplicate probe flags are rejected");
    Check(!Parse({"--data-root=A", "--probe-only", "--frames=1"}),
        "headless probing cannot silently discard a frame limit");
    CheckError(Parse({"--data-root=A", "--probe-only", "--opening-movie=B"}),
        "--probe-only cannot be combined with --opening-movie",
        "headless content probing cannot initialize movie playback");
    CheckError(Parse({"--data-root=A", "--probe-only",
                         "--opening-movie-member=IntroSynthetic.pss"}),
        "--probe-only cannot be combined with --opening-movie-member",
        "headless content probing cannot initialize archive-backed movie playback");
    CheckError(Parse({"--data-root=A", "--probe-only",
                         "--developer-diagnostics"}),
        "--probe-only cannot be combined with --developer-diagnostics",
        "headless retail-data probing does not enable project-authored presentation");
    CheckError(Parse({"--probe-only", "--start-diagnostic-play",
                         "--developer-diagnostics"}),
        "--probe-only cannot be combined with --start-diagnostic-play",
        "headless probing cannot activate a rendered diagnostic scene");
    CheckError(Parse({"--developer-diagnostics", "--start-diagnostic-play",
                         "--probe-only"}),
        "--probe-only cannot be combined with --start-diagnostic-play",
        "diagnostic start and probe remain mutually exclusive in reverse order");
    CheckError(Parse({"--replay-capture", "--capture-run", "--data-root=A",
                         "--probe-only", "--frames=1"}),
        "--probe-only cannot be combined with --frames",
        "capture replay cannot bypass the existing probe and frame exclusion");
    CheckError(Parse({"--unknown"}), "unknown option: --unknown",
        "unknown long-option names are rejected without being discarded");
    CheckError(Parse({"--openomega-package-contract-sentinel"}),
        "unknown option: --openomega-package-contract-sentinel",
        "the package argument-forwarding sentinel retains its frozen diagnostic");
    constexpr std::string_view private_path =
        "C:/Users/"
        "private-user/Private Vault/opening.pss";
    CheckSanitizedError(Parse({private_path}), "unknown option", {private_path},
        "positional path diagnostics omit the complete private-looking value");
    CheckSanitizedError(
        Parse({"--opening-moviz=C:/Users/"
               "private-user/Private Vault/opening.pss"}),
        "unknown option: --opening-moviz", {private_path},
        "unknown option diagnostics retain only a validated name before equals");
    constexpr std::string_view malformed_secret_option =
        "--bad$name=sk-live-private-value";
    CheckSanitizedError(Parse({malformed_secret_option}), "unknown option",
        {malformed_secret_option, "sk-live-private-value"},
        "malformed option names fall back to a fixed value-free diagnostic");

    auto help = Parse({"--help"});
    Check(help && help->show_help && !help->capture_run &&
              !help->replay_capture,
        "the standalone long help option is accepted without capture or replay");
    auto short_help = Parse({"-h"});
    Check(short_help && short_help->show_help && !short_help->capture_run &&
              !short_help->replay_capture,
        "the standalone short help option is accepted without capture or replay");
    Check(!Parse({"--help", "--frames=0"}),
        "help cannot mask invalid or side-effecting option combinations");
    CheckError(Parse({"--help", "--capture-run"}),
        "--help cannot be combined with other options",
        "standalone help validation precedes capture dependency validation");
    CheckError(Parse({"--capture-run", "-h", "--frames=1"}),
        "--help cannot be combined with other options",
        "capture cannot be combined with short help in any argument order");
    CheckError(Parse({"--help", "--replay-capture"}),
        "--help cannot be combined with other options",
        "standalone help validation precedes capture replay dependencies");
    CheckError(Parse({"--replay-capture", "-h", "--capture-run", "--frames=1"}),
        "--help cannot be combined with other options",
        "capture replay cannot be combined with short help in any argument order");
    CheckError(Parse({"--help", "-h"}), "help may be requested only once",
        "long and short help aliases share the existing once-only contract");
    CheckError(Parse({"--start-diagnostic-play", "--developer-diagnostics",
                         "--help"}),
        "--help cannot be combined with other options",
        "standalone help cannot mask a diagnostic start request");

    // Wave 65b: --headless and --diagnostic-summary positive and negative cases.
    {
        const auto headless_only = Parse({"--headless"});
        Check(headless_only.has_value() && headless_only->headless &&
                  !headless_only->diagnostic_summary,
            "--headless parses standalone");

        const auto headless_and_summary =
            Parse({"--developer-diagnostics", "--headless", "--diagnostic-summary",
                "--frames=2"});
        Check(headless_and_summary.has_value() && headless_and_summary->headless &&
                  headless_and_summary->diagnostic_summary &&
                  headless_and_summary->frame_limit == 2,
            "--headless and --diagnostic-summary combine cleanly under --developer-diagnostics");

        const auto headless_capture =
            Parse({"--developer-diagnostics", "--headless", "--frames=1", "--capture-run"});
        Check(headless_capture.has_value() && headless_capture->headless &&
                  headless_capture->capture_run,
            "--headless combines cleanly with --capture-run");

        CheckError(Parse({"--headless", "--headless"}),
            "--headless may be specified only once",
            "duplicate --headless is rejected");
        CheckError(Parse({"--probe-only", "--headless"}),
            "--probe-only cannot be combined with --headless",
            "--probe-only rejects --headless");
        CheckError(Parse({"--help", "--headless"}),
            "--help cannot be combined with other options",
            "--help rejects --headless");

        CheckError(Parse({"--developer-diagnostics", "--diagnostic-summary",
                             "--diagnostic-summary"}),
            "--diagnostic-summary may be specified only once",
            "duplicate --diagnostic-summary is rejected");
        CheckError(Parse({"--probe-only", "--diagnostic-summary"}),
            "--probe-only cannot be combined with --diagnostic-summary",
            "--probe-only rejects --diagnostic-summary");
        CheckError(Parse({"--developer-diagnostics", "--frames=1", "--capture-run",
                             "--diagnostic-summary"}),
            "--diagnostic-summary cannot be combined with --capture-run",
            "--capture-run rejects --diagnostic-summary");
        CheckError(Parse({"--diagnostic-summary"}),
            "--diagnostic-summary requires --developer-diagnostics",
            "--diagnostic-summary requires --developer-diagnostics");
        CheckError(Parse({"--help", "--diagnostic-summary"}),
            "--help cannot be combined with other options",
            "--help rejects --diagnostic-summary");
    }

    const std::string_view usage = omega::runtime::LaunchUsage();
    Check(usage == "usage: openomega [-h|--help]\n"
                   "       openomega [--config=PATH] [--input-profile=PATH] [--set=KEY=VALUE ...] "
                   "[--frames=N [--capture-run [--replay-capture]]] "
                   "[--screenshot-frame=N] [--fixed-capture-step] [--headless] "
                   "[--data-root=PATH [--level=CODE]] [--probe-only] "
                   "[--opening-movie=PATH | --opening-movie-member=NAME] "
                   "[--developer-diagnostics [--start-diagnostic-play] [--diagnostic-summary] "
                   "[--canonical-level-view | --3d-sandbox [--cooked-package=PATH] "
                   "[--mp-host[=PORT] | --mp-join=HOST:PORT] [--mp-name=NAME]]]\n",
        "usage documents standalone help plus nested diagnostic, replay, level, input profile, and multiplayer dependencies");
    return failures;
}
