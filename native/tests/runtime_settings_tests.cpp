#include "omega/runtime/runtime_settings.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>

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

[[nodiscard]] bool WriteTextFile(
    const std::filesystem::path& path, const std::string_view text)
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    return output.good();
}

void CheckProfileError(
    const std::expected<std::optional<omega::runtime::ContentLaunchProfile>,
        omega::runtime::ContentLaunchProfileError>& result,
    const omega::runtime::ContentLaunchProfileErrorCode code,
    const std::string_view message,
    const std::string_view context)
{
    Check(!result && result.error().code == code && result.error().message == message, context);
}

void CheckNoPrivateFragments(
    const std::string_view diagnostic, const std::string_view context)
{
    constexpr std::array forbidden{
        std::string_view("PrivateUser"),
        std::string_view("SecretVault"),
        std::string_view("privateuser"),
        std::string_view("secretvault"),
        std::string_view("raw-secret"),
        std::string_view("C:/Users/"),
    };
    for (const std::string_view fragment : forbidden)
        Check(diagnostic.find(fragment) == std::string_view::npos, context);
}

template<typename T>
void CheckInputFreeError(const std::expected<T, std::string>& result,
    const std::string_view expected, const std::string_view context)
{
    Check(!result, context);
    if (result)
        return;
    Check(result.error() == expected, context);
    CheckNoPrivateFragments(result.error(), context);
}
} // namespace

