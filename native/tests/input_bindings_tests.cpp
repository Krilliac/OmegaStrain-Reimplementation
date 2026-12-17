#include "omega/runtime/input_bindings.h"

#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>

namespace
{
using omega::runtime::BindingSlot;
using omega::runtime::DefaultInputBindingProfile;
using omega::runtime::DetectConflicts;
using omega::runtime::InputBindingErrorCode;
using omega::runtime::InputBindingErrorCodeName;
using omega::runtime::InputBindingProfile;
using omega::runtime::IsValidControlBinding;
using omega::runtime::kInputProfileMaximumFileBytes;
using omega::runtime::kInputProfileMaximumLineBytes;
using omega::runtime::kInputProfileMaximumTextBytes;
using omega::runtime::kLogicalInputActionCount;
using omega::runtime::LoadInputBindingProfileFromFile;
using omega::runtime::LogicalInputAction;
using omega::runtime::LogicalInputActionName;
using omega::runtime::NeutralControlBinding;
using omega::runtime::NeutralControlDevice;
using omega::runtime::NeutralGamepadButton;
using omega::runtime::NeutralKeyCode;
using omega::runtime::NeutralMouseButton;
using omega::runtime::ParseInputBindingProfile;
using omega::runtime::RebindAction;
using omega::runtime::RebindConflictPolicy;
using omega::runtime::ResetToDefaults;
using omega::runtime::SaveInputBindingProfileToFile;
using omega::runtime::SerializeInputBindingProfile;
using omega::runtime::ValidateInputBindingProfile;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

void TestDefaultProfileAndNames()
{
    const InputBindingProfile defaults = DefaultInputBindingProfile();
    Check(DetectConflicts(defaults).empty(), "default input profile has zero conflicts");

    for (std::size_t i = 0U; i < kLogicalInputActionCount; ++i)
    {
        const auto action = static_cast<LogicalInputAction>(i);
        Check(!LogicalInputActionName(action).empty() &&
                  LogicalInputActionName(action) != "unknown",
            "every logical action has a stable ASCII name");
        Check(IsValidControlBinding(defaults.actions[i].primary) &&
                  IsValidControlBinding(defaults.actions[i].secondary),
            "every default primary and secondary binding is valid");
    }
    Check(LogicalInputActionName(static_cast<LogicalInputAction>(0xFFU)) == "unknown",
        "out-of-range action name falls back to unknown");
    Check(!IsValidControlBinding(
              NeutralControlBinding{.device = NeutralControlDevice::Unbound, .code = 1U}),
        "unbound device with non-zero code is invalid");
    Check(!IsValidControlBinding(
              NeutralControlBinding{.device = NeutralControlDevice::Keyboard, .code = 0xFFFFU}),
        "unknown keyboard code is invalid");
    Check(InputBindingErrorCodeName(InputBindingErrorCode::BindingConflict) == "binding-conflict",
        "error code diagnostic names are stable");
}

void TestRebindConflictPoliciesAndReset()
{
    InputBindingProfile profile = DefaultInputBindingProfile();

    // RejectOnConflict refuses binding W (already MoveForward.primary) onto MoveBack.primary.
    {
        const auto res = RebindAction(profile, LogicalInputAction::MoveBack, BindingSlot::Primary,
            NeutralControlBinding::Key(NeutralKeyCode::W), RebindConflictPolicy::RejectOnConflict);
        Check(!res && res.error().code == InputBindingErrorCode::BindingConflict,
            "RejectOnConflict rejects duplicate physical binding");
        Check(profile == DefaultInputBindingProfile(), "rejected rebind leaves profile unchanged");
    }

    // ClearConflictingSlot moves W to MoveBack.primary and unbinds MoveForward.primary.
    {
        const auto res = RebindAction(profile, LogicalInputAction::MoveBack, BindingSlot::Primary,
            NeutralControlBinding::Key(NeutralKeyCode::W),
            RebindConflictPolicy::ClearConflictingSlot);
        Check(res.has_value(), "ClearConflictingSlot succeeds");
        Check(profile.actions[static_cast<std::size_t>(LogicalInputAction::MoveBack)].primary ==
                  NeutralControlBinding::Key(NeutralKeyCode::W),
            "ClearConflictingSlot assigns target slot");
        Check(!profile.actions[static_cast<std::size_t>(LogicalInputAction::MoveForward)]
                   .primary.IsBound(),
            "ClearConflictingSlot clears conflicting slot");
        Check(DetectConflicts(profile).empty(), "profile remains conflict-free after clear");
    }

    // SwapWithConflictingSlot swaps S (or another bound key) cleanly.
    ResetToDefaults(profile);
    Check(profile == DefaultInputBindingProfile(), "ResetToDefaults restores defaults");
    {
        const auto res = RebindAction(profile, LogicalInputAction::MoveBack, BindingSlot::Primary,
            NeutralControlBinding::Key(NeutralKeyCode::W),
            RebindConflictPolicy::SwapWithConflictingSlot);
        Check(res.has_value(), "SwapWithConflictingSlot succeeds");
        Check(profile.actions[static_cast<std::size_t>(LogicalInputAction::MoveBack)].primary ==
                      NeutralControlBinding::Key(NeutralKeyCode::W) &&
                  profile.actions[static_cast<std::size_t>(LogicalInputAction::MoveForward)]
                          .primary == NeutralControlBinding::Key(NeutralKeyCode::S),
            "SwapWithConflictingSlot exchanges both slots");
        Check(DetectConflicts(profile).empty(), "profile remains conflict-free after swap");
    }

    // Unbinding a slot always succeeds; invalid enums fail closed.
    Check(RebindAction(profile, LogicalInputAction::MoveBack, BindingSlot::Secondary,
              NeutralControlBinding::Unbound())
              .has_value(),
        "unbinding a slot succeeds");
    Check(!RebindAction(profile, static_cast<LogicalInputAction>(0xFFU), BindingSlot::Primary,
               NeutralControlBinding::Unbound())
               .has_value(),
        "invalid action rejected");
    Check(!RebindAction(profile, LogicalInputAction::Confirm, static_cast<BindingSlot>(0xFFU),
               NeutralControlBinding::Unbound())
               .has_value(),
        "invalid slot rejected");
    Check(!RebindAction(profile, LogicalInputAction::Confirm, BindingSlot::Primary,
               NeutralControlBinding::Key(NeutralKeyCode::Space),
               static_cast<RebindConflictPolicy>(0xFFU))
               .has_value(),
        "invalid policy rejected");

    // Manual conflict injection is detected deterministically.
    profile.actions[0].primary = NeutralControlBinding::Key(NeutralKeyCode::B);
    profile.actions[1].secondary = NeutralControlBinding::Key(NeutralKeyCode::B);
    const auto conflicts = DetectConflicts(profile);
    Check(conflicts.size() == 1U && conflicts[0].first_action == LogicalInputAction::MoveForward &&
              conflicts[0].first_slot == BindingSlot::Primary &&
              conflicts[0].second_action == LogicalInputAction::MoveBack &&
              conflicts[0].second_slot == BindingSlot::Secondary,
        "DetectConflicts reports exact conflicting slot pair");
}

void TestSerializeAndParseRoundTripAndErrors()
{
    InputBindingProfile profile = DefaultInputBindingProfile();
    Check(RebindAction(profile, LogicalInputAction::PrimaryFire, BindingSlot::Primary,
              NeutralControlBinding::Mouse(NeutralMouseButton::Middle))
              .has_value(),
        "rebind mouse button");
    Check(RebindAction(profile, LogicalInputAction::Confirm, BindingSlot::Secondary,
              NeutralControlBinding::Gamepad(NeutralGamepadButton::West))
              .has_value(),
        "rebind gamepad button");
    Check(RebindAction(profile, LogicalInputAction::ToggleWireframe, BindingSlot::Secondary,
              NeutralControlBinding::Unbound())
              .has_value(),
        "unbind wireframe secondary");

    const auto text_a = SerializeInputBindingProfile(profile);
    const auto text_b = SerializeInputBindingProfile(profile);
    Check(text_a.has_value() && text_b.has_value() && *text_a == *text_b,
        "profile serialization is deterministic");
    if (text_a)
    {
        const auto parsed = ParseInputBindingProfile(*text_a);
        Check(parsed.has_value() && *parsed == profile,
            "serialized profile round-trips identically");
    }

    // Comment lines and CRLF are tolerated in valid ASCII profiles; partial override merges on top
    // of defaults cleanly when conflict-free.
    {
        const auto partial = ParseInputBindingProfile(
            "# comment line\r\nmove_forward.primary=key:Q\r\n");
        Check(partial.has_value() &&
                  partial->actions[static_cast<std::size_t>(LogicalInputAction::MoveForward)]
                          .primary == NeutralControlBinding::Key(NeutralKeyCode::Q),
            "valid partial override parses cleanly");
    }

    // Strict fail-closed rejection cases:
    {
        const auto unknown = ParseInputBindingProfile("bogus_action.primary=key:W\n");
        Check(!unknown && unknown.error().code == InputBindingErrorCode::UnknownKey,
            "unknown action key rejected");
    }
    {
        const auto bad_slot = ParseInputBindingProfile("move_forward.tertiary=key:W\n");
        Check(!bad_slot && bad_slot.error().code == InputBindingErrorCode::UnknownKey,
            "unknown slot key rejected");
    }
    {
        const auto bad_token = ParseInputBindingProfile("move_forward.primary=key:NoSuchKey\n");
        Check(!bad_token && bad_token.error().code == InputBindingErrorCode::InvalidToken,
            "unknown control token rejected");
    }
    {
        const auto duplicate = ParseInputBindingProfile(
            "move_forward.primary=key:Q\nmove_forward.primary=key:E\n");
        Check(!duplicate && duplicate.error().code == InputBindingErrorCode::DuplicateKey,
            "duplicate key rejected");
    }
    {
        const auto malformed = ParseInputBindingProfile("not_a_key_value_line\n");
        Check(!malformed && malformed.error().code == InputBindingErrorCode::MalformedProfile,
            "malformed line without '=' rejected");
    }
    {
        const auto non_ascii = ParseInputBindingProfile("move_forward.primary=key:W\x80\n");
        Check(!non_ascii && non_ascii.error().code == InputBindingErrorCode::NonAsciiInput,
            "non-ASCII byte rejected");
    }
    {
        const std::string overlong_line =
            "move_forward.primary=" + std::string(kInputProfileMaximumLineBytes, 'A') + "\n";
        const auto res = ParseInputBindingProfile(overlong_line);
        Check(!res && res.error().code == InputBindingErrorCode::LimitExceeded,
            "overlong line rejected");
    }
    {
        const std::string huge_text(kInputProfileMaximumTextBytes + 1U, '#');
        const auto res = ParseInputBindingProfile(huge_text);
        Check(!res && res.error().code == InputBindingErrorCode::LimitExceeded,
            "oversized profile text rejected");
    }
    {
        // Creates a conflict with default MoveBack.primary (key:S).
        const auto conflict = ParseInputBindingProfile("move_forward.primary=key:S\n");
        Check(!conflict && conflict.error().code == InputBindingErrorCode::BindingConflict,
            "parsed profile with binding conflict rejected");
    }

    // Parser rejects DEL (0x7F), including inside comment lines.
    {
        const auto del_comment = ParseInputBindingProfile("# comment\x7f\n");
        Check(!del_comment &&
                  del_comment.error().code == InputBindingErrorCode::NonAsciiInput,
            "DEL (0x7F) byte in comment is rejected");
    }

    // Serializer rejects an invalid binding or manually introduced conflict.
    {
        InputBindingProfile bad = DefaultInputBindingProfile();
        bad.actions[0].primary =
            NeutralControlBinding{.device = NeutralControlDevice::Keyboard, .code = 9999U};
        const auto res = SerializeInputBindingProfile(bad);
        Check(!res && res.error().code == InputBindingErrorCode::InvalidControl,
            "serializer rejects invalid control code");
    }
    {
        InputBindingProfile conflicted = DefaultInputBindingProfile();
        conflicted.actions[0].primary = conflicted.actions[1].primary;
        const auto res = SerializeInputBindingProfile(conflicted);
        Check(!res && res.error().code == InputBindingErrorCode::BindingConflict,
            "serializer rejects manually conflicted profile");
        const auto valid = ValidateInputBindingProfile(conflicted);
        Check(!valid && valid.error().code == InputBindingErrorCode::BindingConflict,
            "ValidateInputBindingProfile rejects conflicted profile");
    }
    Check(ValidateInputBindingProfile(DefaultInputBindingProfile()).has_value(),
        "ValidateInputBindingProfile accepts default profile");
    Check(InputBindingErrorCodeName(InputBindingErrorCode::UnsafePath) == "unsafe-path" &&
              InputBindingErrorCodeName(InputBindingErrorCode::IoError) == "io-error",
        "file I/O error code names are stable");
}

void TestExtendedActionsKeysAndLegacyProfiles()
{
    static_assert(static_cast<unsigned>(LogicalInputAction::PauseQuit) == 12U);
    static_assert(static_cast<unsigned>(LogicalInputAction::Jump) == 13U);
    static_assert(static_cast<unsigned>(NeutralKeyCode::Key2) == 27U);
    constexpr std::array actions{
        LogicalInputAction::Jump, LogicalInputAction::Sprint, LogicalInputAction::Crouch,
        LogicalInputAction::Reload, LogicalInputAction::ToggleCover,
        LogicalInputAction::ThrowProjectile, LogicalInputAction::ToggleMouseLook,
        LogicalInputAction::SelectPrimary, LogicalInputAction::SelectSidearm,
    };
    constexpr std::array keys{
        NeutralKeyCode::Space, NeutralKeyCode::LeftShift, NeutralKeyCode::LeftCtrl,
        NeutralKeyCode::R, NeutralKeyCode::C, NeutralKeyCode::G, NeutralKeyCode::M,
        NeutralKeyCode::Key1, NeutralKeyCode::Key2,
    };
    constexpr std::array<std::string_view, 9U> names{
        "jump", "sprint", "crouch", "reload", "toggle_cover", "throw_projectile",
        "toggle_mouse_look", "select_primary", "select_sidearm",
    };
    const auto defaults = DefaultInputBindingProfile();
    Check(kLogicalInputActionCount == 22U, "extended profile has 22 stable actions");
    for (std::size_t i = 0U; i < actions.size(); ++i)
    {
        const auto& pair = defaults.actions[static_cast<std::size_t>(actions[i])];
        Check(pair.primary == NeutralControlBinding::Key(keys[i]) &&
                  !pair.secondary.IsBound() && LogicalInputActionName(actions[i]) == names[i],
            "each new gameplay action has its expected name and default key");

        // An old custom key takes precedence over a newly introduced default.
        auto legacy_profile = defaults;
        const auto rebound = RebindAction(legacy_profile, LogicalInputAction::MoveForward,
            BindingSlot::Primary, pair.primary, RebindConflictPolicy::ClearConflictingSlot);
        const auto text = SerializeInputBindingProfile(legacy_profile);
        Check(rebound && text.has_value(), "legacy profile fixture serializes");
        if (!text)
            continue;
        const auto new_actions = text->find("jump.primary=");
        Check(new_actions != std::string::npos, "new bindings follow the legacy schema");
        if (new_actions == std::string::npos)
            continue;
        const auto loaded = ParseInputBindingProfile(std::string_view(*text).substr(0U, new_actions));
        Check(loaded && loaded->actions[0U].primary == pair.primary &&
                  !loaded->actions[static_cast<std::size_t>(actions[i])].primary.IsBound(),
            "a full legacy document preserves an old custom binding and clears the new default");
        if (loaded)
        {
            auto expected = defaults;
            expected.actions[0U].primary = pair.primary;
            expected.actions[static_cast<std::size_t>(actions[i])].primary =
                NeutralControlBinding::Unbound();
            Check(*loaded == expected, "legacy migration changes only the colliding new default");
        }
    }

    const auto partial = ParseInputBindingProfile("move_forward.primary=key:Space\n");
    Check(partial && partial->actions[0U].primary == NeutralControlBinding::Key(NeutralKeyCode::Space) &&
              !partial->actions[static_cast<std::size_t>(LogicalInputAction::Jump)].primary.IsBound(),
        "legacy partial overrides also retain their original controls");
    const auto empty = ParseInputBindingProfile("");
    Check(empty && *empty == defaults, "empty legacy document gets all current defaults");
    for (const std::string_view invalid : {
             "move_forward.primary=key:Space\njump.primary=key:Space\n",
             "move_forward.primary=key:Space\nsprint.secondary=none\n",
             "move_forward.primary=key:Space\nmove_back.primary=key:Space\n",
             "jump.primary=key:R\n",
             "reload.primary=mouse:X1\njump.primary=mouse:X1\n"})
    {
        const auto rejected = ParseInputBindingProfile(invalid);
        Check(!rejected && rejected.error().code == InputBindingErrorCode::BindingConflict,
            "explicit new bindings and legacy internal conflicts remain rejected");
    }

    constexpr std::array<std::string_view, 24U> tokens{
        "B", "C", "G", "H", "I", "J", "K", "L", "M", "N", "O", "P", "T", "U",
        "X", "Y", "Z", "Key3", "Key4", "Key5", "Key6", "Key7", "Key8", "Key9",
    };
    for (std::size_t i = 0U; i < tokens.size(); ++i)
    {
        InputBindingProfile profile{};
        const auto key = static_cast<NeutralKeyCode>(
            static_cast<std::uint16_t>(NeutralKeyCode::B) + static_cast<std::uint16_t>(i));
        profile.actions[0U].primary = NeutralControlBinding::Key(key);
        const auto text = SerializeInputBindingProfile(profile);
        Check(text && text->find("move_forward.primary=key:" + std::string(tokens[i]) + "\n") == 0U,
            "every appended key serializes with its stable token");
        if (text)
        {
            const auto loaded = ParseInputBindingProfile(*text);
            Check(loaded && *loaded == profile, "every appended key round-trips identically");
        }
    }
}

void TestFilePersistenceRoundTripAndSecurity()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path work_dir =
        std::filesystem::temp_directory_path() /
        ("omega_input_bindings_io_test_" + std::to_string(stamp));
    std::error_code ec;
    std::filesystem::remove_all(work_dir, ec);
    std::filesystem::create_directories(work_dir, ec);
    Check(!ec, "created temporary input bindings test directory");
    if (ec)
        return;

