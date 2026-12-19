#include "launcher_config.h"

#include "omega/runtime/config_service.h"
#include "omega/runtime/crash_recovery_sentinel.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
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

[[nodiscard]] bool WriteTextFile(const std::filesystem::path& path, const std::string_view text)
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output)
        return false;
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    return output.good();
}

[[nodiscard]] std::optional<std::string> ReadTextFile(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
        return std::nullopt;
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

void CheckSanitized(const std::string_view diagnostic, const std::string_view context)
{
    constexpr std::array forbidden{
        std::string_view("PrivateUser"), std::string_view("SecretVault"),
        std::string_view("privateuser"), std::string_view("secretvault"),
        std::string_view("raw-secret"),  std::string_view("C:/" "Users/"),
    };
    for (const std::string_view fragment : forbidden)
        Check(diagnostic.find(fragment) == std::string_view::npos, context);
}

template <typename T>
void CheckSanitizedFailure(const std::expected<T, std::string>& result,
                           const std::string_view context)
{
    Check(!result, context);
    if (!result)
        CheckSanitized(result.error(), context);
}

[[nodiscard]] bool HasLauncherTemporary(const std::filesystem::path& root)
{
    std::error_code iteration_error;
    std::filesystem::directory_iterator cursor(root, iteration_error);
    const std::filesystem::directory_iterator end;
    while (!iteration_error && cursor != end)
    {
        const std::string leaf = cursor->path().filename().string();
        if (leaf.find(".openomega.tmp.") != std::string::npos)
            return true;
        cursor.increment(iteration_error);
    }
    return false;
}
} // namespace

