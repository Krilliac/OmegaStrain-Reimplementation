#include "omega/runtime/input_bindings.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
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
[[nodiscard]] InputBindingError MakeError(
    const InputBindingErrorCode code, const std::string_view message) noexcept
{
    try
    {
        return InputBindingError{
            .code = code,
            .message = std::string(message),
        };
    }
    catch (...)
    {
        return InputBindingError{
            .code = code,
            .message = {},
        };
    }
}

[[nodiscard]] bool IsValidAction(const LogicalInputAction action) noexcept
{
    return static_cast<std::size_t>(action) < kLogicalInputActionCount;
}

[[nodiscard]] bool IsValidSlot(const BindingSlot slot) noexcept
{
    return slot == BindingSlot::Primary || slot == BindingSlot::Secondary;
}

[[nodiscard]] bool IsValidPolicy(const RebindConflictPolicy policy) noexcept
{
    switch (policy)
    {
    case RebindConflictPolicy::RejectOnConflict:
    case RebindConflictPolicy::ClearConflictingSlot:
    case RebindConflictPolicy::SwapWithConflictingSlot:
        return true;
    }
    return false;
}

[[nodiscard]] NeutralControlBinding& SlotRef(
    InputBindingProfile& profile, const LogicalInputAction action, const BindingSlot slot) noexcept
{
    ActionBindingPair& pair = profile.actions[static_cast<std::size_t>(action)];
    return slot == BindingSlot::Primary ? pair.primary : pair.secondary;
}

[[nodiscard]] const NeutralControlBinding& SlotRef(const InputBindingProfile& profile,
    const LogicalInputAction action, const BindingSlot slot) noexcept
{
    const ActionBindingPair& pair = profile.actions[static_cast<std::size_t>(action)];
    return slot == BindingSlot::Primary ? pair.primary : pair.secondary;
}

struct KeyToken final
{
    NeutralKeyCode code;
    std::string_view name;
};

constexpr std::array<KeyToken, 84U> kKeyTokens{{
    {NeutralKeyCode::W, "W"},
    {NeutralKeyCode::A, "A"},
    {NeutralKeyCode::S, "S"},
    {NeutralKeyCode::D, "D"},
    {NeutralKeyCode::Q, "Q"},
    {NeutralKeyCode::E, "E"},
    {NeutralKeyCode::R, "R"},
    {NeutralKeyCode::F, "F"},
    {NeutralKeyCode::V, "V"},
    {NeutralKeyCode::Up, "Up"},
    {NeutralKeyCode::Down, "Down"},
    {NeutralKeyCode::Left, "Left"},
    {NeutralKeyCode::Right, "Right"},
    {NeutralKeyCode::Space, "Space"},
    {NeutralKeyCode::Enter, "Enter"},
    {NeutralKeyCode::Escape, "Escape"},
    {NeutralKeyCode::Backspace, "Backspace"},
    {NeutralKeyCode::Tab, "Tab"},
    {NeutralKeyCode::LeftShift, "LeftShift"},
    {NeutralKeyCode::LeftCtrl, "LeftCtrl"},
    {NeutralKeyCode::BracketLeft, "BracketLeft"},
    {NeutralKeyCode::BracketRight, "BracketRight"},
    {NeutralKeyCode::PageUp, "PageUp"},
    {NeutralKeyCode::PageDown, "PageDown"},
    {NeutralKeyCode::Key0, "Key0"},
    {NeutralKeyCode::Key1, "Key1"},
    {NeutralKeyCode::Key2, "Key2"},
    {NeutralKeyCode::B, "B"},
    {NeutralKeyCode::C, "C"},
    {NeutralKeyCode::G, "G"},
    {NeutralKeyCode::H, "H"},
    {NeutralKeyCode::I, "I"},
    {NeutralKeyCode::J, "J"},
    {NeutralKeyCode::K, "K"},
    {NeutralKeyCode::L, "L"},
    {NeutralKeyCode::M, "M"},
    {NeutralKeyCode::N, "N"},
    {NeutralKeyCode::O, "O"},
    {NeutralKeyCode::P, "P"},
    {NeutralKeyCode::T, "T"},
    {NeutralKeyCode::U, "U"},
    {NeutralKeyCode::X, "X"},
    {NeutralKeyCode::Y, "Y"},
    {NeutralKeyCode::Z, "Z"},
    {NeutralKeyCode::Key3, "Key3"},
    {NeutralKeyCode::Key4, "Key4"},
    {NeutralKeyCode::Key5, "Key5"},
    {NeutralKeyCode::Key6, "Key6"},
    {NeutralKeyCode::Key7, "Key7"},
    {NeutralKeyCode::Key8, "Key8"},
    {NeutralKeyCode::Key9, "Key9"},
    {NeutralKeyCode::RightShift, "RightShift"},
    {NeutralKeyCode::RightCtrl, "RightCtrl"},
    {NeutralKeyCode::LeftAlt, "LeftAlt"},
    {NeutralKeyCode::RightAlt, "RightAlt"},
    {NeutralKeyCode::Home, "Home"},
    {NeutralKeyCode::End, "End"},
    {NeutralKeyCode::Insert, "Insert"},
    {NeutralKeyCode::Delete, "Delete"},
    {NeutralKeyCode::Minus, "Minus"},
    {NeutralKeyCode::Equals, "Equals"},
    {NeutralKeyCode::Comma, "Comma"},
    {NeutralKeyCode::Period, "Period"},
    {NeutralKeyCode::Slash, "Slash"},
    {NeutralKeyCode::Semicolon, "Semicolon"},
    {NeutralKeyCode::Apostrophe, "Apostrophe"},
    {NeutralKeyCode::Backslash, "Backslash"},
    {NeutralKeyCode::Grave, "Grave"},
    {NeutralKeyCode::CapsLock, "CapsLock"},
    {NeutralKeyCode::Kp0, "Kp0"},
    {NeutralKeyCode::Kp1, "Kp1"},
    {NeutralKeyCode::Kp2, "Kp2"},
    {NeutralKeyCode::Kp3, "Kp3"},
    {NeutralKeyCode::Kp4, "Kp4"},
    {NeutralKeyCode::Kp5, "Kp5"},
    {NeutralKeyCode::Kp6, "Kp6"},
    {NeutralKeyCode::Kp7, "Kp7"},
    {NeutralKeyCode::Kp8, "Kp8"},
    {NeutralKeyCode::Kp9, "Kp9"},
    {NeutralKeyCode::KpPeriod, "KpPeriod"},
    {NeutralKeyCode::KpPlus, "KpPlus"},
    {NeutralKeyCode::KpMinus, "KpMinus"},
    {NeutralKeyCode::KpMultiply, "KpMultiply"},
    {NeutralKeyCode::KpDivide, "KpDivide"},
}};