    const std::filesystem::path profile_path = work_dir / "canary_secret_bindings.cfg";

    // 1. Valid save + load round-trip and atomic overwrite.
    InputBindingProfile custom = DefaultInputBindingProfile();
    Check(RebindAction(custom, LogicalInputAction::PrimaryFire, BindingSlot::Primary,
              NeutralControlBinding::Mouse(NeutralMouseButton::Middle))
              .has_value(),
        "rebind PrimaryFire for file round-trip");
    Check(RebindAction(custom, LogicalInputAction::Confirm, BindingSlot::Secondary,
              NeutralControlBinding::Gamepad(NeutralGamepadButton::West))
              .has_value(),
        "rebind Confirm secondary for file round-trip");

    Check(RebindAction(custom, LogicalInputAction::Jump, BindingSlot::Primary,
              NeutralControlBinding::Mouse(NeutralMouseButton::X1)).has_value() &&
              RebindAction(custom, LogicalInputAction::Reload, BindingSlot::Secondary,
                  NeutralControlBinding::Key(NeutralKeyCode::B)).has_value(),
        "new gameplay actions accept custom mouse and keyboard controls for persistence");

    const auto saved = SaveInputBindingProfileToFile(profile_path, custom);
    Check(saved.has_value(), "SaveInputBindingProfileToFile writes custom profile");
    const auto loaded = LoadInputBindingProfileFromFile(profile_path);
    Check(loaded.has_value() && *loaded == custom,
        "LoadInputBindingProfileFromFile round-trips custom profile identically");

