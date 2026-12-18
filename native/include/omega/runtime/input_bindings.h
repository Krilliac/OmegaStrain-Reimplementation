#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace omega::runtime
{
// M8 Platform-Neutral Controller & Keyboard Input Remapping Profile.
//
// Project-owned, pure, deterministic logical action binding profile supporting keyboard, mouse,
// and gamepad controls with primary + secondary slots per action, conflict detection, and
// canonical bounded key=value text serialization/parsing. Carries no SDL or OS types and
// asserts no retail controller preset or mapping parity.

enum class LogicalInputAction : std::uint8_t
{
    MoveForward = 0U,
    MoveBack,
    MoveLeft,
    MoveRight,
    PrimaryFire,
    SecondaryTarget,
    CancelBack,
    Confirm,
    ToggleCamera,
    NextPage,
    PrevPage,
    ToggleWireframe,
    PauseQuit,
    Jump,
    Sprint,
    Crouch,
    Reload,
    ToggleCover,
    ThrowProjectile,
    ToggleMouseLook,
    SelectPrimary,
    SelectSidearm,
};

inline constexpr std::size_t kLogicalInputActionCount =
    static_cast<std::size_t>(LogicalInputAction::SelectSidearm) + 1U;

enum class BindingSlot : std::uint8_t
{
    Primary = 0U,
    Secondary = 1U,
};

enum class NeutralControlDevice : std::uint8_t
{
    Unbound = 0U,
    Keyboard,
    MouseButton,
    GamepadButton,
};

enum class NeutralKeyCode : std::uint16_t
{
    None = 0U,
    W,
    A,
    S,
    D,
    Q,
    E,
    R,
    F,
    V,
    Up,
    Down,
    Left,
    Right,
    Space,
    Enter,
    Escape,
    Backspace,
    Tab,
    LeftShift,
    LeftCtrl,
    BracketLeft,
    BracketRight,
    PageUp,
    PageDown,
    Key0,
    Key1,
    Key2,
    B,
    C,
    G,
    H,
    I,
    J,
    K,
    L,
    M,
    N,
    O,
    P,
    T,
    U,
    X,
    Y,
    Z,
    Key3,
    Key4,
    Key5,
    Key6,
    Key7,
    Key8,
    Key9,
    RightShift,
    RightCtrl,
    LeftAlt,
    RightAlt,
    Home,
    End,
    Insert,
    Delete,
    Minus,
    Equals,
    Comma,
    Period,
    Slash,
    Semicolon,
    Apostrophe,
    Backslash,
    Grave,
    CapsLock,
    Kp0,
    Kp1,
    Kp2,
    Kp3,
    Kp4,
    Kp5,
    Kp6,
    Kp7,
    Kp8,
    Kp9,
    KpPeriod,
    KpPlus,
    KpMinus,
    KpMultiply,
    KpDivide,
};

enum class NeutralMouseButton : std::uint16_t
{
    None = 0U,
    Left,
    Right,
    Middle,
    X1,
    X2,
};

enum class NeutralGamepadButton : std::uint16_t
{
    None = 0U,
    South,
    East,
    West,
    North,
    LeftShoulder,
    RightShoulder,
    LeftTrigger,
    RightTrigger,
    Back,
    Start,
    DpadUp,
    DpadDown,
    DpadLeft,
    DpadRight,
    LeftStick,
    RightStick,
};

struct NeutralControlBinding final
{
    NeutralControlDevice device = NeutralControlDevice::Unbound;
    std::uint16_t code = 0U;

    [[nodiscard]] constexpr bool IsBound() const noexcept
    {
        return device != NeutralControlDevice::Unbound && code != 0U;
    }

    [[nodiscard]] static constexpr NeutralControlBinding Unbound() noexcept
    {
        return NeutralControlBinding{};
    }

    [[nodiscard]] static constexpr NeutralControlBinding Key(const NeutralKeyCode key) noexcept
    {
        return key == NeutralKeyCode::None
                   ? Unbound()
                   : NeutralControlBinding{
                         .device = NeutralControlDevice::Keyboard,
                         .code = static_cast<std::uint16_t>(key),
                     };
    }

    [[nodiscard]] static constexpr NeutralControlBinding Mouse(
        const NeutralMouseButton button) noexcept
    {
        return button == NeutralMouseButton::None
                   ? Unbound()
                   : NeutralControlBinding{
                         .device = NeutralControlDevice::MouseButton,
                         .code = static_cast<std::uint16_t>(button),
                     };
    }

    [[nodiscard]] static constexpr NeutralControlBinding Gamepad(
        const NeutralGamepadButton button) noexcept
    {
        return button == NeutralGamepadButton::None
                   ? Unbound()
                   : NeutralControlBinding{
                         .device = NeutralControlDevice::GamepadButton,
                         .code = static_cast<std::uint16_t>(button),
                     };
    }

    [[nodiscard]] friend constexpr bool operator==(
        const NeutralControlBinding&, const NeutralControlBinding&) noexcept = default;
};

struct ActionBindingPair final
{
    NeutralControlBinding primary{};
    NeutralControlBinding secondary{};

    [[nodiscard]] friend constexpr bool operator==(
        const ActionBindingPair&, const ActionBindingPair&) noexcept = default;
};

struct InputBindingConflict final
{
    NeutralControlBinding control{};
    LogicalInputAction first_action = LogicalInputAction::MoveForward;
    BindingSlot first_slot = BindingSlot::Primary;
    LogicalInputAction second_action = LogicalInputAction::MoveForward;
    BindingSlot second_slot = BindingSlot::Primary;

    [[nodiscard]] friend constexpr bool operator==(
        const InputBindingConflict&, const InputBindingConflict&) noexcept = default;
};

enum class RebindConflictPolicy : std::uint8_t
{
    RejectOnConflict = 0U,
    ClearConflictingSlot,
    SwapWithConflictingSlot,
};

enum class InputBindingErrorCode : std::uint8_t
{
    InvalidAction = 0U,
    InvalidSlot,
    InvalidControl,
    InvalidPolicy,
    BindingConflict,
    LimitExceeded,
    MalformedProfile,
    UnknownKey,
    DuplicateKey,
    InvalidToken,
    NonAsciiInput,
    UnsafePath,
    IoError,
    InvalidSetting,
};

struct InputBindingError final
{
    InputBindingErrorCode code = InputBindingErrorCode::MalformedProfile;
    std::string message;

    [[nodiscard]] bool operator==(const InputBindingError&) const = default;
};

inline constexpr std::size_t kInputProfileMaximumTextBytes = 8192U;
inline constexpr std::size_t kInputProfileMaximumFileBytes = kInputProfileMaximumTextBytes;
inline constexpr std::size_t kInputProfileMaximumLineBytes = 128U;

inline constexpr std::uint16_t kMinGamepadDeadzonePercent = 0U;
inline constexpr std::uint16_t kMaxGamepadDeadzonePercent = 50U;
inline constexpr std::uint16_t kDefaultGamepadDeadzonePercent = 20U;
inline constexpr std::uint16_t kMinSensitivityPercent = 25U;
inline constexpr std::uint16_t kMaxSensitivityPercent = 400U;
inline constexpr std::uint16_t kDefaultSensitivityPercent = 100U;

struct InputTuningProfile
{
    std::uint16_t gamepad_deadzone_percent = kDefaultGamepadDeadzonePercent;
    std::uint16_t gamepad_look_sensitivity_percent = kDefaultSensitivityPercent;
    bool gamepad_invert_y = false;
    bool gamepad_swap_sticks = false;
    std::uint16_t mouse_sensitivity_percent = kDefaultSensitivityPercent;
    bool mouse_invert_y = false;

    [[nodiscard]] constexpr bool operator==(const InputTuningProfile&) const noexcept = default;
};

struct InputBindingProfile final
{
    std::array<ActionBindingPair, kLogicalInputActionCount> actions{};
    InputTuningProfile tuning{};

    [[nodiscard]] friend constexpr bool operator==(
        const InputBindingProfile&, const InputBindingProfile&) noexcept = default;
};

[[nodiscard]] std::string_view LogicalInputActionName(LogicalInputAction action) noexcept;
[[nodiscard]] std::string_view InputBindingErrorCodeName(InputBindingErrorCode code) noexcept;
[[nodiscard]] bool IsValidControlBinding(NeutralControlBinding binding) noexcept;

// [any thread; reentrant] Returns the deterministic project default keyboard/mouse/gamepad
// profile matching the current native keyboard/mouse layout.
[[nodiscard]] InputBindingProfile DefaultInputBindingProfile() noexcept;

// [any thread; reentrant] Resets a profile to DefaultInputBindingProfile().
void ResetToDefaults(InputBindingProfile& profile) noexcept;

// [any thread; reentrant] Returns every pair of bound slots sharing the same physical control,
// ordered deterministically by (first_action, first_slot, second_action, second_slot).
[[nodiscard]] std::vector<InputBindingConflict> DetectConflicts(
    const InputBindingProfile& profile);

// [any thread; reentrant] Rebinds (action, slot) to `binding` under `policy`. Rejects invalid
// enums/codes and (under RejectOnConflict) any collision with another bound slot.
[[nodiscard]] std::expected<void, InputBindingError> RebindAction(InputBindingProfile& profile,
    LogicalInputAction action, BindingSlot slot, NeutralControlBinding binding,
    RebindConflictPolicy policy = RebindConflictPolicy::RejectOnConflict) noexcept;

// [any thread; reentrant] Canonical deterministic key=value serializer (UTF-8 ASCII, LF lines,
// fixed action order, primary + secondary per action). Fails closed if the profile contains an
// invalid control binding.
[[nodiscard]] std::expected<std::string, InputBindingError> SerializeInputBindingProfile(
    const InputBindingProfile& profile) noexcept;

// [any thread; reentrant] Strict fail-closed parser for canonical key=value input binding
// profiles. Starts from DefaultInputBindingProfile() and applies every present key. Rejects
// non-ASCII bytes, oversized input or lines, unknown keys or control tokens, duplicate keys,
// malformed lines, and resulting binding conflicts. Legacy profiles with no new action keys
// retain old custom controls by clearing only newly introduced default slots that collide.
[[nodiscard]] std::expected<InputBindingProfile, InputBindingError> ParseInputBindingProfile(
    std::string_view text) noexcept;

// [any thread; reentrant] Validates that every slot in `profile` holds a valid control binding
// and that no two bound slots share the same physical control.
[[nodiscard]] std::expected<void, InputBindingError> ValidateInputBindingProfile(
    const InputBindingProfile& profile) noexcept;

// [any thread; reentrant] Single-read bounded (<= 8 KiB) loader rejecting ancestor/leaf symlinks,
// junctions, and `..` traversal, validating strict key=value schema and conflicts without echoing
// raw paths in error diagnostics.
[[nodiscard]] std::expected<InputBindingProfile, InputBindingError>
LoadInputBindingProfileFromFile(const std::filesystem::path& path) noexcept;

// [any thread; reentrant] Validates `profile`, serializes deterministically, and atomically writes
// to `path` via a sibling temp file + pre-rename ancestor symlink/junction/`..` verification.
[[nodiscard]] std::expected<void, InputBindingError> SaveInputBindingProfileToFile(
    const std::filesystem::path& path, const InputBindingProfile& profile) noexcept;
} // namespace omega::runtime
