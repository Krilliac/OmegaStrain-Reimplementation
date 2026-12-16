#include "omega/runtime/input_bindings.h"

#include <cstdlib>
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
using omega::runtime::kInputProfileMaximumLineBytes;
using omega::runtime::kInputProfileMaximumTextBytes;
using omega::runtime::kLogicalInputActionCount;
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
using omega::runtime::SerializeInputBindingProfile;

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
    profile.actions[0].primary = NeutralControlBinding::Key(NeutralKeyCode::Space);
    profile.actions[1].secondary = NeutralControlBinding::Key(NeutralKeyCode::Space);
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
    }
}
} // namespace

int main()
{
    TestDefaultProfileAndNames();
    TestRebindConflictPoliciesAndReset();
    TestSerializeAndParseRoundTripAndErrors();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " input binding test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_input_bindings_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