    // Atomic overwrite leaves zero sibling temp files.
    Check(RebindAction(custom, LogicalInputAction::ToggleWireframe, BindingSlot::Secondary,
              NeutralControlBinding::Unbound())
              .has_value(),
        "rebind ToggleWireframe for atomic overwrite");
    const auto overwritten = SaveInputBindingProfileToFile(profile_path, custom);
    Check(overwritten.has_value(), "SaveInputBindingProfileToFile overwrites existing profile");
    const auto reloaded = LoadInputBindingProfileFromFile(profile_path);
    Check(reloaded.has_value() && *reloaded == custom,
        "reloaded overwritten profile matches updated bindings");
    std::size_t file_count = 0U;
    for (const auto& entry : std::filesystem::directory_iterator(work_dir, ec))
    {
        (void)entry;
        ++file_count;
    }
    Check(!ec && file_count == 1U, "atomic save leaves zero lingering temp files");

    // 2. Saving invalid/conflicted profile fails closed without touching filesystem.
    {
        InputBindingProfile conflicted = DefaultInputBindingProfile();
        conflicted.actions[0].primary = conflicted.actions[1].primary;
        const std::filesystem::path invalid_out = work_dir / "canary_should_not_exist.cfg";
        const auto res = SaveInputBindingProfileToFile(invalid_out, conflicted);
        Check(!res && res.error().code == InputBindingErrorCode::BindingConflict &&
                  res.error().message.find("canary_") == std::string::npos,
            "saving conflicted profile fails closed without echoing path");
        Check(!std::filesystem::exists(invalid_out, ec),
            "saving conflicted profile does not create output file");
    }