struct MouseToken final
{
    NeutralMouseButton code;
    std::string_view name;
};

constexpr std::array<MouseToken, 5U> kMouseTokens{{
    {NeutralMouseButton::Left, "Left"},
    {NeutralMouseButton::Right, "Right"},
    {NeutralMouseButton::Middle, "Middle"},
    {NeutralMouseButton::X1, "X1"},
    {NeutralMouseButton::X2, "X2"},
}};

struct GamepadToken final
{
    NeutralGamepadButton code;
    std::string_view name;
};

constexpr std::array<GamepadToken, 16U> kGamepadTokens{{
    {NeutralGamepadButton::South, "South"},
    {NeutralGamepadButton::East, "East"},
    {NeutralGamepadButton::West, "West"},
    {NeutralGamepadButton::North, "North"},
    {NeutralGamepadButton::LeftShoulder, "LeftShoulder"},
    {NeutralGamepadButton::RightShoulder, "RightShoulder"},
    {NeutralGamepadButton::LeftTrigger, "LeftTrigger"},
    {NeutralGamepadButton::RightTrigger, "RightTrigger"},
    {NeutralGamepadButton::Back, "Back"},
    {NeutralGamepadButton::Start, "Start"},
    {NeutralGamepadButton::DpadUp, "DpadUp"},
    {NeutralGamepadButton::DpadDown, "DpadDown"},
    {NeutralGamepadButton::DpadLeft, "DpadLeft"},
    {NeutralGamepadButton::DpadRight, "DpadRight"},
    {NeutralGamepadButton::LeftStick, "LeftStick"},
    {NeutralGamepadButton::RightStick, "RightStick"},
}};

