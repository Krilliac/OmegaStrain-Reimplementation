#include "omega/runtime/input_bindings.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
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

constexpr std::array<KeyToken, 27U> kKeyTokens{{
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
    try
    {
        if (!DetectConflicts(profile).empty())
        {
            return std::unexpected(MakeError(InputBindingErrorCode::BindingConflict,
                "input profile contains conflicting control bindings"));
        }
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

    try
    {
        if (!DetectConflicts(profile).empty())
        {
            return std::unexpected(MakeError(InputBindingErrorCode::BindingConflict,
                "parsed input profile contains conflicting control bindings"));
        }
    }
    catch (...)
    {
        return std::unexpected(MakeError(
            InputBindingErrorCode::LimitExceeded, "conflict detection allocation failed"));
    }

    return profile;
}
} // namespace omega::runtime