    // 3. Parent traversal (`..`) rejected on both Save and Load without leaking path.
    {
        const std::filesystem::path sub_dir = work_dir / "sub";
        std::filesystem::create_directory(sub_dir, ec);
        const std::filesystem::path dotdot_path = sub_dir / ".." / "canary_secret_bindings.cfg";
        const auto load_res = LoadInputBindingProfileFromFile(dotdot_path);
        Check(!load_res && load_res.error().code == InputBindingErrorCode::UnsafePath &&
                  load_res.error().message.find("canary_") == std::string::npos,
            "LoadInputBindingProfileFromFile rejects '..' traversal without path leak");

        const std::filesystem::path dotdot_out = sub_dir / ".." / "canary_dotdot_out.cfg";
        const auto save_res = SaveInputBindingProfileToFile(dotdot_out, custom);
        Check(!save_res && save_res.error().code == InputBindingErrorCode::UnsafePath &&
                  save_res.error().message.find("canary_") == std::string::npos,
            "SaveInputBindingProfileToFile rejects '..' traversal without path leak");
        Check(!std::filesystem::exists(work_dir / "canary_dotdot_out.cfg", ec),
            "rejected '..' save creates no file");
    }

    // 4. Directory path and missing file rejected fail-closed without path leak.
    {
        const auto dir_load = LoadInputBindingProfileFromFile(work_dir);
        Check(!dir_load && dir_load.error().code == InputBindingErrorCode::UnsafePath &&
                  dir_load.error().message.find("omega_input_bindings") == std::string::npos,
            "loading a directory fails with UnsafePath and no path echo");
        const auto dir_save = SaveInputBindingProfileToFile(work_dir, custom);
        Check(!dir_save && dir_save.error().code == InputBindingErrorCode::UnsafePath,
            "saving onto a directory fails with UnsafePath");

        const std::filesystem::path missing_path = work_dir / "canary_missing_file.cfg";
        const auto missing_load = LoadInputBindingProfileFromFile(missing_path);
        Check(!missing_load && missing_load.error().code == InputBindingErrorCode::IoError &&
                  missing_load.error().message.find("canary_") == std::string::npos,
            "loading missing file fails with IoError and no path echo");
    }