[[nodiscard]] std::optional<std::string_view> KeyTokenName(const std::uint16_t code) noexcept
{
    for (const KeyToken& entry : kKeyTokens)
    {
        if (static_cast<std::uint16_t>(entry.code) == code)
            return entry.name;
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<std::string_view> MouseTokenName(const std::uint16_t code) noexcept
{
    for (const MouseToken& entry : kMouseTokens)
    {
        if (static_cast<std::uint16_t>(entry.code) == code)
            return entry.name;
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<std::string_view> GamepadTokenName(const std::uint16_t code) noexcept
{
    for (const GamepadToken& entry : kGamepadTokens)
    {
        if (static_cast<std::uint16_t>(entry.code) == code)
            return entry.name;
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<LogicalInputAction> ParseActionName(const std::string_view name) noexcept
{
    for (std::size_t index = 0U; index < kLogicalInputActionCount; ++index)
    {
        const auto action = static_cast<LogicalInputAction>(index);
        if (LogicalInputActionName(action) == name)
            return action;
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<NeutralControlBinding> ParseControlToken(
    const std::string_view token) noexcept
{
    if (token == "none")
        return NeutralControlBinding::Unbound();

    const std::size_t colon = token.find(':');
    if (colon == std::string_view::npos || colon == 0U || colon + 1U >= token.size())
        return std::nullopt;

    const std::string_view prefix = token.substr(0U, colon);
    const std::string_view name = token.substr(colon + 1U);

    if (prefix == "key")
    {
        for (const KeyToken& entry : kKeyTokens)
        {
            if (entry.name == name)
                return NeutralControlBinding::Key(entry.code);
        }
        return std::nullopt;
    }
    if (prefix == "mouse")
    {
        for (const MouseToken& entry : kMouseTokens)
        {
            if (entry.name == name)
                return NeutralControlBinding::Mouse(entry.code);
        }
        return std::nullopt;
    }
    if (prefix == "pad")
    {
        for (const GamepadToken& entry : kGamepadTokens)
        {
            if (entry.name == name)
                return NeutralControlBinding::Gamepad(entry.code);
        }
        return std::nullopt;
    }
    return std::nullopt;
}

[[nodiscard]] std::expected<std::string, InputBindingError> FormatControlToken(
    const NeutralControlBinding binding)
{
    if (!IsValidControlBinding(binding))
    {
        return std::unexpected(
            MakeError(InputBindingErrorCode::InvalidControl, "control binding is invalid"));
    }
    if (!binding.IsBound())
        return std::string("none");
    if (binding.device == NeutralControlDevice::Keyboard)
    {
        const auto name = KeyTokenName(binding.code);
        if (!name)
            return std::unexpected(MakeError(InputBindingErrorCode::InvalidControl, "key code"));
        return "key:" + std::string(*name);
    }
    if (binding.device == NeutralControlDevice::MouseButton)
    {
        const auto name = MouseTokenName(binding.code);
        if (!name)
            return std::unexpected(MakeError(InputBindingErrorCode::InvalidControl, "mouse code"));
        return "mouse:" + std::string(*name);
    }
    if (binding.device == NeutralControlDevice::GamepadButton)
    {
        const auto name = GamepadTokenName(binding.code);
        if (!name)
            return std::unexpected(MakeError(InputBindingErrorCode::InvalidControl, "pad code"));
        return "pad:" + std::string(*name);
    }
    return std::unexpected(
        MakeError(InputBindingErrorCode::InvalidControl, "unknown control device"));
}

enum class TuningKey : std::uint8_t
{
    GamepadDeadzonePercent = 0U,
    GamepadLookSensitivityPercent,
    GamepadInvertY,
    GamepadSwapSticks,
    MouseSensitivityPercent,
    MouseInvertY,
};

constexpr std::size_t kTuningKeyCount = 6U;

struct TuningKeyToken final
{
    TuningKey key;
    std::string_view name;
};

constexpr std::array<TuningKeyToken, kTuningKeyCount> kTuningKeyTokens{{
    {TuningKey::GamepadDeadzonePercent, "gamepad.deadzone_percent"},
    {TuningKey::GamepadLookSensitivityPercent, "gamepad.look_sensitivity_percent"},
    {TuningKey::GamepadInvertY, "gamepad.invert_y"},
    {TuningKey::GamepadSwapSticks, "gamepad.swap_sticks"},
    {TuningKey::MouseSensitivityPercent, "mouse.sensitivity_percent"},
    {TuningKey::MouseInvertY, "mouse.invert_y"},
}};

[[nodiscard]] std::optional<TuningKey> ParseTuningKey(const std::string_view key) noexcept
{
    for (const TuningKeyToken& entry : kTuningKeyTokens)
    {
        if (entry.name == key)
            return entry.key;
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<std::uint16_t> ParseBoundedPercent(const std::string_view value,
    const std::uint16_t min_value, const std::uint16_t max_value) noexcept
{
    if (value.empty())
        return std::nullopt;
    if (value.front() == '0' && value.size() > 1U)
        return std::nullopt;
    std::uint32_t parsed = 0U;
    for (const char ch : value)
    {
        if (ch < '0' || ch > '9')
            return std::nullopt;
        const std::uint32_t digit = static_cast<std::uint32_t>(ch - '0');
        parsed = parsed * 10U + digit;
        if (parsed > static_cast<std::uint32_t>(max_value))
            return std::nullopt;
    }
    if (parsed < min_value || parsed > max_value)
        return std::nullopt;
    return static_cast<std::uint16_t>(parsed);
}

[[nodiscard]] std::optional<bool> ParseStrictBool(const std::string_view value) noexcept
{
    if (value == "true")
        return true;
    if (value == "false")
        return false;
    return std::nullopt;
}

[[nodiscard]] bool IsValidTuningProfile(const InputTuningProfile& tuning) noexcept
{
    static_assert(kMinGamepadDeadzonePercent == 0U);
    return tuning.gamepad_deadzone_percent <= kMaxGamepadDeadzonePercent &&
           tuning.gamepad_look_sensitivity_percent >= kMinSensitivityPercent &&
           tuning.gamepad_look_sensitivity_percent <= kMaxSensitivityPercent &&
           tuning.mouse_sensitivity_percent >= kMinSensitivityPercent &&
           tuning.mouse_sensitivity_percent <= kMaxSensitivityPercent;
}
} // namespace

std::string_view LogicalInputActionName(const LogicalInputAction action) noexcept
{
    switch (action)
    {
    case LogicalInputAction::MoveForward:
        return "move_forward";
    case LogicalInputAction::MoveBack:
        return "move_back";
    case LogicalInputAction::MoveLeft:
        return "move_left";
    case LogicalInputAction::MoveRight:
        return "move_right";
    case LogicalInputAction::PrimaryFire:
        return "primary_fire";
    case LogicalInputAction::SecondaryTarget:
        return "secondary_target";
    case LogicalInputAction::CancelBack:
        return "cancel_back";
    case LogicalInputAction::Confirm:
        return "confirm";
    case LogicalInputAction::ToggleCamera:
        return "toggle_camera";
    case LogicalInputAction::NextPage:
        return "next_page";
    case LogicalInputAction::PrevPage:
        return "prev_page";
    case LogicalInputAction::ToggleWireframe:
        return "toggle_wireframe";
    case LogicalInputAction::PauseQuit:
        return "pause_quit";
    case LogicalInputAction::Jump:
        return "jump";
    case LogicalInputAction::Sprint:
        return "sprint";
    case LogicalInputAction::Crouch:
        return "crouch";
    case LogicalInputAction::Reload:
        return "reload";
    case LogicalInputAction::ToggleCover:
        return "toggle_cover";
    case LogicalInputAction::ThrowProjectile:
        return "throw_projectile";
    case LogicalInputAction::ToggleMouseLook:
        return "toggle_mouse_look";
    case LogicalInputAction::SelectPrimary:
        return "select_primary";
    case LogicalInputAction::SelectSidearm:
        return "select_sidearm";
    }
    return "unknown";
}

std::string_view InputBindingErrorCodeName(const InputBindingErrorCode code) noexcept
{
    switch (code)
    {
    case InputBindingErrorCode::InvalidAction:
        return "invalid-action";
    case InputBindingErrorCode::InvalidSlot:
        return "invalid-slot";
    case InputBindingErrorCode::InvalidControl:
        return "invalid-control";
    case InputBindingErrorCode::InvalidPolicy:
        return "invalid-policy";
    case InputBindingErrorCode::BindingConflict:
        return "binding-conflict";
    case InputBindingErrorCode::LimitExceeded:
        return "limit-exceeded";
    case InputBindingErrorCode::MalformedProfile:
        return "malformed-profile";
    case InputBindingErrorCode::UnknownKey:
        return "unknown-key";
    case InputBindingErrorCode::DuplicateKey:
        return "duplicate-key";
    case InputBindingErrorCode::InvalidToken:
        return "invalid-token";
    case InputBindingErrorCode::NonAsciiInput:
        return "non-ascii-input";
    case InputBindingErrorCode::UnsafePath:
        return "unsafe-path";
    case InputBindingErrorCode::IoError:
        return "io-error";
    case InputBindingErrorCode::InvalidSetting:
        return "invalid-setting";
    }
    return "unknown";
}

bool IsValidControlBinding(const NeutralControlBinding binding) noexcept
{
    switch (binding.device)
    {
    case NeutralControlDevice::Unbound:
        return binding.code == 0U;
    case NeutralControlDevice::Keyboard:
        return KeyTokenName(binding.code).has_value();
    case NeutralControlDevice::MouseButton:
        return MouseTokenName(binding.code).has_value();
    case NeutralControlDevice::GamepadButton:
        return GamepadTokenName(binding.code).has_value();
    }
    return false;
}

InputBindingProfile DefaultInputBindingProfile() noexcept
{
    InputBindingProfile profile{};
    auto set = [&](const LogicalInputAction action, const NeutralControlBinding primary,
                   const NeutralControlBinding secondary) {
        profile.actions[static_cast<std::size_t>(action)] = ActionBindingPair{
            .primary = primary,
            .secondary = secondary,
        };
    };

    set(LogicalInputAction::MoveForward, NeutralControlBinding::Key(NeutralKeyCode::W),
        NeutralControlBinding::Key(NeutralKeyCode::Up));
    set(LogicalInputAction::MoveBack, NeutralControlBinding::Key(NeutralKeyCode::S),
        NeutralControlBinding::Key(NeutralKeyCode::Down));
    set(LogicalInputAction::MoveLeft, NeutralControlBinding::Key(NeutralKeyCode::A),
        NeutralControlBinding::Key(NeutralKeyCode::Left));
    set(LogicalInputAction::MoveRight, NeutralControlBinding::Key(NeutralKeyCode::D),
        NeutralControlBinding::Key(NeutralKeyCode::Right));
    set(LogicalInputAction::PrimaryFire, NeutralControlBinding::Mouse(NeutralMouseButton::Left),
        NeutralControlBinding::Gamepad(NeutralGamepadButton::RightTrigger));
    set(LogicalInputAction::SecondaryTarget,
        NeutralControlBinding::Mouse(NeutralMouseButton::Right),
        NeutralControlBinding::Gamepad(NeutralGamepadButton::LeftTrigger));
    set(LogicalInputAction::CancelBack, NeutralControlBinding::Key(NeutralKeyCode::Backspace),
        NeutralControlBinding::Gamepad(NeutralGamepadButton::East));
    set(LogicalInputAction::Confirm, NeutralControlBinding::Key(NeutralKeyCode::Enter),
        NeutralControlBinding::Gamepad(NeutralGamepadButton::South));
    set(LogicalInputAction::ToggleCamera, NeutralControlBinding::Key(NeutralKeyCode::Tab),
        NeutralControlBinding::Gamepad(NeutralGamepadButton::North));
    set(LogicalInputAction::NextPage, NeutralControlBinding::Key(NeutralKeyCode::BracketRight),
        NeutralControlBinding::Key(NeutralKeyCode::PageDown));
    set(LogicalInputAction::PrevPage, NeutralControlBinding::Key(NeutralKeyCode::BracketLeft),
        NeutralControlBinding::Key(NeutralKeyCode::PageUp));
    set(LogicalInputAction::ToggleWireframe, NeutralControlBinding::Key(NeutralKeyCode::V),
        NeutralControlBinding::Gamepad(NeutralGamepadButton::Back));
    set(LogicalInputAction::PauseQuit, NeutralControlBinding::Key(NeutralKeyCode::Escape),
        NeutralControlBinding::Gamepad(NeutralGamepadButton::Start));
    set(LogicalInputAction::Jump, NeutralControlBinding::Key(NeutralKeyCode::Space),
        NeutralControlBinding::Unbound());
    set(LogicalInputAction::Sprint, NeutralControlBinding::Key(NeutralKeyCode::LeftShift),
        NeutralControlBinding::Unbound());
    set(LogicalInputAction::Crouch, NeutralControlBinding::Key(NeutralKeyCode::LeftCtrl),
        NeutralControlBinding::Unbound());
    set(LogicalInputAction::Reload, NeutralControlBinding::Key(NeutralKeyCode::R),
        NeutralControlBinding::Unbound());
    set(LogicalInputAction::ToggleCover, NeutralControlBinding::Key(NeutralKeyCode::C),
        NeutralControlBinding::Unbound());
    set(LogicalInputAction::ThrowProjectile, NeutralControlBinding::Key(NeutralKeyCode::G),
        NeutralControlBinding::Unbound());
    set(LogicalInputAction::ToggleMouseLook, NeutralControlBinding::Key(NeutralKeyCode::M),
        NeutralControlBinding::Unbound());
    set(LogicalInputAction::SelectPrimary, NeutralControlBinding::Key(NeutralKeyCode::Key1),
        NeutralControlBinding::Unbound());
    set(LogicalInputAction::SelectSidearm, NeutralControlBinding::Key(NeutralKeyCode::Key2),
        NeutralControlBinding::Unbound());
    return profile;
}

void ResetToDefaults(InputBindingProfile& profile) noexcept
{
    profile = DefaultInputBindingProfile();
}

std::vector<InputBindingConflict> DetectConflicts(const InputBindingProfile& profile)
{
    std::vector<InputBindingConflict> conflicts;
    constexpr std::size_t kTotalSlots = kLogicalInputActionCount * 2U;
    for (std::size_t first = 0U; first < kTotalSlots; ++first)
    {
        const auto first_action = static_cast<LogicalInputAction>(first / 2U);
        const BindingSlot first_slot =
            (first % 2U) == 0U ? BindingSlot::Primary : BindingSlot::Secondary;
        const NeutralControlBinding& first_binding = SlotRef(profile, first_action, first_slot);
        if (!first_binding.IsBound())
            continue;

        for (std::size_t second = first + 1U; second < kTotalSlots; ++second)
        {
            const auto second_action = static_cast<LogicalInputAction>(second / 2U);
            const BindingSlot second_slot =
                (second % 2U) == 0U ? BindingSlot::Primary : BindingSlot::Secondary;
            const NeutralControlBinding& second_binding =
                SlotRef(profile, second_action, second_slot);
            if (!second_binding.IsBound())
                continue;
            if (first_binding == second_binding)
            {
                conflicts.push_back(InputBindingConflict{
                    .control = first_binding,
                    .first_action = first_action,
                    .first_slot = first_slot,
                    .second_action = second_action,
                    .second_slot = second_slot,
                });
            }
        }
    }
    return conflicts;
}

std::expected<void, InputBindingError> RebindAction(InputBindingProfile& profile,
    const LogicalInputAction action, const BindingSlot slot, const NeutralControlBinding binding,
    const RebindConflictPolicy policy) noexcept
{
    if (!IsValidAction(action))
        return std::unexpected(MakeError(InputBindingErrorCode::InvalidAction, "invalid action"));
    if (!IsValidSlot(slot))
        return std::unexpected(MakeError(InputBindingErrorCode::InvalidSlot, "invalid slot"));
    if (!IsValidControlBinding(binding))
        return std::unexpected(MakeError(InputBindingErrorCode::InvalidControl, "invalid control"));
    if (!IsValidPolicy(policy))
        return std::unexpected(MakeError(InputBindingErrorCode::InvalidPolicy, "invalid policy"));

    NeutralControlBinding& target = SlotRef(profile, action, slot);
    if (!binding.IsBound() || target == binding)
    {
        target = binding;
        return {};
    }

    // Locate any existing slot holding the same physical control.
    std::optional<std::pair<LogicalInputAction, BindingSlot>> conflict;
    for (std::size_t index = 0U; index < kLogicalInputActionCount; ++index)
    {
        const auto other_action = static_cast<LogicalInputAction>(index);
        for (const BindingSlot other_slot : {BindingSlot::Primary, BindingSlot::Secondary})
        {
            if (other_action == action && other_slot == slot)
                continue;
            if (SlotRef(profile, other_action, other_slot) == binding)
            {
                conflict = {other_action, other_slot};
                break;
            }
        }
        if (conflict)
            break;
    }

    if (conflict)
    {
        if (policy == RebindConflictPolicy::RejectOnConflict)
        {
            return std::unexpected(MakeError(InputBindingErrorCode::BindingConflict,
                "physical control is already bound to another slot"));
        }
        NeutralControlBinding& other = SlotRef(profile, conflict->first, conflict->second);
        if (policy == RebindConflictPolicy::ClearConflictingSlot)
        {
            other = NeutralControlBinding::Unbound();
            target = binding;
            return {};
        }
        if (policy == RebindConflictPolicy::SwapWithConflictingSlot)
        {
            const NeutralControlBinding previous = target;
            target = binding;
            other = previous;
            return {};
        }
    }

    target = binding;
    return {};
}

std::expected<std::string, InputBindingError> SerializeInputBindingProfile(
    const InputBindingProfile& profile) noexcept
{
    const auto valid = ValidateInputBindingProfile(profile);
    if (!valid)
        return std::unexpected(valid.error());

    try
    {
        std::string out;
        out.reserve(1024U);
        for (std::size_t index = 0U; index < kLogicalInputActionCount; ++index)
        {
            const auto action = static_cast<LogicalInputAction>(index);
            const std::string_view action_name = LogicalInputActionName(action);
            for (const BindingSlot slot : {BindingSlot::Primary, BindingSlot::Secondary})
            {
                const auto formatted = FormatControlToken(SlotRef(profile, action, slot));
                if (!formatted)
                    return std::unexpected(formatted.error());
                out.append(action_name);
                out.push_back('.');
                out.append(slot == BindingSlot::Primary ? "primary" : "secondary");
                out.push_back('=');
                out.append(*formatted);
                out.push_back('\n');
            }
        }
        const InputTuningProfile default_tuning{};
        if (profile.tuning.gamepad_deadzone_percent != default_tuning.gamepad_deadzone_percent)
        {
            out.append("gamepad.deadzone_percent=");
            out.append(std::to_string(profile.tuning.gamepad_deadzone_percent));
            out.push_back('\n');
        }
        if (profile.tuning.gamepad_look_sensitivity_percent !=
            default_tuning.gamepad_look_sensitivity_percent)
        {
            out.append("gamepad.look_sensitivity_percent=");
            out.append(std::to_string(profile.tuning.gamepad_look_sensitivity_percent));
            out.push_back('\n');
        }
        if (profile.tuning.gamepad_invert_y != default_tuning.gamepad_invert_y)
        {
            out.append("gamepad.invert_y=");
            out.append(profile.tuning.gamepad_invert_y ? "true" : "false");
            out.push_back('\n');
        }
        if (profile.tuning.gamepad_swap_sticks != default_tuning.gamepad_swap_sticks)
        {
            out.append("gamepad.swap_sticks=");
            out.append(profile.tuning.gamepad_swap_sticks ? "true" : "false");
            out.push_back('\n');
        }
        if (profile.tuning.mouse_sensitivity_percent != default_tuning.mouse_sensitivity_percent)
        {
            out.append("mouse.sensitivity_percent=");
            out.append(std::to_string(profile.tuning.mouse_sensitivity_percent));
            out.push_back('\n');
        }
        if (profile.tuning.mouse_invert_y != default_tuning.mouse_invert_y)
        {
            out.append("mouse.invert_y=");
            out.append(profile.tuning.mouse_invert_y ? "true" : "false");
            out.push_back('\n');
        }
        if (out.size() > kInputProfileMaximumTextBytes)
        {
            return std::unexpected(MakeError(InputBindingErrorCode::LimitExceeded,
                "serialized input profile exceeds maximum byte limit"));
        }
        return out;
    }
    catch (...)
    {
        return std::unexpected(MakeError(
            InputBindingErrorCode::LimitExceeded, "input profile serialization allocation failed"));
    }
}

std::expected<InputBindingProfile, InputBindingError> ParseInputBindingProfile(
    const std::string_view text) noexcept
{
    if (text.size() > kInputProfileMaximumTextBytes)
    {
        return std::unexpected(MakeError(
            InputBindingErrorCode::LimitExceeded, "input profile exceeds maximum byte limit"));
    }
    for (const char ch : text)
    {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte == 0U || byte >= 0x7FU || (byte < 0x20U && byte != '\n' && byte != '\r'))
        {
            return std::unexpected(MakeError(InputBindingErrorCode::NonAsciiInput,
                "input profile contains non-ASCII or control bytes"));
        }
    }

    InputBindingProfile profile = DefaultInputBindingProfile();
    std::array<bool, kLogicalInputActionCount * 2U> seen_keys{};
    std::array<bool, kTuningKeyCount> seen_tuning_keys{};

    std::size_t cursor = 0U;
    while (cursor < text.size())
    {
        const std::size_t newline = text.find('\n', cursor);
        std::string_view line = text.substr(
            cursor, newline == std::string_view::npos ? text.size() - cursor : newline - cursor);
        cursor = newline == std::string_view::npos ? text.size() : newline + 1U;

        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1U);
        if (line.size() > kInputProfileMaximumLineBytes)
        {
            return std::unexpected(MakeError(
                InputBindingErrorCode::LimitExceeded, "input profile line exceeds byte limit"));
        }
        if (line.empty() || line.front() == '#')
            continue;

        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos || eq == 0U || eq + 1U >= line.size())
        {
            return std::unexpected(MakeError(InputBindingErrorCode::MalformedProfile,
                "input profile line must have non-empty key=value syntax"));
        }
        const std::string_view key = line.substr(0U, eq);
        const std::string_view value = line.substr(eq + 1U);

        if (const auto tuning_key = ParseTuningKey(key))
        {
            const std::size_t tuning_index = static_cast<std::size_t>(*tuning_key);
            if (seen_tuning_keys[tuning_index])
            {
                return std::unexpected(MakeError(
                    InputBindingErrorCode::DuplicateKey, "input profile contains duplicate key"));
            }
            seen_tuning_keys[tuning_index] = true;

            switch (*tuning_key)
            {
            case TuningKey::GamepadDeadzonePercent:
            {
                const auto parsed = ParseBoundedPercent(
                    value, kMinGamepadDeadzonePercent, kMaxGamepadDeadzonePercent);
                if (!parsed)
                {
                    return std::unexpected(MakeError(InputBindingErrorCode::InvalidSetting,
                        "gamepad.deadzone_percent must be an integer in [0, 50]"));
                }
                profile.tuning.gamepad_deadzone_percent = *parsed;
                break;
            }
            case TuningKey::GamepadLookSensitivityPercent:
            {
                const auto parsed = ParseBoundedPercent(
                    value, kMinSensitivityPercent, kMaxSensitivityPercent);
                if (!parsed)
                {
                    return std::unexpected(MakeError(InputBindingErrorCode::InvalidSetting,
                        "gamepad.look_sensitivity_percent must be an integer in [25, 400]"));
                }
                profile.tuning.gamepad_look_sensitivity_percent = *parsed;
                break;
            }
            case TuningKey::GamepadInvertY:
            {
                const auto parsed = ParseStrictBool(value);
                if (!parsed)
                {
                    return std::unexpected(MakeError(InputBindingErrorCode::InvalidSetting,
                        "gamepad.invert_y must be 'true' or 'false'"));
                }
                profile.tuning.gamepad_invert_y = *parsed;
                break;
            }
            case TuningKey::GamepadSwapSticks:
            {
                const auto parsed = ParseStrictBool(value);
                if (!parsed)
                {
                    return std::unexpected(MakeError(InputBindingErrorCode::InvalidSetting,
                        "gamepad.swap_sticks must be 'true' or 'false'"));
                }
                profile.tuning.gamepad_swap_sticks = *parsed;
                break;
            }
            case TuningKey::MouseSensitivityPercent:
            {
                const auto parsed = ParseBoundedPercent(
                    value, kMinSensitivityPercent, kMaxSensitivityPercent);
                if (!parsed)
                {
                    return std::unexpected(MakeError(InputBindingErrorCode::InvalidSetting,
                        "mouse.sensitivity_percent must be an integer in [25, 400]"));
                }
                profile.tuning.mouse_sensitivity_percent = *parsed;
                break;
            }
            case TuningKey::MouseInvertY:
            {
                const auto parsed = ParseStrictBool(value);
                if (!parsed)
                {
                    return std::unexpected(MakeError(InputBindingErrorCode::InvalidSetting,
                        "mouse.invert_y must be 'true' or 'false'"));
                }
                profile.tuning.mouse_invert_y = *parsed;
                break;
            }
            }
            continue;
        }

        const std::size_t dot = key.find('.');
        if (dot == std::string_view::npos || dot == 0U || dot + 1U >= key.size())
        {
            return std::unexpected(
                MakeError(InputBindingErrorCode::UnknownKey, "input profile key is unknown"));
        }
        const auto action = ParseActionName(key.substr(0U, dot));
        if (!action)
        {
            return std::unexpected(
                MakeError(InputBindingErrorCode::UnknownKey, "input profile action is unknown"));
        }
        const std::string_view slot_name = key.substr(dot + 1U);
        BindingSlot slot = BindingSlot::Primary;
        if (slot_name == "primary")
            slot = BindingSlot::Primary;
        else if (slot_name == "secondary")
            slot = BindingSlot::Secondary;
        else
        {
            return std::unexpected(
                MakeError(InputBindingErrorCode::UnknownKey, "input profile slot is unknown"));
        }

        const std::size_t key_index =
            static_cast<std::size_t>(*action) * 2U + (slot == BindingSlot::Primary ? 0U : 1U);
        if (seen_keys[key_index])
        {
            return std::unexpected(MakeError(
                InputBindingErrorCode::DuplicateKey, "input profile contains duplicate key"));
        }
        seen_keys[key_index] = true;

        const auto control = ParseControlToken(value);
        if (!control)
        {
            return std::unexpected(MakeError(InputBindingErrorCode::InvalidToken,
                "input profile control token is unrecognized"));
        }
        SlotRef(profile, *action, slot) = *control;
    }

    // The old 13-action schema could use controls now assigned to new actions.
    // Only an entirely legacy document receives this compatibility treatment.
    // Explicit new bindings always use the ordinary conflict validation below.
    constexpr std::size_t kLegacyActions =
        static_cast<std::size_t>(LogicalInputAction::PauseQuit) + 1U;
    bool legacy = true;
    for (std::size_t i = kLegacyActions * 2U; i < seen_keys.size(); ++i)
        legacy = legacy && !seen_keys[i];
    if (legacy)
    {
        for (std::size_t i = kLegacyActions; i < kLogicalInputActionCount; ++i)
        {
            for (const BindingSlot slot : {BindingSlot::Primary, BindingSlot::Secondary})
            {
                auto& added = SlotRef(profile, static_cast<LogicalInputAction>(i), slot);
                if (!added.IsBound())
                    continue;
                for (std::size_t j = 0U; j < kLegacyActions; ++j)
                {
                    const auto& old = profile.actions[j];
                    if (added == old.primary || added == old.secondary)
                    {
                        added = NeutralControlBinding::Unbound();
                        break;
                    }
                }
            }
        }
    }

    const auto valid = ValidateInputBindingProfile(profile);
    if (!valid)
        return std::unexpected(valid.error());

    return profile;
}

std::expected<void, InputBindingError> ValidateInputBindingProfile(
    const InputBindingProfile& profile) noexcept
{
    if (!IsValidTuningProfile(profile.tuning))
    {
        return std::unexpected(MakeError(InputBindingErrorCode::InvalidSetting,
            "input profile contains an out-of-range tuning setting"));
    }

    for (std::size_t index = 0U; index < kLogicalInputActionCount; ++index)
    {
        if (!IsValidControlBinding(profile.actions[index].primary) ||
            !IsValidControlBinding(profile.actions[index].secondary))
        {
            return std::unexpected(MakeError(InputBindingErrorCode::InvalidControl,
                "input profile contains an invalid control binding"));
        }
    }

    try
    {
        if (!DetectConflicts(profile).empty())
        {
            return std::unexpected(MakeError(InputBindingErrorCode::BindingConflict,
                "input profile contains conflicting control bindings"));
        }
    }
    catch (...)
    {
        return std::unexpected(MakeError(
            InputBindingErrorCode::LimitExceeded, "conflict detection allocation failed"));
    }

    return {};
}

namespace
{
enum class PathChainCheck : std::uint8_t
{
    Ok = 0U,
    NotFound,
    Unsafe,
};

[[nodiscard]] bool IsNonLinkDirectory(const std::filesystem::file_status st) noexcept
{
    return st.type() == std::filesystem::file_type::directory;
}

[[nodiscard]] bool IsNonLinkRegular(const std::filesystem::file_status st) noexcept
{
    return st.type() == std::filesystem::file_type::regular;
}

// Walks every component from root downward using symlink_status without
// following symlinks or NTFS junctions, and strictly rejects `..` traversal.
[[nodiscard]] PathChainCheck VerifyInputProfilePathChain(
    const std::filesystem::path& raw_path, const bool allow_missing_leaf) noexcept
{
    try
    {
        if (raw_path.empty())
            return PathChainCheck::Unsafe;
        const std::filesystem::path filename = raw_path.filename();
        if (filename.empty() || filename == "." || filename == "..")
            return PathChainCheck::Unsafe;

        for (const auto& part : raw_path)
        {
            if (part == "..")
                return PathChainCheck::Unsafe;
        }

        std::error_code ec;
        std::filesystem::path abs_path = raw_path;
        if (!abs_path.is_absolute())
        {
            const auto cwd = std::filesystem::current_path(ec);
            if (ec)
                return PathChainCheck::Unsafe;
            abs_path = cwd / abs_path;
        }

        std::vector<std::filesystem::path> components;
        for (const auto& part : abs_path.relative_path())
        {
            if (part == "..")
                return PathChainCheck::Unsafe;
            if (!part.empty() && part != ".")
                components.push_back(part);
        }
        if (components.empty())
            return PathChainCheck::Unsafe;

        std::filesystem::path current = abs_path.root_path();
        for (std::size_t i = 0U; i + 1U < components.size(); ++i)
        {
            current /= components[i];
            ec.clear();
            const auto st = std::filesystem::symlink_status(current, ec);
            if (ec || !IsNonLinkDirectory(st))
                return PathChainCheck::Unsafe;
        }

        current /= components.back();
        ec.clear();
        const auto leaf_status = std::filesystem::symlink_status(current, ec);
        if (ec)
        {
            if (ec == std::errc::no_such_file_or_directory)
                return allow_missing_leaf ? PathChainCheck::Ok : PathChainCheck::NotFound;
            return PathChainCheck::Unsafe;
        }
        if (leaf_status.type() == std::filesystem::file_type::not_found)
            return allow_missing_leaf ? PathChainCheck::Ok : PathChainCheck::NotFound;
        return IsNonLinkRegular(leaf_status) ? PathChainCheck::Ok : PathChainCheck::Unsafe;
    }
    catch (...)
    {
        return PathChainCheck::Unsafe;
    }
}
} // namespace

std::expected<InputBindingProfile, InputBindingError> LoadInputBindingProfileFromFile(
    const std::filesystem::path& path) noexcept
{
    const PathChainCheck path_check =
        VerifyInputProfilePathChain(path, /*allow_missing_leaf=*/false);
    if (path_check == PathChainCheck::NotFound)
    {
        return std::unexpected(
            MakeError(InputBindingErrorCode::IoError, "input profile file does not exist"));
    }
    if (path_check != PathChainCheck::Ok)
    {
        return std::unexpected(MakeError(InputBindingErrorCode::UnsafePath,
            "input profile path is unsafe or traverses a symbolic link"));
    }

    try
    {
        std::error_code ec;
        const std::uintmax_t reported_size = std::filesystem::file_size(path, ec);
        if (ec)
        {
            return std::unexpected(
                MakeError(InputBindingErrorCode::IoError, "unable to inspect input profile size"));
        }
        if (reported_size > kInputProfileMaximumFileBytes)
        {
            return std::unexpected(MakeError(InputBindingErrorCode::LimitExceeded,
                "input profile file exceeds maximum 8 KiB limit"));
        }

        std::ifstream input(path, std::ios::binary);
        if (!input)
        {
            return std::unexpected(
                MakeError(InputBindingErrorCode::IoError, "unable to open input profile file"));
        }

        // Single-read bounded buffer (+1 sentinel detects concurrent growth past 8 KiB).
        std::array<char, kInputProfileMaximumFileBytes + 1U> scratch{};
        std::size_t total_read = 0U;
        while (total_read < scratch.size())
        {
            input.read(scratch.data() + total_read,
                static_cast<std::streamsize>(scratch.size() - total_read));
            const std::streamsize got = input.gcount();
            if (got <= 0)
                break;
            total_read += static_cast<std::size_t>(got);
            if (input.eof())
                break;
        }
        if (input.bad())
        {
            return std::unexpected(
                MakeError(InputBindingErrorCode::IoError, "failed reading input profile file"));
        }
        if (total_read > kInputProfileMaximumFileBytes)
        {
            return std::unexpected(MakeError(InputBindingErrorCode::LimitExceeded,
                "input profile file exceeds maximum 8 KiB limit"));
        }

        const std::string_view text(scratch.data(), total_read);
        auto parsed = ParseInputBindingProfile(text);
        if (!parsed)
            return std::unexpected(parsed.error());
        const auto valid = ValidateInputBindingProfile(*parsed);
        if (!valid)
            return std::unexpected(valid.error());
        return parsed;
    }
    catch (...)
    {
        return std::unexpected(MakeError(
            InputBindingErrorCode::LimitExceeded, "input profile load allocation failed"));
    }
}

std::expected<void, InputBindingError> SaveInputBindingProfileToFile(
    const std::filesystem::path& path, const InputBindingProfile& profile) noexcept
{
    const auto serialized = SerializeInputBindingProfile(profile);
    if (!serialized)
        return std::unexpected(serialized.error());

    if (VerifyInputProfilePathChain(path, /*allow_missing_leaf=*/true) != PathChainCheck::Ok)
    {
        return std::unexpected(MakeError(InputBindingErrorCode::UnsafePath,
            "input profile output path is unsafe or traverses a symbolic link"));
    }

    try
    {
        static std::atomic<std::uint64_t> temp_counter{0U};
        const std::uint64_t stamp = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        const std::uint64_t seq = temp_counter.fetch_add(1U, std::memory_order_relaxed);
        std::filesystem::path temp_path = path;
        temp_path += ".bindings.tmp." + std::to_string(stamp) + "." + std::to_string(seq);

        std::error_code ec;
        const auto temp_st = std::filesystem::symlink_status(temp_path, ec);
        if (!ec && temp_st.type() != std::filesystem::file_type::not_found)
        {
            return std::unexpected(MakeError(InputBindingErrorCode::UnsafePath,
                "input profile temporary path already exists"));
        }

        {
            std::ofstream output(temp_path, std::ios::binary | std::ios::trunc);
            if (!output)
            {
                return std::unexpected(MakeError(InputBindingErrorCode::IoError,
                    "unable to open temporary input profile file"));
            }
            if (!serialized->empty())
            {
                output.write(serialized->data(),
                    static_cast<std::streamsize>(serialized->size()));
            }
            output.flush();
            if (!output.good())
            {
                output.close();
                std::error_code rm_ec;
                std::filesystem::remove(temp_path, rm_ec);
                return std::unexpected(MakeError(InputBindingErrorCode::IoError,
                    "failed writing temporary input profile file"));
            }
        }

        if (VerifyInputProfilePathChain(path, /*allow_missing_leaf=*/true) != PathChainCheck::Ok)
        {
            std::error_code rm_ec;
            std::filesystem::remove(temp_path, rm_ec);
            return std::unexpected(MakeError(InputBindingErrorCode::UnsafePath,
                "input profile output path changed before atomic commit"));
        }

        ec.clear();
        std::filesystem::rename(temp_path, path, ec);
        if (ec)
        {
            std::error_code rm_ec;
            std::filesystem::remove(temp_path, rm_ec);
            return std::unexpected(MakeError(InputBindingErrorCode::IoError,
                "failed committing input profile file"));
        }

        return {};
    }
    catch (...)
    {
        return std::unexpected(MakeError(
            InputBindingErrorCode::LimitExceeded, "input profile save allocation failed"));
    }
}
} // namespace omega::runtime