int main()
{
    using omega::launcher::LauncherPreferences;
    using omega::launcher::LoadLauncherPreferences;
    using omega::launcher::SaveLauncherPreferencesAtomically;

    const auto unique_suffix = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() /
        ("omega-launcher-config-PrivateUser-SecretVault-" + std::to_string(unique_suffix));
    const std::filesystem::path config_path = root / "openomega.cfg";
    std::error_code file_error;
    std::filesystem::remove_all(root, file_error);

    const auto missing = LoadLauncherPreferences(config_path);
    Check(missing && !missing->data_source && !missing->opening_movie_member &&
              !missing->gamepad_enabled,
          "a missing configuration resolves to launcher defaults");

    std::filesystem::create_directories(root, file_error);
    Check(!file_error, "the launcher config test directory is created");
    Check(WriteTextFile(config_path, "# a comment is intentionally canonicalized away\n"
                                     "log.minimum_severity = debug\n"
                                     "content.data_root = stale/source\n"
                                     "content.opening_movie_member = OLD/INTRO.BIN\n"
                                     "input.gamepad_enabled = true\n"),
          "the existing launcher configuration fixture is written");

    const std::filesystem::path unicode_source =
        root / std::filesystem::path(u8"Owned data \u03a9");
    LauncherPreferences preferences{
        .data_source = unicode_source,
        .opening_movie_member = "MOVIES/OPENING.BIN",
        .gamepad_enabled = false,
    };
    const auto first_save = SaveLauncherPreferencesAtomically(config_path, preferences);
    Check(first_save.has_value(), "folder and Unicode data-source paths save "
                                  "through the canonical config channel");
    Check(!HasLauncherTemporary(root),
          "a successful atomic replacement leaves no sibling temporary behind");

    const auto round_trip = LoadLauncherPreferences(config_path);
    Check(round_trip && round_trip->data_source == unicode_source &&
              round_trip->opening_movie_member ==
                  std::optional<std::string>{"MOVIES/OPENING.BIN"} &&
              !round_trip->gamepad_enabled,
          "a Unicode data source, private movie selection, and explicit false gamepad preference round-trip");

    auto preserved_store = omega::runtime::LoadConfigFile(config_path);
    Check(preserved_store && preserved_store->GetString("log.minimum_severity") ==
                                 std::optional<std::string_view>{"debug"},
          "saving launcher preferences preserves an unrelated known runtime "
          "setting");
    Check(preserved_store && preserved_store->entry_count() == 4U,
          "canonical replacement retains exactly the unrelated and "
          "launcher-owned entries");

    preferences.gamepad_enabled = true;
    const auto true_save = SaveLauncherPreferencesAtomically(config_path, preferences);
    const auto true_round_trip = LoadLauncherPreferences(config_path);
    Check(true_save && true_round_trip && true_round_trip->gamepad_enabled &&
              true_round_trip->data_source == unicode_source &&
              true_round_trip->opening_movie_member == preferences.opening_movie_member,
          "the opt-in true gamepad preference replaces false without disturbing "
          "the source");

    preferences.data_source.reset();
    const auto source_removal = SaveLauncherPreferencesAtomically(config_path, preferences);
    const auto source_removed = LoadLauncherPreferences(config_path);
    Check(source_removal && source_removed && !source_removed->data_source &&
              source_removed->opening_movie_member == preferences.opening_movie_member &&
              source_removed->gamepad_enabled,
          "an absent data-source preference omits the content.data_root entry");
    preserved_store = omega::runtime::LoadConfigFile(config_path);
    Check(preserved_store && !preserved_store->Contains("content.data_root") &&
              preserved_store->Contains("log.minimum_severity"),
          "removing the launcher source does not remove unrelated parsed settings");

    preferences.opening_movie_member.reset();
    const auto member_removal =
        SaveLauncherPreferencesAtomically(config_path, preferences);
    const auto member_removed = LoadLauncherPreferences(config_path);
    Check(member_removal && member_removed &&
              !member_removed->opening_movie_member,
          "an absent private movie selection omits its configuration entry");

    const std::filesystem::path malformed_bool_path = root / "malformed-bool.cfg";
    Check(WriteTextFile(malformed_bool_path, "input.gamepad_enabled = "
                                             "C:/" "Users/PrivateUser/SecretVault/raw-secret\n"),
          "the malformed private boolean fixture is written");
    const auto malformed_bool = LoadLauncherPreferences(malformed_bool_path);
    CheckSanitizedFailure(malformed_bool,
                          "a malformed gamepad value fails without exposing the raw private value");

    const std::filesystem::path malformed_path = root / "malformed-path.cfg";
    std::string invalid_utf8 = "content.data_root = PrivateUser-SecretVault-";
    invalid_utf8.push_back(static_cast<char>(0xC3U));
    invalid_utf8.push_back('(');
    invalid_utf8.append("-raw-secret\ninput.gamepad_enabled = false\n");
    Check(WriteTextFile(malformed_path, invalid_utf8),
          "the malformed private UTF-8 path fixture is written");
    const auto malformed_source = LoadLauncherPreferences(malformed_path);
    CheckSanitizedFailure(malformed_source,
                          "a malformed UTF-8 source fails without exposing path bytes");

    const std::filesystem::path malformed_member_path = root / "malformed-member.cfg";
    std::string invalid_member =
        "content.opening_movie_member = PrivateUser-SecretVault-";
    invalid_member.push_back(static_cast<char>(0xC3U));
    invalid_member.push_back('(');
    invalid_member.append("-raw-secret\n");
    Check(WriteTextFile(malformed_member_path, invalid_member),
          "the malformed private movie member fixture is written");
    const auto malformed_member =
        LoadLauncherPreferences(malformed_member_path);
    CheckSanitizedFailure(malformed_member,
                          "a malformed movie selection fails without exposing its bytes");

    const std::filesystem::path rejected_path = root / "rejected.cfg";
    LauncherPreferences control_source{
        .data_source =
            std::filesystem::path(std::u8string(u8"PrivateUser\nSecretVault-raw-secret")),
        .gamepad_enabled = false,
    };
    const auto rejected_control = SaveLauncherPreferencesAtomically(rejected_path, control_source);
    CheckSanitizedFailure(rejected_control,
                          "a path containing a control byte is rejected without exposing it");
    Check(!std::filesystem::exists(rejected_path) && !HasLauncherTemporary(root),
          "a rejected control-byte value writes neither a target nor a temporary");

    LauncherPreferences oversized_source{
        .data_source =
            std::filesystem::path(std::u8string(omega::runtime::kMaxConfigValueBytes + 1U, u8'x')),
        .gamepad_enabled = false,
    };
    const auto rejected_oversize =
        SaveLauncherPreferencesAtomically(rejected_path, oversized_source);
    CheckSanitizedFailure(rejected_oversize,
                          "a path over the config value budget is rejected without exposing it");
    Check(!std::filesystem::exists(rejected_path) && !HasLauncherTemporary(root),
          "an over-budget value is rejected before any filesystem publication");

    const auto canonical_text = ReadTextFile(config_path);
    Check(canonical_text && canonical_text->find("#") == std::string::npos &&
              canonical_text->find("log.minimum_severity = debug\n") != std::string::npos &&
              canonical_text->find("input.gamepad_enabled = true\n") != std::string::npos,
          "atomic replacement emits canonical key, separator, value, and LF "
          "records");

    // Crash-recovery sentinel launcher integration checks.
    {
        using omega::launcher::ClearLauncherCrashRecovery;
        using omega::launcher::DefaultLauncherCrashSentinelPath;
        using omega::launcher::InspectLauncherCrashRecovery;

        const std::filesystem::path sentinel_path = DefaultLauncherCrashSentinelPath(config_path);
        Check(sentinel_path == root / "openomega-session.sentinel",
              "DefaultLauncherCrashSentinelPath resolves sibling openomega-session.sentinel");
        Check(DefaultLauncherCrashSentinelPath({}).empty(),
              "DefaultLauncherCrashSentinelPath returns empty path for empty config path");

        const auto absent_recovery = InspectLauncherCrashRecovery(config_path);
        Check(absent_recovery.has_value() && !absent_recovery->sentinel_present &&
                  !absent_recovery->prior_unclean_exit &&
                  absent_recovery->consecutive_unclean_starts == 0U &&
                  !absent_recovery->recommend_safe_mode,
              "InspectLauncherCrashRecovery reports clean absent state before any crash");

        const auto active_session = omega::runtime::BeginCrashRecoverySession(sentinel_path);
        Check(active_session.has_value() && std::filesystem::exists(sentinel_path, file_error) &&
                  !file_error,
              "active runtime session creates sibling launcher crash sentinel");

        const auto detected_recovery = InspectLauncherCrashRecovery(config_path);
        Check(detected_recovery.has_value() && detected_recovery->sentinel_present &&
                  detected_recovery->prior_unclean_exit &&
                  detected_recovery->consecutive_unclean_starts == 1U &&
                  detected_recovery->recommend_safe_mode,
              "InspectLauncherCrashRecovery detects active unclean crash sentinel");

        const auto cleared_recovery = ClearLauncherCrashRecovery(config_path);
        Check(cleared_recovery.has_value() &&
                  !std::filesystem::exists(sentinel_path, file_error) && !file_error,
              "ClearLauncherCrashRecovery removes the crash sentinel completely");

        const auto post_clear = InspectLauncherCrashRecovery(config_path);
        Check(post_clear.has_value() && !post_clear->sentinel_present &&
                  !post_clear->prior_unclean_exit && !post_clear->recommend_safe_mode,
              "InspectLauncherCrashRecovery reports clean state after clear");

        Check(WriteTextFile(sentinel_path, "C:/" "Users/PrivateUser/SecretVault/raw-secret\n"),
              "corrupt crash sentinel fixture with private canary bytes is written");
        const auto corrupt_recovery = InspectLauncherCrashRecovery(config_path);
        CheckSanitizedFailure(
            corrupt_recovery,
            "corrupt crash sentinel fails inspection without leaking host path or raw content");
        Check(ClearLauncherCrashRecovery(config_path).has_value() &&
                  !std::filesystem::exists(sentinel_path, file_error) && !file_error,
              "ClearLauncherCrashRecovery removes corrupt crash sentinel");

        const std::filesystem::path traversal_config = root / "sub" / ".." / "openomega.cfg";
        CheckSanitizedFailure(
            InspectLauncherCrashRecovery(traversal_config),
            "InspectLauncherCrashRecovery rejects '..' traversal without leaking host path");
        CheckSanitizedFailure(
            ClearLauncherCrashRecovery(traversal_config),
            "ClearLauncherCrashRecovery rejects '..' traversal without leaking host path");
        CheckSanitizedFailure(
            InspectLauncherCrashRecovery({}),
            "InspectLauncherCrashRecovery rejects empty config path with sanitized diagnostic");
        CheckSanitizedFailure(
            ClearLauncherCrashRecovery({}),
            "ClearLauncherCrashRecovery rejects empty config path with sanitized diagnostic");
    }

    // Accessibility preference round-trip, default omission/stripping, and fail-closed validation.
    {
        const std::filesystem::path acc_config = root / "accessibility.cfg";
        Check(WriteTextFile(acc_config,
                  "log.minimum_severity = debug\ninput.gamepad_enabled = false\n"),
            "accessibility launcher config fixture writes cleanly");

        LauncherPreferences acc_prefs{};
        acc_prefs.accessibility.ui_scale_percent = 150U;
        acc_prefs.accessibility.high_contrast_hud = true;
        acc_prefs.accessibility.toggle_aim = true;
        acc_prefs.accessibility.toggle_crouch = true;
        acc_prefs.accessibility.toggle_sprint = true;
        acc_prefs.accessibility.audio_cue_captions = true;

        Check(SaveLauncherPreferencesAtomically(acc_config, acc_prefs).has_value(),
            "non-default accessibility preferences save atomically");
        const auto loaded_acc = LoadLauncherPreferences(acc_config);
        Check(loaded_acc.has_value() && loaded_acc->accessibility == acc_prefs.accessibility,
            "all six accessibility preferences round-trip through launcher config");

        const auto non_default_store = omega::runtime::LoadConfigFile(acc_config);
        Check(non_default_store && non_default_store->entry_count() == 8U &&
                  non_default_store->Contains("log.minimum_severity") &&
                  non_default_store->Contains("accessibility.ui_scale_percent") &&
                  non_default_store->Contains("accessibility.audio_cue_captions"),
            "non-default accessibility keys coexist with preserved unrelated entries");

        acc_prefs.accessibility = omega::runtime::AccessibilitySettings{};
        Check(SaveLauncherPreferencesAtomically(acc_config, acc_prefs).has_value(),
            "resetting accessibility preferences to defaults saves atomically");
        const auto reset_store = omega::runtime::LoadConfigFile(acc_config);
        const auto reloaded_default = LoadLauncherPreferences(acc_config);
        Check(reset_store && reset_store->entry_count() == 2U &&
                  reset_store->Contains("log.minimum_severity") &&
                  !reset_store->Contains("accessibility.ui_scale_percent") &&
                  !reset_store->Contains("accessibility.high_contrast_hud") &&
                  !reset_store->Contains("accessibility.toggle_aim") &&
                  !reset_store->Contains("accessibility.toggle_crouch") &&
                  !reset_store->Contains("accessibility.toggle_sprint") &&
                  !reset_store->Contains("accessibility.audio_cue_captions") &&
                  reloaded_default &&
                  reloaded_default->accessibility == omega::runtime::AccessibilitySettings{},
            "default accessibility values strip all accessibility keys while preserving unrelated entries");

        LauncherPreferences low_scale{};
        low_scale.accessibility.ui_scale_percent = 99U;
        LauncherPreferences high_scale{};
        high_scale.accessibility.ui_scale_percent = 201U;
        CheckSanitizedFailure(SaveLauncherPreferencesAtomically(acc_config, low_scale),
            "SaveLauncherPreferencesAtomically rejects ui_scale_percent < 100");
        CheckSanitizedFailure(SaveLauncherPreferencesAtomically(acc_config, high_scale),
            "SaveLauncherPreferencesAtomically rejects ui_scale_percent > 200");

        const std::filesystem::path bad_acc_scale = root / "bad-acc-scale.cfg";
        Check(WriteTextFile(bad_acc_scale, "accessibility.ui_scale_percent = 999\n"),
            "out-of-range accessibility scale fixture writes");
        CheckSanitizedFailure(LoadLauncherPreferences(bad_acc_scale),
            "LoadLauncherPreferences rejects out-of-range accessibility.ui_scale_percent");

        const std::filesystem::path bad_acc_bool = root / "bad-acc-bool.cfg";
        Check(WriteTextFile(bad_acc_bool,
                  "accessibility.high_contrast_hud = "
                  "C:/" "Users/PrivateUser/SecretVault/raw-secret\n"),
            "malformed accessibility bool fixture writes");
        CheckSanitizedFailure(LoadLauncherPreferences(bad_acc_bool),
            "LoadLauncherPreferences rejects malformed accessibility bool without echoing raw value");

        // Wave 25: GraphicsSettings round-trip, default omission, and fail-closed validation.
        const std::filesystem::path gfx_config = root / "launcher-graphics.cfg";
        Check(WriteTextFile(gfx_config, "log.minimum_severity = warning\n"),
            "graphics launcher config fixture writes");
        LauncherPreferences gfx_prefs{};
        gfx_prefs.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
        gfx_prefs.graphics.filmic_tonemap = false;
        Check(SaveLauncherPreferencesAtomically(gfx_config, gfx_prefs).has_value(),
            "EnhancedPc launcher graphics preferences save atomically");
        const auto loaded_gfx = LoadLauncherPreferences(gfx_config);
        Check(loaded_gfx.has_value() && loaded_gfx->graphics == gfx_prefs.graphics,
            "EnhancedPc launcher graphics preferences round-trip cleanly");

        gfx_prefs.graphics = omega::runtime::GraphicsSettings::MakeRetailPs2();
        Check(SaveLauncherPreferencesAtomically(gfx_config, gfx_prefs).has_value(),
            "resetting launcher graphics to PS2 Classic saves atomically");
        const auto reset_gfx_store = omega::runtime::LoadConfigFile(gfx_config);
        const auto reloaded_gfx_default = LoadLauncherPreferences(gfx_config);
        Check(reset_gfx_store && reset_gfx_store->entry_count() == 2U &&
                  !reset_gfx_store->Contains("graphics.preset") &&
                  !reset_gfx_store->Contains("graphics.filmic_tonemap") &&
                  reloaded_gfx_default &&
                  reloaded_gfx_default->graphics == omega::runtime::GraphicsSettings::MakeRetailPs2(),
            "PS2 Classic default strips all graphics.* keys while preserving unrelated entries");

        const std::filesystem::path bad_gfx_preset = root / "bad-gfx-preset.cfg";
        Check(WriteTextFile(bad_gfx_preset,
                  "graphics.preset = PrivateUser/SecretVault/raw-secret\n"),
            "invalid graphics.preset fixture writes");
        CheckSanitizedFailure(LoadLauncherPreferences(bad_gfx_preset),
            "LoadLauncherPreferences rejects invalid graphics.preset without echoing raw value");

        LauncherPreferences bad_gfx_scale{};
        bad_gfx_scale.graphics.internal_scale_percent = 250U;
        CheckSanitizedFailure(SaveLauncherPreferencesAtomically(gfx_config, bad_gfx_scale),
            "SaveLauncherPreferencesAtomically rejects internal_scale_percent > 200");

        // Wave 33: graphics.ui_style (custom-ipca vs vanilla-disc) round-trip, default
        // stripping, and fail-closed validation.
        LauncherPreferences ui_prefs{};
        ui_prefs.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
        ui_prefs.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
        Check(SaveLauncherPreferencesAtomically(gfx_config, ui_prefs).has_value(),
            "VanillaDisc launcher ui_style saves atomically");
        const auto loaded_ui = LoadLauncherPreferences(gfx_config);
        const auto loaded_ui_store = omega::runtime::LoadConfigFile(gfx_config);
        Check(loaded_ui.has_value() && loaded_ui->graphics == ui_prefs.graphics &&
                  loaded_ui_store &&
                  loaded_ui_store->GetString("graphics.ui_style") ==
                      std::optional<std::string_view>{"vanilla-disc"} &&
                  loaded_ui_store->GetString("log.minimum_severity") ==
                      std::optional<std::string_view>{"warning"},
            "VanillaDisc launcher ui_style round-trips and preserves unrelated entries");

        ui_prefs.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
        Check(SaveLauncherPreferencesAtomically(gfx_config, ui_prefs).has_value(),
            "resetting launcher ui_style to CustomIpca saves atomically");
        const auto stripped_ui = LoadLauncherPreferences(gfx_config);
        const auto stripped_ui_store = omega::runtime::LoadConfigFile(gfx_config);
        Check(stripped_ui.has_value() &&
                  stripped_ui->graphics.ui_style == omega::runtime::UiThemeStyle::CustomIpca &&
                  stripped_ui_store && !stripped_ui_store->Contains("graphics.ui_style") &&
                  stripped_ui_store->Contains("graphics.preset") &&
                  stripped_ui_store->Contains("log.minimum_severity"),
            "resetting launcher ui_style to CustomIpca strips graphics.ui_style while preserving preset and unrelated entries");

        const std::filesystem::path explicit_custom_ui = root / "explicit-custom-ui.cfg";
        Check(WriteTextFile(explicit_custom_ui, "graphics.ui_style = custom-ipca\n"),
            "explicit graphics.ui_style=custom-ipca fixture writes");
        const auto parsed_custom_ui = LoadLauncherPreferences(explicit_custom_ui);
        Check(parsed_custom_ui.has_value() &&
                  parsed_custom_ui->graphics.ui_style == omega::runtime::UiThemeStyle::CustomIpca,
            "LoadLauncherPreferences accepts explicit graphics.ui_style=custom-ipca");

        const std::filesystem::path bad_ui_style = root / "bad-ui-style.cfg";
        Check(WriteTextFile(bad_ui_style,
                  "graphics.ui_style = PrivateUser-SecretVault-bad\n"),
            "invalid graphics.ui_style fixture writes");
        CheckSanitizedFailure(LoadLauncherPreferences(bad_ui_style),
            "LoadLauncherPreferences rejects invalid graphics.ui_style without echoing raw value");

        LauncherPreferences invalid_enum_ui{};
        invalid_enum_ui.graphics.ui_style = static_cast<omega::runtime::UiThemeStyle>(77U);
        CheckSanitizedFailure(SaveLauncherPreferencesAtomically(gfx_config, invalid_enum_ui),
            "SaveLauncherPreferencesAtomically rejects invalid UiThemeStyle enum value");
    }

    std::filesystem::remove_all(root, file_error);
    Check(!file_error, "the launcher config test directory is removed");

    if (failures == 0)
        std::cout << "launcher config tests passed\n";
    return failures == 0 ? 0 : 1;
}