    // 5. Corrupt & oversized (>16 KiB) files rejected cleanly.
    {
        const std::filesystem::path corrupt_path = work_dir / "canary_corrupt.cfg";
        {
            std::ofstream out(corrupt_path, std::ios::binary | std::ios::trunc);
            out << "move_forward.primary=key:S\n"; // conflicts with MoveBack.primary
        }
        const auto conflict_load = LoadInputBindingProfileFromFile(corrupt_path);
        Check(!conflict_load &&
                  conflict_load.error().code == InputBindingErrorCode::BindingConflict &&
                  conflict_load.error().message.find("canary_") == std::string::npos,
            "loading conflicting profile file fails with BindingConflict");

        const std::filesystem::path malformed_path = work_dir / "canary_malformed.cfg";
        {
            std::ofstream out(malformed_path, std::ios::binary | std::ios::trunc);
            out << "not_valid_syntax\n";
        }
        const auto bad_load = LoadInputBindingProfileFromFile(malformed_path);
        Check(!bad_load && bad_load.error().code == InputBindingErrorCode::MalformedProfile &&
                  bad_load.error().message.find("canary_") == std::string::npos,
            "loading malformed profile file fails with MalformedProfile");

        Check(kInputProfileMaximumFileBytes == kInputProfileMaximumTextBytes &&
                  kInputProfileMaximumFileBytes == 8192U,
            "file load cap and text parse cap are unified at 8192 bytes");

        const std::filesystem::path exact_limit_path = work_dir / "canary_exact_8k.cfg";
        {
            std::string padded = *SerializeInputBindingProfile(custom);
            const std::string comment_line = "# padding comment line for exact 8 KiB boundary\n";
            while (padded.size() + comment_line.size() <= kInputProfileMaximumFileBytes)
                padded += comment_line;
            if (padded.size() + 2U <= kInputProfileMaximumFileBytes)
            {
                const std::size_t rem = kInputProfileMaximumFileBytes - padded.size();
                padded.push_back('#');
                padded.append(rem - 2U, ' ');
                padded.push_back('\n');
            }
            Check(padded.size() == kInputProfileMaximumFileBytes,
                "constructed exact 8192-byte valid profile file");
            std::ofstream out(exact_limit_path, std::ios::binary | std::ios::trunc);
            out.write(padded.data(), static_cast<std::streamsize>(padded.size()));
        }
        const auto exact_load = LoadInputBindingProfileFromFile(exact_limit_path);
        Check(exact_load.has_value() && *exact_load == custom,
            "loading exact 8 KiB profile file succeeds");

        const std::filesystem::path oversized_path = work_dir / "canary_oversized.cfg";
        {
            std::ofstream out(oversized_path, std::ios::binary | std::ios::trunc);
            const std::string huge(kInputProfileMaximumFileBytes + 1U, '#');
            out.write(huge.data(), static_cast<std::streamsize>(huge.size()));
        }
        const auto huge_load = LoadInputBindingProfileFromFile(oversized_path);
        Check(!huge_load && huge_load.error().code == InputBindingErrorCode::LimitExceeded &&
                  huge_load.error().message.find("canary_") == std::string::npos,
            "loading >8 KiB file fails with LimitExceeded and no path echo");
    }