int RuntimeSettingsFailureCount()
{
    auto empty = omega::runtime::ParseConfigText("");
    Check(empty.has_value(), "an empty runtime configuration parses");
    if (empty)
    {
        auto defaults = omega::runtime::ResolveRuntimeSettings(*empty);
        Check(defaults &&
                  defaults->minimum_log_severity == omega::runtime::LogSeverity::Info &&
                  defaults->log_ring_capacity == omega::runtime::kDefaultLogRingCapacity &&
                  defaults->jobs.worker_count == omega::runtime::DefaultJobWorkerCount() &&
                  defaults->jobs.max_pending_jobs ==
                      omega::runtime::kDefaultMaxPendingJobs &&
                  defaults->frame.simulation_step ==
                      omega::runtime::kDefaultSimulationStep &&
                  defaults->frame.max_steps_per_frame ==
                      omega::runtime::kDefaultMaxStepsPerFrame &&
                   defaults->frame.max_frame_delta ==
                       omega::runtime::kDefaultMaxFrameDelta &&
                   defaults->max_input_events_per_frame ==
                       omega::runtime::kDefaultMaxInputEventsPerFrame &&
                   !defaults->gamepad_enabled &&
                   defaults->accessibility == omega::runtime::AccessibilitySettings{} &&
                   defaults->accessibility.ui_scale_percent ==
                       omega::runtime::kDefaultAccessibilityUiScalePercent &&
                   !defaults->accessibility.high_contrast_hud &&
                   !defaults->accessibility.toggle_aim &&
                   !defaults->accessibility.toggle_crouch &&
                   !defaults->accessibility.toggle_sprint &&
                   !defaults->accessibility.audio_cue_captions,
            "the empty store resolves to explicit synthetic-shell defaults");
    }

    auto configured = omega::runtime::ParseConfigText(
        "log.minimum_severity = debug\n"
        "log.ring_capacity = 17\n"
        "jobs.worker_count = 2\n"
        "jobs.max_pending_jobs = 33\n"
        "frame.simulation_step_ns = 1000000\n"
        "frame.max_steps_per_frame = 3\n"
        "frame.max_delta_ns = 5000000\n"
        "input.max_events_per_frame = 41\n"
        "input.gamepad_enabled = true\n"
        "accessibility.ui_scale_percent = 150\n"
        "accessibility.high_contrast_hud = true\n"
        "accessibility.toggle_aim = true\n"
        "accessibility.toggle_crouch = true\n"
        "accessibility.toggle_sprint = true\n"
        "accessibility.audio_cue_captions = true\n");
    Check(configured.has_value(), "a complete runtime configuration parses");
    if (configured)
    {
        auto resolved = omega::runtime::ResolveRuntimeSettings(*configured);
        Check(resolved && resolved->minimum_log_severity == omega::runtime::LogSeverity::Debug &&
                  resolved->log_ring_capacity == 17U && resolved->jobs.worker_count == 2U &&
                  resolved->jobs.max_pending_jobs == 33U &&
                  resolved->frame.simulation_step == std::chrono::milliseconds{1} &&
                  resolved->frame.max_steps_per_frame == 3U &&
                  resolved->frame.max_frame_delta == std::chrono::milliseconds{5} &&
                  resolved->max_input_events_per_frame == 41U &&
                  resolved->gamepad_enabled &&
                  resolved->accessibility.ui_scale_percent == 150U &&
                  resolved->accessibility.high_contrast_hud &&
                  resolved->accessibility.toggle_aim &&
                  resolved->accessibility.toggle_crouch &&
                  resolved->accessibility.toggle_sprint &&
                  resolved->accessibility.audio_cue_captions,
            "known keys resolve without clamping or hidden defaults");
    }

    auto unknown = omega::runtime::ParseConfigText(
        "privateuser.secretvault = PrivateUser-SecretVault-raw-secret\n");
    Check(unknown.has_value(), "unknown private setting fixture parses");
    if (unknown)
    {
        CheckInputFreeError(omega::runtime::ResolveRuntimeSettings(*unknown),
            "unknown runtime setting",
            "unknown-setting diagnostics omit the key and value");
    }
    auto bad_severity = omega::runtime::ParseConfigText(
        "log.minimum_severity = PrivateUser-SecretVault-raw-secret-severity\n");
    Check(bad_severity.has_value(), "private log severity fixture parses");
    if (bad_severity)
    {
        CheckInputFreeError(omega::runtime::ResolveRuntimeSettings(*bad_severity),
            "log.minimum_severity must be one of trace, debug, info, warning, or error",
            "unsupported log severities are rejected without echoing the raw value");
    }
    auto bad_workers = omega::runtime::ParseConfigText("jobs.worker_count = 0\n");
    Check(bad_workers && !omega::runtime::ResolveRuntimeSettings(*bad_workers),
        "service-owned worker bounds are enforced");
    auto bad_delta = omega::runtime::ParseConfigText(
        "frame.simulation_step_ns = 2000000\nframe.max_delta_ns = 1000000\n");
    Check(bad_delta && !omega::runtime::ResolveRuntimeSettings(*bad_delta),
        "the frame delta clamp cannot be shorter than one simulation step");
    auto bad_integer = omega::runtime::ParseConfigText(
        "input.max_events_per_frame = C:/Users/"
        "PrivateUser/SecretVault/raw-secret\n");
    Check(bad_integer.has_value(), "private integer setting fixture parses");
    if (bad_integer)
    {
        CheckInputFreeError(omega::runtime::ResolveRuntimeSettings(*bad_integer),
            "input.max_events_per_frame: config integer value must be a canonical base-10 int64",
            "typed setting diagnostics retain strict parsing without raw values");
    }
    auto bad_gamepad = omega::runtime::ParseConfigText(
        "input.gamepad_enabled = PrivateUser-SecretVault-raw-secret\n");
    Check(bad_gamepad.has_value(), "private gamepad setting fixture parses");
    if (bad_gamepad)
    {
        CheckInputFreeError(omega::runtime::ResolveRuntimeSettings(*bad_gamepad),
            "input.gamepad_enabled: config boolean value must be exactly 'true' or 'false'",
            "gamepad opt-in rejects non-boolean values without echoing private input");
    }

    // Accessibility bounds, exact booleans, and unknown accessibility.* key rejection.
    for (const int valid_scale : {100, 200})
    {
        auto cfg = omega::runtime::ParseConfigText(
            "accessibility.ui_scale_percent = " + std::to_string(valid_scale) + "\n");
        Check(cfg.has_value(), "boundary accessibility scale parses");
        if (cfg)
        {
            auto res = omega::runtime::ResolveRuntimeSettings(*cfg);
            Check(res.has_value() &&
                      res->accessibility.ui_scale_percent ==
                          static_cast<std::uint32_t>(valid_scale),
                "accessibility.ui_scale_percent accepts exact [100, 200] boundaries");
        }
    }
    for (const int invalid_scale : {99, 201})
    {
        auto cfg = omega::runtime::ParseConfigText(
            "accessibility.ui_scale_percent = " + std::to_string(invalid_scale) + "\n");
        Check(cfg.has_value(), "out-of-range accessibility scale fixture parses");
        if (cfg)
        {
            CheckInputFreeError(omega::runtime::ResolveRuntimeSettings(*cfg),
                "accessibility.ui_scale_percent must be in [100, 200]",
                "accessibility.ui_scale_percent rejects out-of-range values without clamping");
        }
    }
    for (const std::string_view bool_key : {
             "accessibility.high_contrast_hud",
             "accessibility.toggle_aim",
             "accessibility.toggle_crouch",
             "accessibility.toggle_sprint",
             "accessibility.audio_cue_captions",
         })
    {
        auto cfg = omega::runtime::ParseConfigText(
            std::string(bool_key) + " = PrivateUser-SecretVault-raw-secret\n");
        Check(cfg.has_value(), "private accessibility boolean fixture parses");
        if (cfg)
        {
            CheckInputFreeError(omega::runtime::ResolveRuntimeSettings(*cfg),
                std::string(bool_key) +
                    ": config boolean value must be exactly 'true' or 'false'",
                "accessibility boolean settings reject non-booleans without echoing raw input");
        }
    }
    auto unknown_accessibility = omega::runtime::ParseConfigText(
        "accessibility.nope = PrivateUser-SecretVault-raw-secret\n");
    Check(unknown_accessibility.has_value(), "unknown accessibility key fixture parses");
    if (unknown_accessibility)
    {
        CheckInputFreeError(omega::runtime::ResolveRuntimeSettings(*unknown_accessibility),
            "unknown runtime setting",
            "unknown accessibility.* keys remain rejected without echoing key or value");
    }

    using omega::runtime::ContentLaunchProfileErrorCode;
    Check(omega::runtime::ContentLaunchProfileErrorCodeName(
              ContentLaunchProfileErrorCode::MissingDataRoot) == "missing-data-root" &&
              omega::runtime::ContentLaunchProfileErrorCodeName(
                  ContentLaunchProfileErrorCode::InvalidDataRoot) == "invalid-data-root" &&
              omega::runtime::ContentLaunchProfileErrorCodeName(
                  ContentLaunchProfileErrorCode::InvalidLevelCode) == "invalid-level-code" &&
              omega::runtime::ContentLaunchProfileErrorCodeName(
                  ContentLaunchProfileErrorCode::InvalidOpeningMovieMember) ==
                  "invalid-opening-movie-member" &&
              omega::runtime::ContentLaunchProfileErrorCodeName(
                  ContentLaunchProfileErrorCode::InvalidOptions) == "invalid-options" &&
              omega::runtime::ContentLaunchProfileErrorCodeName(
                  static_cast<ContentLaunchProfileErrorCode>(255U)) == "unknown",
        "content launch profile error names are stable and unknown values fail closed");

    omega::runtime::LaunchOptions no_content_options;
    if (empty)
    {
        auto no_content = omega::runtime::ResolveContentLaunchProfile(no_content_options, *empty);
        Check(no_content && !no_content->has_value(),
            "an empty effective store and empty direct options select no content");
    }

    auto configured_content = omega::runtime::ParseConfigText(
        "content.data_root = configured/content\n"
        "content.level_code = minsk\n"
        "content.opening_movie_member = MOVIES/OPENING.BIN\n");
    Check(configured_content && omega::runtime::ResolveRuntimeSettings(*configured_content),
        "content launch keys are known strict runtime settings");
    if (configured_content)
    {
        auto resolved_content = omega::runtime::ResolveContentLaunchProfile(
            no_content_options, *configured_content);
        Check(resolved_content && resolved_content->has_value() &&
                  (*resolved_content)->data_root ==
                      std::filesystem::path("configured/content") &&
                  (*resolved_content)->level_code == std::optional<std::string>{"MINSK"} &&
                  (*resolved_content)->opening_movie_member ==
                      std::optional<std::string>{"MOVIES/OPENING.BIN"},
            "configured content resolves a native path, uppercase level code, and exact owner movie selection");

        omega::runtime::LaunchOptions direct_content;
        direct_content.data_root = std::filesystem::path("direct/content");
        direct_content.level_code = "tokyo";
        auto direct_resolved = omega::runtime::ResolveContentLaunchProfile(
            direct_content, *configured_content);
        Check(direct_resolved && direct_resolved->has_value() &&
                  (*direct_resolved)->data_root == std::filesystem::path("direct/content") &&
                  (*direct_resolved)->level_code == std::optional<std::string>{"TOKYO"} &&
                  !(*direct_resolved)->opening_movie_member,
            "a valid direct root and level atomically override configured content");

        direct_content.level_code.reset();
        auto root_only = omega::runtime::ResolveContentLaunchProfile(
            direct_content, *configured_content);
        Check(root_only && root_only->has_value() &&
                  (*root_only)->data_root == std::filesystem::path("direct/content") &&
                  !(*root_only)->level_code &&
                  !(*root_only)->opening_movie_member,
            "a direct root never inherits configured level or opening-movie selection");

        omega::runtime::LaunchOptions direct_movie;
        direct_movie.opening_movie_path = std::filesystem::path("owned/opening.bin");
        auto direct_movie_resolved = omega::runtime::ResolveContentLaunchProfile(
            direct_movie, *configured_content);
        Check(direct_movie_resolved && direct_movie_resolved->has_value() &&
                  !(*direct_movie_resolved)->opening_movie_member,
            "a direct movie path atomically overrides the configured archive member");

        omega::runtime::LaunchOptions probe_with_configured_movie;
        probe_with_configured_movie.probe_only = true;
        auto probe_result = omega::runtime::ResolveContentLaunchProfile(
            probe_with_configured_movie, *configured_content);
        CheckProfileError(probe_result, ContentLaunchProfileErrorCode::InvalidOptions,
            "direct content launch options are inconsistent",
            "probe mode rejects an effective configured opening movie member");

        omega::runtime::LaunchOptions diagnostic_start_with_configured_movie;
        diagnostic_start_with_configured_movie.start_diagnostic_play = true;
        diagnostic_start_with_configured_movie.front_end_presentation_mode =
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics;
        auto diagnostic_start_result = omega::runtime::ResolveContentLaunchProfile(
            diagnostic_start_with_configured_movie, *configured_content);
        CheckProfileError(diagnostic_start_result,
            ContentLaunchProfileErrorCode::InvalidOptions,
            "direct content launch options are inconsistent",
            "diagnostic start rejects an effective configured opening movie member before app creation");
    }

    const std::string unicode_root_bytes = "configured/\xCE\xA9-data";
    auto unicode_content = omega::runtime::ParseConfigText(
        "content.data_root = " + unicode_root_bytes + "\n");
    if (unicode_content)
    {
        auto resolved_unicode = omega::runtime::ResolveContentLaunchProfile(
            no_content_options, *unicode_content);
        const std::u8string expected_utf8 = u8"configured/\u03A9-data";
        Check(resolved_unicode && resolved_unicode->has_value() &&
                  (*resolved_unicode)->data_root == std::filesystem::path(expected_utf8),
            "configured UTF-8 content paths resolve without the Windows ANSI code page");
    }
    else
    {
        Check(false, "a valid UTF-8 content path parses");
    }

    auto missing_content_root = omega::runtime::ParseConfigText(
        "content.level_code = MINSK\n");
    Check(missing_content_root.has_value(), "the missing-root fixture parses");
    if (missing_content_root)
    {
        auto result = omega::runtime::ResolveContentLaunchProfile(
            no_content_options, *missing_content_root);
        CheckProfileError(result, ContentLaunchProfileErrorCode::MissingDataRoot,
            "content.data_root is required when content.level_code is set",
            "a configured level without a root returns the fixed missing-root error");

        omega::runtime::LaunchOptions valid_direct;
        valid_direct.data_root = std::filesystem::path("direct/content");
        result = omega::runtime::ResolveContentLaunchProfile(valid_direct, *missing_content_root);
        CheckProfileError(result, ContentLaunchProfileErrorCode::MissingDataRoot,
            "content.data_root is required when content.level_code is set",
            "malformed effective configuration remains fatal when direct CLI would win");
    }

    auto movie_without_content_root = omega::runtime::ParseConfigText(
        "content.opening_movie_member = MOVIES/OPENING.BIN\n");
    Check(movie_without_content_root.has_value(),
          "the configured movie-without-root fixture parses");
    if (movie_without_content_root)
    {
        auto result = omega::runtime::ResolveContentLaunchProfile(
            no_content_options, *movie_without_content_root);
        CheckProfileError(result, ContentLaunchProfileErrorCode::MissingDataRoot,
            "content.data_root is required when content.level_code is set",
            "a configured opening movie member without a data root fails closed");
    }

    auto empty_movie_member = omega::runtime::ParseConfigText(
        "content.data_root = configured/content\n"
        "content.opening_movie_member =\n");
    Check(empty_movie_member.has_value(), "the empty movie-member fixture parses");
    if (empty_movie_member)
    {
        auto result = omega::runtime::ResolveContentLaunchProfile(
            no_content_options, *empty_movie_member);
        CheckProfileError(result,
            ContentLaunchProfileErrorCode::InvalidOpeningMovieMember,
            "content.opening_movie_member must be a non-empty bounded value",
            "an empty configured opening movie member is rejected");
    }

    auto empty_content_root = omega::runtime::ParseConfigText(
        "content.data_root =\n");
    Check(empty_content_root.has_value(), "the empty-root fixture parses");
    if (empty_content_root)
    {
        auto result = omega::runtime::ResolveContentLaunchProfile(
            no_content_options, *empty_content_root);
        CheckProfileError(result, ContentLaunchProfileErrorCode::InvalidDataRoot,
            "content.data_root must be a non-empty valid path",
            "an empty configured root returns the fixed invalid-root error");
    }

    auto invalid_content_level = omega::runtime::ParseConfigText(
        "content.data_root = secret-configured-root\n"
        "content.level_code = secret-invalid-level\n");
    Check(invalid_content_level.has_value(), "the invalid-level fixture parses");
    if (invalid_content_level)
    {
        omega::runtime::LaunchOptions valid_direct;
        valid_direct.data_root = std::filesystem::path("secret-direct-root");
        valid_direct.level_code = "MINSK";
        auto result = omega::runtime::ResolveContentLaunchProfile(
            valid_direct, *invalid_content_level);
        CheckProfileError(result, ContentLaunchProfileErrorCode::InvalidLevelCode,
            "content.level_code must name one of the known level codes",
            "invalid configured level bytes remain fatal when valid direct CLI would win");
        Check(!result && result.error().message.find("secret") == std::string::npos,
            "content profile diagnostics never echo configured or direct values");
    }

    auto long_content_level = omega::runtime::ParseConfigText(
        "content.data_root = configured/content\n"
        "content.level_code = ABCDEFGHIJKLMNOPQRSTUVWXYZ1234567\n");
    Check(long_content_level.has_value(), "the overlong-level fixture parses");
    if (long_content_level)
    {
        auto result = omega::runtime::ResolveContentLaunchProfile(
            no_content_options, *long_content_level);
        CheckProfileError(result, ContentLaunchProfileErrorCode::InvalidLevelCode,
            "content.level_code must name one of the known level codes",
            "a configured level longer than any known code is rejected");
    }

    // Level validation is membership in the decoded reference table, not a byte
    // range. These two fixtures were previously accepted purely because they
    // were 1 and 32 ASCII alphanumeric bytes; neither names a level, so both
    // must now be rejected before any content I/O is attempted.
    auto boundary_content_levels = omega::runtime::ParseConfigText(
        "content.data_root = configured/content\n"
        "content.level_code = a\n");
    Check(boundary_content_levels.has_value(), "the one-byte-level fixture parses");
    if (boundary_content_levels)
    {
        auto result = omega::runtime::ResolveContentLaunchProfile(
            no_content_options, *boundary_content_levels);
        CheckProfileError(result, ContentLaunchProfileErrorCode::InvalidLevelCode,
            "content.level_code must name one of the known level codes",
            "a well-formed one-byte level that names no level is rejected");
    }

    boundary_content_levels = omega::runtime::ParseConfigText(
        "content.data_root = configured/content\n"
        "content.level_code = abcdefghijklmnopqrstuvwxyz123456\n");
    Check(boundary_content_levels.has_value(), "the 32-byte-level fixture parses");
    if (boundary_content_levels)
    {
        auto result = omega::runtime::ResolveContentLaunchProfile(
            no_content_options, *boundary_content_levels);
        CheckProfileError(result, ContentLaunchProfileErrorCode::InvalidLevelCode,
            "content.level_code must name one of the known level codes",
            "a well-formed 32-byte level that names no level is rejected");
    }

    // A shortest and a longest real code both round-trip with case folding.
    auto shortest_real_level = omega::runtime::ParseConfigText(
        "content.data_root = configured/content\n"
        "content.level_code = tokyo\n");
    Check(shortest_real_level.has_value(), "the shortest-real-level fixture parses");
    if (shortest_real_level)
    {
        auto result = omega::runtime::ResolveContentLaunchProfile(
            no_content_options, *shortest_real_level);
        Check(result && result->has_value() &&
                  (*result)->level_code == std::optional<std::string>{"TOKYO"},
            "a shortest known level is accepted and normalized");
    }

    auto longest_real_level = omega::runtime::ParseConfigText(
        "content.data_root = configured/content\n"
        "content.level_code = KyRgStAn\n");
    Check(longest_real_level.has_value(), "the longest-real-level fixture parses");
    if (longest_real_level)
    {
        auto result = omega::runtime::ResolveContentLaunchProfile(
            no_content_options, *longest_real_level);
        Check(result && result->has_value() &&
                  (*result)->level_code == std::optional<std::string>{"KYRGSTAN"},
            "a longest known level is accepted regardless of input case");
    }

    auto empty_content_level = omega::runtime::ParseConfigText(
        "content.data_root = configured/content\n"
        "content.level_code =\n");
    Check(empty_content_level.has_value(), "the empty-level fixture parses");
    if (empty_content_level)
    {
        auto result = omega::runtime::ResolveContentLaunchProfile(
            no_content_options, *empty_content_level);
        CheckProfileError(result, ContentLaunchProfileErrorCode::InvalidLevelCode,
            "content.level_code must name one of the known level codes",
            "an empty configured level is rejected rather than treated as absent");
    }

    if (empty)
    {
        omega::runtime::LaunchOptions missing_direct_root;
        missing_direct_root.level_code = "MINSK";
        auto result = omega::runtime::ResolveContentLaunchProfile(missing_direct_root, *empty);
        CheckProfileError(result, ContentLaunchProfileErrorCode::InvalidOptions,
            "direct content launch options are inconsistent",
            "an impossible direct level-without-root representation fails defensively");

        omega::runtime::LaunchOptions empty_direct_root;
        empty_direct_root.data_root = std::filesystem::path{};
        result = omega::runtime::ResolveContentLaunchProfile(empty_direct_root, *empty);
        CheckProfileError(result, ContentLaunchProfileErrorCode::InvalidOptions,
            "direct content launch options are inconsistent",
            "an impossible empty direct root representation fails defensively");

        omega::runtime::LaunchOptions invalid_direct_level;
        invalid_direct_level.data_root = std::filesystem::path("direct/content");
        invalid_direct_level.level_code = "BAD-LEVEL";
        result = omega::runtime::ResolveContentLaunchProfile(invalid_direct_level, *empty);
        CheckProfileError(result, ContentLaunchProfileErrorCode::InvalidOptions,
            "direct content launch options are inconsistent",
            "an impossible invalid direct level representation fails defensively");
    }

    omega::runtime::LaunchOptions override_only;
    override_only.config_overrides.push_back(
        {.key = "jobs.worker_count", .value = "1"});
    auto overridden = omega::runtime::LoadRuntimeConfig(override_only);
    Check(overridden && overridden->RequireInt64("jobs.worker_count") == 1,
        "command-line overrides apply to the empty default store");

    omega::runtime::LaunchOptions malformed_private_override;
    malformed_private_override.config_overrides.push_back(
        {.key = "PrivateUser.SecretVault", .value = "raw-secret-value"});
    CheckInputFreeError(omega::runtime::LoadRuntimeConfig(malformed_private_override),
        "--set override: config override: config key contains a byte outside [a-z0-9_.]",
        "malformed --set diagnostics omit the key and value");

    omega::runtime::LaunchOptions private_integer_override;
    private_integer_override.config_overrides.push_back(
        {.key = "jobs.worker_count",
            .value = "C:/Users/"
                     "PrivateUser/SecretVault/raw-secret-worker-count"});
    auto private_integer_override_config =
        omega::runtime::LoadRuntimeConfig(private_integer_override);
    Check(private_integer_override_config.has_value(),
        "a printable private --set integer value reaches typed validation");
    if (private_integer_override_config)
    {
        CheckInputFreeError(
            omega::runtime::ResolveRuntimeSettings(*private_integer_override_config),
            "jobs.worker_count: config integer value must be a canonical base-10 int64",
            "invalid integer --set diagnostics omit the raw value");
    }

    omega::runtime::LaunchOptions private_unknown_override;
    private_unknown_override.config_overrides.push_back(
        {.key = "privateuser.secretvault", .value = "PrivateUser-SecretVault-raw-secret"});
    auto private_unknown_override_config =
        omega::runtime::LoadRuntimeConfig(private_unknown_override);
    Check(private_unknown_override_config.has_value(),
        "a valid private-shaped unknown --set key reaches settings validation");
    if (private_unknown_override_config)
    {
        CheckInputFreeError(
            omega::runtime::ResolveRuntimeSettings(*private_unknown_override_config),
            "unknown runtime setting",
            "unknown --set diagnostics omit the key and value");
    }

    const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = std::filesystem::temp_directory_path() /
                      ("omega-runtime-settings-tests-PrivateUser-SecretVault-" +
                          std::to_string(suffix));
    std::error_code file_error;
    std::filesystem::create_directories(root, file_error);
    Check(!file_error, "temporary runtime-settings directory is created");
    const auto config_path = root / "openomega.cfg";
    Check(WriteTextFile(config_path,
              "jobs.worker_count = 2\n"
              "log.minimum_severity = warning\n"
              "content.data_root = file/content\n"
              "content.level_code = training\n"),
        "runtime-settings fixture is written");

    omega::runtime::LaunchOptions file_options;
    file_options.config_path = config_path;
    file_options.config_overrides.push_back(
        {.key = "jobs.worker_count", .value = "3"});
    file_options.config_overrides.push_back(
        {.key = "content.data_root", .value = "override/content"});
    file_options.config_overrides.push_back(
        {.key = "content.level_code", .value = "zurich"});
    auto file_config = omega::runtime::LoadRuntimeConfig(file_options);
    Check(file_config && file_config->RequireInt64("jobs.worker_count") == 3 &&
              file_config->RequireString("log.minimum_severity") == "warning",
        "command-line values override a bounded configuration file");
    if (file_config)
    {
        auto file_profile = omega::runtime::ResolveContentLaunchProfile(
            file_options, *file_config);
        Check(file_profile && file_profile->has_value() &&
                  (*file_profile)->data_root == std::filesystem::path("override/content") &&
                  (*file_profile)->level_code == std::optional<std::string>{"ZURICH"},
            "effective --set content values override the selected explicit file");

        file_options.data_root = std::filesystem::path("direct/content");
        file_options.level_code = "italy";
        file_profile = omega::runtime::ResolveContentLaunchProfile(file_options, *file_config);
        Check(file_profile && file_profile->has_value() &&
                  (*file_profile)->data_root == std::filesystem::path("direct/content") &&
                  (*file_profile)->level_code == std::optional<std::string>{"ITALY"},
            "direct content atomically wins over effective --set and explicit file values");

        file_options.level_code.reset();
        file_profile = omega::runtime::ResolveContentLaunchProfile(file_options, *file_config);
        Check(file_profile && file_profile->has_value() &&
                  (*file_profile)->data_root == std::filesystem::path("direct/content") &&
                  !(*file_profile)->level_code,
            "a direct root-only choice does not inherit an effective --set level");
    }

    const auto private_integer_config_path = root / "PrivateUser-SecretVault-integer.cfg";
    Check(WriteTextFile(private_integer_config_path,
              "jobs.worker_count = C:/Users/"
              "PrivateUser/SecretVault/raw-secret-file-value\n"),
        "private integer file-profile fixture is written");
    omega::runtime::LaunchOptions private_integer_file_options;
    private_integer_file_options.config_path = private_integer_config_path;
    auto private_integer_file_config =
        omega::runtime::LoadRuntimeConfig(private_integer_file_options);
    Check(private_integer_file_config.has_value(),
        "a printable private file value reaches typed validation");
    if (private_integer_file_config)
    {
        CheckInputFreeError(
            omega::runtime::ResolveRuntimeSettings(*private_integer_file_config),
            "jobs.worker_count: config integer value must be a canonical base-10 int64",
            "invalid integer file diagnostics omit source path, key, and value");
    }

    const auto private_unknown_config_path = root / "PrivateUser-SecretVault-unknown.cfg";
    Check(WriteTextFile(private_unknown_config_path,
              "privateuser.secretvault = PrivateUser-SecretVault-raw-secret-file-value\n"),
        "private unknown-key file-profile fixture is written");
    omega::runtime::LaunchOptions private_unknown_file_options;
    private_unknown_file_options.config_path = private_unknown_config_path;
    auto private_unknown_file_config =
        omega::runtime::LoadRuntimeConfig(private_unknown_file_options);
    Check(private_unknown_file_config.has_value(),
        "a valid private-shaped unknown file key reaches settings validation");
    if (private_unknown_file_config)
    {
        CheckInputFreeError(
            omega::runtime::ResolveRuntimeSettings(*private_unknown_file_config),
            "unknown runtime setting",
            "unknown file-setting diagnostics omit source path, key, and value");
    }

    omega::runtime::LaunchOptions invalid_override_options;
    invalid_override_options.config_path = config_path;
    invalid_override_options.data_root = std::filesystem::path("direct/content");
    invalid_override_options.level_code = "MINSK";
    invalid_override_options.config_overrides.push_back(
        {.key = "content.level_code", .value = "invalid-level"});
    auto invalid_override_config = omega::runtime::LoadRuntimeConfig(invalid_override_options);
    Check(invalid_override_config.has_value(), "an opaque invalid-level override is stored");
    if (invalid_override_config)
    {
        auto result = omega::runtime::ResolveContentLaunchProfile(
            invalid_override_options, *invalid_override_config);
        CheckProfileError(result, ContentLaunchProfileErrorCode::InvalidLevelCode,
            "content.level_code must name one of the known level codes",
            "invalid effective --set content remains fatal before valid direct CLI precedence");
    }

    const auto missing_config_path = root / "missing.cfg";
    file_options.config_path = missing_config_path;
    const auto missing_config = omega::runtime::LoadRuntimeConfig(file_options);
    Check(!missing_config,
        "a requested missing runtime configuration is fatal");
    if (!missing_config)
    {
        Check(missing_config.error() ==
                  "runtime configuration explicit profile: unable to open config file",
            "an explicit runtime configuration failure uses the fixed categorical label");
        Check(missing_config.error().find(missing_config_path.string()) == std::string::npos &&
                  missing_config.error().find("PrivateUser") == std::string::npos &&
                  missing_config.error().find("SecretVault") == std::string::npos,
            "an explicit runtime configuration failure omits private path identity");
    }
    // Atomic accessibility config persistence: round-trip, unrelated preservation, default
    // stripping, out-of-range fail-closed, and unsafe-path rejection without path echo.
    {
        const auto a11y_dir = root / "nested_a11y";
        const auto a11y_cfg = a11y_dir / "openomega.cfg";
        omega::runtime::AccessibilitySettings custom_a11y{
            .ui_scale_percent = 150U,
            .high_contrast_hud = true,
            .toggle_aim = true,
            .toggle_crouch = false,
            .toggle_sprint = true,
            .audio_cue_captions = true,
        };
        const auto saved_new =
            omega::runtime::SaveRuntimeAccessibilitySettingsAtomically(a11y_cfg, custom_a11y);
        Check(saved_new.has_value(),
            "SaveRuntimeAccessibilitySettingsAtomically creates missing parent and writes file");
        std::size_t file_count = 0U;
        std::error_code dir_ec;
        for (const auto& entry : std::filesystem::directory_iterator(a11y_dir, dir_ec))
        {
            (void)entry;
            ++file_count;
        }
        Check(!dir_ec && file_count == 1U,
            "atomic accessibility save leaves zero lingering temporary files");

        const auto loaded_new = omega::runtime::LoadConfigFile(a11y_cfg);
        Check(loaded_new.has_value(), "saved accessibility config loads cleanly");
        if (loaded_new)
        {
            const auto resolved = omega::runtime::ResolveRuntimeSettings(*loaded_new);
            Check(resolved.has_value() && resolved->accessibility == custom_a11y &&
                      loaded_new->entry_count() == 5U,
                "non-default accessibility keys round-trip cleanly and omit false defaults");
        }

        // Preserve unrelated existing keys while updating and stripping defaults.
        const auto preserve_cfg = root / "preserve_a11y.cfg";
        Check(WriteTextFile(preserve_cfg,
                  "log.minimum_severity = debug\n"
                  "input.gamepad_enabled = true\n"
                  "accessibility.ui_scale_percent = 175\n"
                  "accessibility.high_contrast_hud = true\n"),
            "seed existing config with unrelated and accessibility keys");
        const auto saved_updated =
            omega::runtime::SaveRuntimeAccessibilitySettingsAtomically(preserve_cfg, custom_a11y);
        Check(saved_updated.has_value(), "updating existing config succeeds");
        const auto loaded_updated = omega::runtime::LoadConfigFile(preserve_cfg);
        Check(loaded_updated.has_value(), "updated config loads cleanly");
        if (loaded_updated)
        {
            const auto resolved = omega::runtime::ResolveRuntimeSettings(*loaded_updated);
            Check(resolved.has_value() &&
                      resolved->minimum_log_severity == omega::runtime::LogSeverity::Debug &&
                      resolved->gamepad_enabled && resolved->accessibility == custom_a11y,
                "SaveRuntimeAccessibilitySettingsAtomically preserves unrelated keys");
        }

        const auto saved_defaults = omega::runtime::SaveRuntimeAccessibilitySettingsAtomically(
            preserve_cfg, omega::runtime::AccessibilitySettings{});
        Check(saved_defaults.has_value(), "resetting accessibility settings to defaults succeeds");
        const auto loaded_defaults = omega::runtime::LoadConfigFile(preserve_cfg);
        Check(loaded_defaults.has_value() && loaded_defaults->entry_count() == 2U,
            "saving default accessibility strips all accessibility.* keys while keeping unrelated");
        if (loaded_defaults)
        {
            const auto resolved = omega::runtime::ResolveRuntimeSettings(*loaded_defaults);
            Check(resolved.has_value() &&
                      resolved->minimum_log_severity == omega::runtime::LogSeverity::Debug &&
                      resolved->gamepad_enabled &&
                      resolved->accessibility == omega::runtime::AccessibilitySettings{},
                "stripped default accessibility resolves cleanly with unrelated keys intact");
        }

        // Out-of-range ui_scale_percent fails closed without creating output file.
        for (const std::uint32_t bad_scale : {99U, 201U})
        {
            omega::runtime::AccessibilitySettings bad_a11y{};
            bad_a11y.ui_scale_percent = bad_scale;
            const auto bad_out = root / "bad_scale_should_not_exist.cfg";
            const auto bad_save =
                omega::runtime::SaveRuntimeAccessibilitySettingsAtomically(bad_out, bad_a11y);
            std::error_code exists_ec;
            Check(!bad_save && !std::filesystem::exists(bad_out, exists_ec),
                "out-of-range accessibility ui_scale_percent fails closed without creating file");
        }

        // Empty path, directory path, and '..' traversal fail closed without path echo.
        const auto empty_save = omega::runtime::SaveRuntimeAccessibilitySettingsAtomically(
            std::filesystem::path{}, custom_a11y);
        Check(!empty_save, "empty path fails closed");
        const auto dir_save =
            omega::runtime::SaveRuntimeAccessibilitySettingsAtomically(a11y_dir, custom_a11y);
        Check(!dir_save && dir_save.error().find("nested_a11y") == std::string::npos,
            "directory path fails closed without echoing host path");
        const auto dotdot_path = a11y_dir / ".." / "PrivateUser-SecretVault-dotdot.cfg";
        const auto dotdot_save =
            omega::runtime::SaveRuntimeAccessibilitySettingsAtomically(dotdot_path, custom_a11y);
        std::error_code dotdot_ec;
        Check(!dotdot_save &&
                  dotdot_save.error().find("PrivateUser") == std::string::npos &&
                  dotdot_save.error().find("SecretVault") == std::string::npos &&
                  !std::filesystem::exists(root / "PrivateUser-SecretVault-dotdot.cfg", dotdot_ec),
            "'..' traversal fails closed without echoing private path or creating file");
    }

    // Wave 25: GraphicsSettings preset resolution, sub-key overrides, and atomic persistence.
    {
        omega::runtime::LaunchOptions preset_opts;
        preset_opts.config_overrides.push_back(
            {.key = "graphics.preset", .value = "enhanced-pc"});
        const auto preset_cfg = omega::runtime::LoadRuntimeConfig(preset_opts);
        Check(preset_cfg.has_value(), "graphics.preset=enhanced-pc parses cleanly");
        if (preset_cfg)
        {
            const auto resolved = omega::runtime::ResolveRuntimeSettings(*preset_cfg);
            Check(resolved.has_value() &&
                      resolved->graphics == omega::runtime::GraphicsSettings::MakeEnhancedPc(),
                "graphics.preset=enhanced-pc activates full EnhancedPc bundle in one flag");
        }

        preset_opts.config_overrides.push_back(
            {.key = "graphics.filmic_tonemap", .value = "false"});
        preset_opts.config_overrides.push_back(
            {.key = "graphics.internal_scale_percent", .value = "150"});
        const auto override_cfg = omega::runtime::LoadRuntimeConfig(preset_opts);
        if (override_cfg)
        {
            const auto resolved = omega::runtime::ResolveRuntimeSettings(*override_cfg);
            auto expected = omega::runtime::GraphicsSettings::MakeEnhancedPc();
            expected.filmic_tonemap = false;
            expected.internal_scale_percent = 150U;
            Check(resolved.has_value() && resolved->graphics == expected,
                "explicit graphics.* sub-keys override the enhanced-pc preset base");
        }

        omega::runtime::LaunchOptions bad_preset;
        bad_preset.config_overrides.push_back(
            {.key = "graphics.preset", .value = "PrivateUser-SecretVault-bad"});
        const auto bad_preset_cfg = omega::runtime::LoadRuntimeConfig(bad_preset);
        if (bad_preset_cfg)
        {
            CheckInputFreeError(omega::runtime::ResolveRuntimeSettings(*bad_preset_cfg),
                "graphics.preset: must be ps2-classic or enhanced-pc",
                "invalid graphics.preset fails closed without echoing raw value");
        }

        const auto gfx_dir = root / "nested_gfx";
        const auto gfx_cfg = gfx_dir / "openomega.cfg";
        const auto saved_enh = omega::runtime::SaveRuntimeGraphicsSettingsAtomically(
            gfx_cfg, omega::runtime::GraphicsSettings::MakeEnhancedPc());
        Check(saved_enh.has_value(),
            "SaveRuntimeGraphicsSettingsAtomically writes EnhancedPc preset cleanly");
        const auto loaded_enh = omega::runtime::LoadConfigFile(gfx_cfg);
        Check(loaded_enh.has_value() && loaded_enh->entry_count() == 1U,
            "saving pure EnhancedPc preset emits only graphics.preset = enhanced-pc");
        if (loaded_enh)
        {
            const auto resolved = omega::runtime::ResolveRuntimeSettings(*loaded_enh);
            Check(resolved.has_value() &&
                      resolved->graphics == omega::runtime::GraphicsSettings::MakeEnhancedPc(),
                "persisted EnhancedPc preset round-trips cleanly");
        }

        const auto preserve_gfx = root / "preserve_gfx.cfg";
        Check(WriteTextFile(preserve_gfx,
                  "log.minimum_severity = debug\n"
                  "accessibility.high_contrast_hud = true\n"),
            "seed config with unrelated + accessibility keys for graphics save test");
        auto custom_gfx = omega::runtime::GraphicsSettings::MakeEnhancedPc();
        custom_gfx.filmic_tonemap = false;
        custom_gfx.pc_adapted_text = false;
        custom_gfx.internal_scale_percent = 150U;
        Check(omega::runtime::SaveRuntimeGraphicsSettingsAtomically(preserve_gfx, custom_gfx)
                  .has_value(),
            "SaveRuntimeGraphicsSettingsAtomically persists customized EnhancedPc settings");
        const auto loaded_custom = omega::runtime::LoadConfigFile(preserve_gfx);
        if (loaded_custom)
        {
            const auto resolved = omega::runtime::ResolveRuntimeSettings(*loaded_custom);
            Check(resolved.has_value() &&
                      resolved->minimum_log_severity == omega::runtime::LogSeverity::Debug &&
                      resolved->accessibility.high_contrast_hud &&
                      resolved->graphics == custom_gfx,
                "SaveRuntimeGraphicsSettingsAtomically preserves unrelated keys and round-trips overrides");
        }

        Check(omega::runtime::SaveRuntimeGraphicsSettingsAtomically(
                  preserve_gfx, omega::runtime::GraphicsSettings::MakeRetailPs2())
                  .has_value(),
            "resetting graphics settings to PS2 Classic succeeds");
        const auto loaded_classic = omega::runtime::LoadConfigFile(preserve_gfx);
        Check(loaded_classic.has_value() && loaded_classic->entry_count() == 2U,
            "saving PS2 Classic defaults strips all graphics.* keys while preserving unrelated keys");

        auto bad_gfx = omega::runtime::GraphicsSettings::MakeRetailPs2();
        bad_gfx.internal_scale_percent = 201U;
        Check(!omega::runtime::SaveRuntimeGraphicsSettingsAtomically(
                  root / "bad_gfx_scale.cfg", bad_gfx),
            "SaveRuntimeGraphicsSettingsAtomically rejects out-of-range internal_scale_percent");
        const auto dotdot_gfx = omega::runtime::SaveRuntimeGraphicsSettingsAtomically(
            gfx_dir / ".." / "PrivateUser-SecretVault-gfx.cfg", custom_gfx);
        Check(!dotdot_gfx && dotdot_gfx.error().find("PrivateUser") == std::string::npos,
            "SaveRuntimeGraphicsSettingsAtomically rejects '..' traversal without path echo");

        // Wave 33: UiThemeStyle (custom-ipca vs vanilla-disc) parsing, round-trip, default
        // omission/stripping, and fail-closed validation.
        static_assert(omega::runtime::UiThemeStyleName(omega::runtime::UiThemeStyle::CustomIpca) ==
                      "custom-ipca");
        static_assert(omega::runtime::UiThemeStyleName(omega::runtime::UiThemeStyle::VanillaDisc) ==
                      "vanilla-disc");

        omega::runtime::LaunchOptions vanilla_ui_opts;
        vanilla_ui_opts.config_overrides.push_back(
            {.key = "graphics.preset", .value = "enhanced-pc"});
        vanilla_ui_opts.config_overrides.push_back(
            {.key = "graphics.ui_style", .value = "vanilla-disc"});
        const auto vanilla_ui_cfg = omega::runtime::LoadRuntimeConfig(vanilla_ui_opts);
        Check(vanilla_ui_cfg.has_value(), "graphics.ui_style=vanilla-disc parses cleanly");
        if (vanilla_ui_cfg)
        {
            const auto resolved = omega::runtime::ResolveRuntimeSettings(*vanilla_ui_cfg);
            auto expected = omega::runtime::GraphicsSettings::MakeEnhancedPc();
            expected.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
            Check(resolved.has_value() && resolved->graphics == expected,
                "graphics.ui_style=vanilla-disc resolves cleanly on top of enhanced-pc");
        }

        omega::runtime::LaunchOptions custom_ui_opts;
        custom_ui_opts.config_overrides.push_back(
            {.key = "graphics.ui_style", .value = "custom-ipca"});
        const auto custom_ui_cfg = omega::runtime::LoadRuntimeConfig(custom_ui_opts);
        if (custom_ui_cfg)
        {
            const auto resolved = omega::runtime::ResolveRuntimeSettings(*custom_ui_cfg);
            Check(resolved.has_value() &&
                      resolved->graphics.ui_style == omega::runtime::UiThemeStyle::CustomIpca,
                "graphics.ui_style=custom-ipca resolves cleanly");
        }

        omega::runtime::LaunchOptions bad_ui_style;
        bad_ui_style.config_overrides.push_back(
            {.key = "graphics.ui_style", .value = "PrivateUser-SecretVault-bad"});
        const auto bad_ui_cfg = omega::runtime::LoadRuntimeConfig(bad_ui_style);
        if (bad_ui_cfg)
        {
            CheckInputFreeError(omega::runtime::ResolveRuntimeSettings(*bad_ui_cfg),
                "graphics.ui_style: must be custom-ipca or vanilla-disc",
                "invalid graphics.ui_style fails closed without echoing raw value");
        }

        const auto ui_style_cfg = root / "ui_style_gfx.cfg";
        Check(WriteTextFile(ui_style_cfg,
                  "log.minimum_severity = warning\n"
                  "accessibility.audio_cue_captions = true\n"),
            "seed config with unrelated keys for graphics.ui_style persistence test");
        auto vanilla_gfx = omega::runtime::GraphicsSettings::MakeEnhancedPc();
        vanilla_gfx.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
        Check(omega::runtime::SaveRuntimeGraphicsSettingsAtomically(ui_style_cfg, vanilla_gfx)
                  .has_value(),
            "SaveRuntimeGraphicsSettingsAtomically persists VanillaDisc ui_style");
        const auto loaded_vanilla_store = omega::runtime::LoadConfigFile(ui_style_cfg);
        Check(loaded_vanilla_store.has_value() &&
                  loaded_vanilla_store->entry_count() == 4U &&
                  loaded_vanilla_store->GetString("graphics.ui_style") ==
                      std::optional<std::string_view>{"vanilla-disc"},
            "persisting VanillaDisc on EnhancedPc writes graphics.preset and graphics.ui_style while preserving unrelated keys");
        if (loaded_vanilla_store)
        {
            const auto resolved = omega::runtime::ResolveRuntimeSettings(*loaded_vanilla_store);
            Check(resolved.has_value() &&
                      resolved->minimum_log_severity == omega::runtime::LogSeverity::Warning &&
                      resolved->accessibility.audio_cue_captions &&
                      resolved->graphics == vanilla_gfx,
                "persisted VanillaDisc ui_style round-trips cleanly");
        }

        vanilla_gfx.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
        Check(omega::runtime::SaveRuntimeGraphicsSettingsAtomically(ui_style_cfg, vanilla_gfx)
                  .has_value(),
            "resetting ui_style to CustomIpca saves atomically");
        const auto stripped_ui_store = omega::runtime::LoadConfigFile(ui_style_cfg);
        Check(stripped_ui_store.has_value() &&
                  stripped_ui_store->entry_count() == 3U &&
                  !stripped_ui_store->Contains("graphics.ui_style") &&
                  stripped_ui_store->Contains("graphics.preset") &&
                  stripped_ui_store->Contains("log.minimum_severity") &&
                  stripped_ui_store->Contains("accessibility.audio_cue_captions"),
            "resetting ui_style to default CustomIpca strips graphics.ui_style while preserving preset and unrelated keys");

        auto corrupt_ui_gfx = omega::runtime::GraphicsSettings::MakeRetailPs2();
        corrupt_ui_gfx.ui_style = static_cast<omega::runtime::UiThemeStyle>(99U);
        CheckInputFreeError(
            omega::runtime::SaveRuntimeGraphicsSettingsAtomically(ui_style_cfg, corrupt_ui_gfx),
            "graphics.ui_style is invalid",
            "SaveRuntimeGraphicsSettingsAtomically rejects invalid UiThemeStyle enum value");
    }

    std::filesystem::remove_all(root, file_error);
    Check(!file_error, "temporary runtime-settings directory is removed");
    return failures;
}