    // 6. Ancestor directory symlink/junction rejected on both Load and Save.
    {
        const std::filesystem::path real_target = work_dir / "real_link_target";
        const std::filesystem::path link_dir = work_dir / "link_ancestor";
        std::filesystem::create_directory(real_target, ec);
        const auto seeded = SaveInputBindingProfileToFile(real_target / "seeded.cfg", custom);
        Check(seeded.has_value(), "seeded valid profile inside link target");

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
            const auto link_load =
                LoadInputBindingProfileFromFile(link_dir / "seeded.cfg");
            Check(!link_load && link_load.error().code == InputBindingErrorCode::UnsafePath,
                "LoadInputBindingProfileFromFile rejects ancestor junction/symlink");

            const auto link_save =
                SaveInputBindingProfileToFile(link_dir / "canary_via_link.cfg", custom);
            Check(!link_save && link_save.error().code == InputBindingErrorCode::UnsafePath,
                "SaveInputBindingProfileToFile rejects ancestor junction/symlink");
            Check(!std::filesystem::exists(real_target / "canary_via_link.cfg", ec),
                "SaveInputBindingProfileToFile did not write through junction/symlink");

#if defined(_WIN32)
            const std::string rm_cmd = "cmd /c rmdir \"" + link_dir.string() + "\" >nul 2>&1";
            (void)std::system(rm_cmd.c_str());
#else
            std::filesystem::remove(link_dir, ec);
#endif
        }
    }

    std::filesystem::remove_all(work_dir, ec);
}
} // namespace

int main()
{
    TestDefaultProfileAndNames();
    TestRebindConflictPoliciesAndReset();
    TestSerializeAndParseRoundTripAndErrors();
    TestExtendedActionsKeysAndLegacyProfiles();
    TestFilePersistenceRoundTripAndSecurity();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " input binding test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_input_bindings_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
