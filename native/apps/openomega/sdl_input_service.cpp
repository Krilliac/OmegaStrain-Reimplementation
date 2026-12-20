#include "sdl_input_service.h"

#include "sdl_platform_service.h"

#include "omega/runtime/input_tracker.h"
#include "omega/runtime/log_service.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace omega::app
{
namespace
{
constexpr std::array kCheckpointKeys{
    std::pair{SDL_SCANCODE_F6, CheckpointCommand::Save},
    std::pair{SDL_SCANCODE_F7, CheckpointCommand::Load},
    std::pair{SDL_SCANCODE_ESCAPE, CheckpointCommand::Cancel},
    std::pair{SDL_SCANCODE_BACKSPACE, CheckpointCommand::Cancel},
};

[[nodiscard]] std::string SdlError(const std::string_view operation)
{
    const char* detail = SDL_GetError();
    return std::string(operation) + ": " +
           (detail != nullptr && detail[0] != '\0' ? detail : "unknown SDL error");
}

[[nodiscard]] std::optional<runtime::InputEvent> TranslateInputEvent(
    const SDL_Event& event, const SDL_JoystickID primary_gamepad_id) noexcept
{
    switch (event.type)
    {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        if (event.key.repeat)
            return std::nullopt;
        return runtime::InputEvent{
            .device = runtime::InputDevice::Keyboard,
            .code = static_cast<std::uint16_t>(event.key.scancode),
            .pressed = event.type == SDL_EVENT_KEY_DOWN,
        };
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        return runtime::InputEvent{
            .device = runtime::InputDevice::MouseButton,
            .code = event.button.button,
            .pressed = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN,
        };
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        if (primary_gamepad_id == 0 || event.gbutton.which != primary_gamepad_id)
            return std::nullopt;
        return runtime::InputEvent{
            .device = runtime::InputDevice::GamepadButton,
            .code = event.gbutton.button,
            .pressed = event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN,
        };
    default:
        return std::nullopt;
    }
}

[[nodiscard]] bool IsScreenshotKeyEvent(const SDL_Event& event) noexcept
{
    return (event.type == SDL_EVENT_KEY_DOWN ||
               event.type == SDL_EVENT_KEY_UP) &&
           event.key.scancode == SDL_SCANCODE_F12;
}

[[nodiscard]] char TranslateLobbyTextScancode(
    const SDL_Scancode scancode, const SDL_Keymod mod) noexcept
{
    if ((mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI)) != 0U)
        return '\0';
    const bool shift = (mod & SDL_KMOD_SHIFT) != 0U;
    if (scancode >= SDL_SCANCODE_A && scancode <= SDL_SCANCODE_Z)
    {
        const char base = shift ? 'A' : 'a';
        return static_cast<char>(base + (scancode - SDL_SCANCODE_A));
    }
    if (scancode >= SDL_SCANCODE_1 && scancode <= SDL_SCANCODE_9)
    {
        if (shift)
            return '\0';
        return static_cast<char>('1' + (scancode - SDL_SCANCODE_1));
    }
    if (scancode >= SDL_SCANCODE_KP_1 && scancode <= SDL_SCANCODE_KP_9)
        return static_cast<char>('1' + (scancode - SDL_SCANCODE_KP_1));
    switch (scancode)
    {
    case SDL_SCANCODE_0: return shift ? '\0' : '0';
    case SDL_SCANCODE_KP_0: return '0';
    case SDL_SCANCODE_SPACE: return ' ';
    case SDL_SCANCODE_PERIOD: return shift ? '\0' : '.';
    case SDL_SCANCODE_KP_PERIOD: return '.';
    case SDL_SCANCODE_SEMICOLON: return shift ? ':' : '\0';
    case SDL_SCANCODE_MINUS: return shift ? '_' : '-';
    case SDL_SCANCODE_KP_MINUS: return '-';
    default: return '\0';
    }
}

[[nodiscard]] const runtime::InputBindingProfile& DefaultProfile() noexcept
{
    static const runtime::InputBindingProfile kDefault =
        runtime::DefaultInputBindingProfile();
    return kDefault;
}

[[nodiscard]] const runtime::NeutralControlBinding& ProfileSlotAt(
    const runtime::InputBindingProfile& profile,
    const std::size_t slot_index) noexcept
{
    const runtime::ActionBindingPair& pair = profile.actions[slot_index / 2U];
    return (slot_index % 2U) == 0U ? pair.primary : pair.secondary;
}

[[nodiscard]] bool IsValidInputTuning(
    const runtime::InputTuningProfile& tuning) noexcept
{
    static_assert(runtime::kMinGamepadDeadzonePercent == 0U);
    return tuning.gamepad_deadzone_percent <= runtime::kMaxGamepadDeadzonePercent &&
           tuning.gamepad_look_sensitivity_percent >= runtime::kMinSensitivityPercent &&
           tuning.gamepad_look_sensitivity_percent <= runtime::kMaxSensitivityPercent &&
           tuning.mouse_sensitivity_percent >= runtime::kMinSensitivityPercent &&
           tuning.mouse_sensitivity_percent <= runtime::kMaxSensitivityPercent;
}

[[nodiscard]] bool IsValidBindingProfile(
    const runtime::InputBindingProfile& profile) noexcept
{
    if (!IsValidInputTuning(profile.tuning))
        return false;
    constexpr std::size_t kTotalSlots = runtime::kLogicalInputActionCount * 2U;
    for (std::size_t first = 0U; first < kTotalSlots; ++first)
    {
        const runtime::NeutralControlBinding& first_binding =
            ProfileSlotAt(profile, first);
        if (!runtime::IsValidControlBinding(first_binding))
            return false;
        if (!first_binding.IsBound())
            continue;
        for (std::size_t second = first + 1U; second < kTotalSlots; ++second)
        {
            const runtime::NeutralControlBinding& second_binding =
                ProfileSlotAt(profile, second);
            if (second_binding.IsBound() && first_binding == second_binding)
                return false;
        }
    }
    return true;
}

[[nodiscard]] std::optional<runtime::NeutralKeyCode> SdlScancodeToNeutralKey(
    const std::uint16_t scancode) noexcept
{
    switch (scancode)
    {
    case static_cast<std::uint16_t>(SDL_SCANCODE_W):
        return runtime::NeutralKeyCode::W;
    case static_cast<std::uint16_t>(SDL_SCANCODE_A):
        return runtime::NeutralKeyCode::A;
    case static_cast<std::uint16_t>(SDL_SCANCODE_S):
        return runtime::NeutralKeyCode::S;
    case static_cast<std::uint16_t>(SDL_SCANCODE_D):
        return runtime::NeutralKeyCode::D;
    case static_cast<std::uint16_t>(SDL_SCANCODE_Q):
        return runtime::NeutralKeyCode::Q;
    case static_cast<std::uint16_t>(SDL_SCANCODE_E):
        return runtime::NeutralKeyCode::E;
    case static_cast<std::uint16_t>(SDL_SCANCODE_R):
        return runtime::NeutralKeyCode::R;
    case static_cast<std::uint16_t>(SDL_SCANCODE_F):
        return runtime::NeutralKeyCode::F;
    case static_cast<std::uint16_t>(SDL_SCANCODE_V):
        return runtime::NeutralKeyCode::V;
    case static_cast<std::uint16_t>(SDL_SCANCODE_UP):
        return runtime::NeutralKeyCode::Up;
    case static_cast<std::uint16_t>(SDL_SCANCODE_DOWN):
        return runtime::NeutralKeyCode::Down;
    case static_cast<std::uint16_t>(SDL_SCANCODE_LEFT):
        return runtime::NeutralKeyCode::Left;
    case static_cast<std::uint16_t>(SDL_SCANCODE_RIGHT):
        return runtime::NeutralKeyCode::Right;
    case static_cast<std::uint16_t>(SDL_SCANCODE_SPACE):
        return runtime::NeutralKeyCode::Space;
    case static_cast<std::uint16_t>(SDL_SCANCODE_RETURN):
        return runtime::NeutralKeyCode::Enter;
    case static_cast<std::uint16_t>(SDL_SCANCODE_ESCAPE):
        return runtime::NeutralKeyCode::Escape;
    case static_cast<std::uint16_t>(SDL_SCANCODE_BACKSPACE):
        return runtime::NeutralKeyCode::Backspace;
    case static_cast<std::uint16_t>(SDL_SCANCODE_TAB):
        return runtime::NeutralKeyCode::Tab;
    case static_cast<std::uint16_t>(SDL_SCANCODE_LSHIFT):
        return runtime::NeutralKeyCode::LeftShift;
    case static_cast<std::uint16_t>(SDL_SCANCODE_LCTRL):
        return runtime::NeutralKeyCode::LeftCtrl;
    case static_cast<std::uint16_t>(SDL_SCANCODE_LEFTBRACKET):
        return runtime::NeutralKeyCode::BracketLeft;
    case static_cast<std::uint16_t>(SDL_SCANCODE_RIGHTBRACKET):
        return runtime::NeutralKeyCode::BracketRight;
    case static_cast<std::uint16_t>(SDL_SCANCODE_PAGEUP):
        return runtime::NeutralKeyCode::PageUp;
    case static_cast<std::uint16_t>(SDL_SCANCODE_PAGEDOWN):
        return runtime::NeutralKeyCode::PageDown;
    case static_cast<std::uint16_t>(SDL_SCANCODE_0):
        return runtime::NeutralKeyCode::Key0;
    case static_cast<std::uint16_t>(SDL_SCANCODE_1):
        return runtime::NeutralKeyCode::Key1;
    case static_cast<std::uint16_t>(SDL_SCANCODE_2):
        return runtime::NeutralKeyCode::Key2;
    case static_cast<std::uint16_t>(SDL_SCANCODE_B):
        return runtime::NeutralKeyCode::B;
    case static_cast<std::uint16_t>(SDL_SCANCODE_C):
        return runtime::NeutralKeyCode::C;
    case static_cast<std::uint16_t>(SDL_SCANCODE_G):
        return runtime::NeutralKeyCode::G;
    case static_cast<std::uint16_t>(SDL_SCANCODE_H):
        return runtime::NeutralKeyCode::H;
    case static_cast<std::uint16_t>(SDL_SCANCODE_I):
        return runtime::NeutralKeyCode::I;
    case static_cast<std::uint16_t>(SDL_SCANCODE_J):
        return runtime::NeutralKeyCode::J;
    case static_cast<std::uint16_t>(SDL_SCANCODE_K):
        return runtime::NeutralKeyCode::K;
    case static_cast<std::uint16_t>(SDL_SCANCODE_L):
        return runtime::NeutralKeyCode::L;
    case static_cast<std::uint16_t>(SDL_SCANCODE_M):
        return runtime::NeutralKeyCode::M;
    case static_cast<std::uint16_t>(SDL_SCANCODE_N):
        return runtime::NeutralKeyCode::N;
    case static_cast<std::uint16_t>(SDL_SCANCODE_O):
        return runtime::NeutralKeyCode::O;
    case static_cast<std::uint16_t>(SDL_SCANCODE_P):
        return runtime::NeutralKeyCode::P;
    case static_cast<std::uint16_t>(SDL_SCANCODE_T):
        return runtime::NeutralKeyCode::T;
    case static_cast<std::uint16_t>(SDL_SCANCODE_U):
        return runtime::NeutralKeyCode::U;
    case static_cast<std::uint16_t>(SDL_SCANCODE_X):
        return runtime::NeutralKeyCode::X;
    case static_cast<std::uint16_t>(SDL_SCANCODE_Y):
        return runtime::NeutralKeyCode::Y;
    case static_cast<std::uint16_t>(SDL_SCANCODE_Z):
        return runtime::NeutralKeyCode::Z;
    case static_cast<std::uint16_t>(SDL_SCANCODE_3):
        return runtime::NeutralKeyCode::Key3;
    case static_cast<std::uint16_t>(SDL_SCANCODE_4):
        return runtime::NeutralKeyCode::Key4;
    case static_cast<std::uint16_t>(SDL_SCANCODE_5):
        return runtime::NeutralKeyCode::Key5;
    case static_cast<std::uint16_t>(SDL_SCANCODE_6):
        return runtime::NeutralKeyCode::Key6;
    case static_cast<std::uint16_t>(SDL_SCANCODE_7):
        return runtime::NeutralKeyCode::Key7;
    case static_cast<std::uint16_t>(SDL_SCANCODE_8):
        return runtime::NeutralKeyCode::Key8;
    case static_cast<std::uint16_t>(SDL_SCANCODE_9):
        return runtime::NeutralKeyCode::Key9;
    case static_cast<std::uint16_t>(SDL_SCANCODE_RSHIFT):
        return runtime::NeutralKeyCode::RightShift;
    case static_cast<std::uint16_t>(SDL_SCANCODE_RCTRL):
        return runtime::NeutralKeyCode::RightCtrl;
    case static_cast<std::uint16_t>(SDL_SCANCODE_LALT):
        return runtime::NeutralKeyCode::LeftAlt;
    case static_cast<std::uint16_t>(SDL_SCANCODE_RALT):
        return runtime::NeutralKeyCode::RightAlt;
    case static_cast<std::uint16_t>(SDL_SCANCODE_HOME):
        return runtime::NeutralKeyCode::Home;
    case static_cast<std::uint16_t>(SDL_SCANCODE_END):
        return runtime::NeutralKeyCode::End;
    case static_cast<std::uint16_t>(SDL_SCANCODE_INSERT):
        return runtime::NeutralKeyCode::Insert;
    case static_cast<std::uint16_t>(SDL_SCANCODE_DELETE):
        return runtime::NeutralKeyCode::Delete;
    case static_cast<std::uint16_t>(SDL_SCANCODE_MINUS):
        return runtime::NeutralKeyCode::Minus;
    case static_cast<std::uint16_t>(SDL_SCANCODE_EQUALS):
        return runtime::NeutralKeyCode::Equals;
    case static_cast<std::uint16_t>(SDL_SCANCODE_COMMA):
        return runtime::NeutralKeyCode::Comma;
    case static_cast<std::uint16_t>(SDL_SCANCODE_PERIOD):
        return runtime::NeutralKeyCode::Period;
    case static_cast<std::uint16_t>(SDL_SCANCODE_SLASH):
        return runtime::NeutralKeyCode::Slash;
    case static_cast<std::uint16_t>(SDL_SCANCODE_SEMICOLON):
        return runtime::NeutralKeyCode::Semicolon;
    case static_cast<std::uint16_t>(SDL_SCANCODE_APOSTROPHE):
        return runtime::NeutralKeyCode::Apostrophe;
    case static_cast<std::uint16_t>(SDL_SCANCODE_BACKSLASH):
        return runtime::NeutralKeyCode::Backslash;
    case static_cast<std::uint16_t>(SDL_SCANCODE_GRAVE):
        return runtime::NeutralKeyCode::Grave;
    case static_cast<std::uint16_t>(SDL_SCANCODE_CAPSLOCK):
        return runtime::NeutralKeyCode::CapsLock;
    case static_cast<std::uint16_t>(SDL_SCANCODE_KP_0):
        return runtime::NeutralKeyCode::Kp0;
    case static_cast<std::uint16_t>(SDL_SCANCODE_KP_1):
        return runtime::NeutralKeyCode::Kp1;
    case static_cast<std::uint16_t>(SDL_SCANCODE_KP_2):
        return runtime::NeutralKeyCode::Kp2;
    case static_cast<std::uint16_t>(SDL_SCANCODE_KP_3):
        return runtime::NeutralKeyCode::Kp3;
    case static_cast<std::uint16_t>(SDL_SCANCODE_KP_4):
        return runtime::NeutralKeyCode::Kp4;
    case static_cast<std::uint16_t>(SDL_SCANCODE_KP_5):
        return runtime::NeutralKeyCode::Kp5;
    case static_cast<std::uint16_t>(SDL_SCANCODE_KP_6):
        return runtime::NeutralKeyCode::Kp6;
    case static_cast<std::uint16_t>(SDL_SCANCODE_KP_7):
        return runtime::NeutralKeyCode::Kp7;
    case static_cast<std::uint16_t>(SDL_SCANCODE_KP_8):
        return runtime::NeutralKeyCode::Kp8;
    case static_cast<std::uint16_t>(SDL_SCANCODE_KP_9):
        return runtime::NeutralKeyCode::Kp9;
    case static_cast<std::uint16_t>(SDL_SCANCODE_KP_PERIOD):
        return runtime::NeutralKeyCode::KpPeriod;
    case static_cast<std::uint16_t>(SDL_SCANCODE_KP_PLUS):
        return runtime::NeutralKeyCode::KpPlus;
    case static_cast<std::uint16_t>(SDL_SCANCODE_KP_MINUS):
        return runtime::NeutralKeyCode::KpMinus;
    case static_cast<std::uint16_t>(SDL_SCANCODE_KP_MULTIPLY):
        return runtime::NeutralKeyCode::KpMultiply;
    case static_cast<std::uint16_t>(SDL_SCANCODE_KP_DIVIDE):
        return runtime::NeutralKeyCode::KpDivide;
    default:
        return std::nullopt;
    }
}

[[nodiscard]] std::optional<std::uint16_t> NeutralKeyToSdlScancode(
    const runtime::NeutralKeyCode key) noexcept
{
    switch (key)
    {
    case runtime::NeutralKeyCode::None:
        return std::nullopt;
    case runtime::NeutralKeyCode::W:
        return static_cast<std::uint16_t>(SDL_SCANCODE_W);
    case runtime::NeutralKeyCode::A:
        return static_cast<std::uint16_t>(SDL_SCANCODE_A);
    case runtime::NeutralKeyCode::S:
        return static_cast<std::uint16_t>(SDL_SCANCODE_S);
    case runtime::NeutralKeyCode::D:
        return static_cast<std::uint16_t>(SDL_SCANCODE_D);
    case runtime::NeutralKeyCode::Q:
        return static_cast<std::uint16_t>(SDL_SCANCODE_Q);
    case runtime::NeutralKeyCode::E:
        return static_cast<std::uint16_t>(SDL_SCANCODE_E);
    case runtime::NeutralKeyCode::R:
        return static_cast<std::uint16_t>(SDL_SCANCODE_R);
    case runtime::NeutralKeyCode::F:
        return static_cast<std::uint16_t>(SDL_SCANCODE_F);
    case runtime::NeutralKeyCode::V:
        return static_cast<std::uint16_t>(SDL_SCANCODE_V);
    case runtime::NeutralKeyCode::Up:
        return static_cast<std::uint16_t>(SDL_SCANCODE_UP);
    case runtime::NeutralKeyCode::Down:
        return static_cast<std::uint16_t>(SDL_SCANCODE_DOWN);
    case runtime::NeutralKeyCode::Left:
        return static_cast<std::uint16_t>(SDL_SCANCODE_LEFT);
    case runtime::NeutralKeyCode::Right:
        return static_cast<std::uint16_t>(SDL_SCANCODE_RIGHT);
    case runtime::NeutralKeyCode::Space:
        return static_cast<std::uint16_t>(SDL_SCANCODE_SPACE);
    case runtime::NeutralKeyCode::Enter:
        return static_cast<std::uint16_t>(SDL_SCANCODE_RETURN);
    case runtime::NeutralKeyCode::Escape:
        return static_cast<std::uint16_t>(SDL_SCANCODE_ESCAPE);
    case runtime::NeutralKeyCode::Backspace:
        return static_cast<std::uint16_t>(SDL_SCANCODE_BACKSPACE);
    case runtime::NeutralKeyCode::Tab:
        return static_cast<std::uint16_t>(SDL_SCANCODE_TAB);
    case runtime::NeutralKeyCode::LeftShift:
        return static_cast<std::uint16_t>(SDL_SCANCODE_LSHIFT);
    case runtime::NeutralKeyCode::LeftCtrl:
        return static_cast<std::uint16_t>(SDL_SCANCODE_LCTRL);
    case runtime::NeutralKeyCode::BracketLeft:
        return static_cast<std::uint16_t>(SDL_SCANCODE_LEFTBRACKET);
    case runtime::NeutralKeyCode::BracketRight:
        return static_cast<std::uint16_t>(SDL_SCANCODE_RIGHTBRACKET);
    case runtime::NeutralKeyCode::PageUp:
        return static_cast<std::uint16_t>(SDL_SCANCODE_PAGEUP);
    case runtime::NeutralKeyCode::PageDown:
        return static_cast<std::uint16_t>(SDL_SCANCODE_PAGEDOWN);
    case runtime::NeutralKeyCode::Key0:
        return static_cast<std::uint16_t>(SDL_SCANCODE_0);
    case runtime::NeutralKeyCode::Key1:
        return static_cast<std::uint16_t>(SDL_SCANCODE_1);
    case runtime::NeutralKeyCode::Key2:
        return static_cast<std::uint16_t>(SDL_SCANCODE_2);
    case runtime::NeutralKeyCode::B:
        return static_cast<std::uint16_t>(SDL_SCANCODE_B);
    case runtime::NeutralKeyCode::C:
        return static_cast<std::uint16_t>(SDL_SCANCODE_C);
    case runtime::NeutralKeyCode::G:
        return static_cast<std::uint16_t>(SDL_SCANCODE_G);
    case runtime::NeutralKeyCode::H:
        return static_cast<std::uint16_t>(SDL_SCANCODE_H);
    case runtime::NeutralKeyCode::I:
        return static_cast<std::uint16_t>(SDL_SCANCODE_I);
    case runtime::NeutralKeyCode::J:
        return static_cast<std::uint16_t>(SDL_SCANCODE_J);
    case runtime::NeutralKeyCode::K:
        return static_cast<std::uint16_t>(SDL_SCANCODE_K);
    case runtime::NeutralKeyCode::L:
        return static_cast<std::uint16_t>(SDL_SCANCODE_L);
    case runtime::NeutralKeyCode::M:
        return static_cast<std::uint16_t>(SDL_SCANCODE_M);
    case runtime::NeutralKeyCode::N:
        return static_cast<std::uint16_t>(SDL_SCANCODE_N);
    case runtime::NeutralKeyCode::O:
        return static_cast<std::uint16_t>(SDL_SCANCODE_O);
    case runtime::NeutralKeyCode::P:
        return static_cast<std::uint16_t>(SDL_SCANCODE_P);
    case runtime::NeutralKeyCode::T:
        return static_cast<std::uint16_t>(SDL_SCANCODE_T);
    case runtime::NeutralKeyCode::U:
        return static_cast<std::uint16_t>(SDL_SCANCODE_U);
    case runtime::NeutralKeyCode::X:
        return static_cast<std::uint16_t>(SDL_SCANCODE_X);
    case runtime::NeutralKeyCode::Y:
        return static_cast<std::uint16_t>(SDL_SCANCODE_Y);
    case runtime::NeutralKeyCode::Z:
        return static_cast<std::uint16_t>(SDL_SCANCODE_Z);
    case runtime::NeutralKeyCode::Key3:
        return static_cast<std::uint16_t>(SDL_SCANCODE_3);
    case runtime::NeutralKeyCode::Key4:
        return static_cast<std::uint16_t>(SDL_SCANCODE_4);
    case runtime::NeutralKeyCode::Key5:
        return static_cast<std::uint16_t>(SDL_SCANCODE_5);
    case runtime::NeutralKeyCode::Key6:
        return static_cast<std::uint16_t>(SDL_SCANCODE_6);
    case runtime::NeutralKeyCode::Key7:
        return static_cast<std::uint16_t>(SDL_SCANCODE_7);
    case runtime::NeutralKeyCode::Key8:
        return static_cast<std::uint16_t>(SDL_SCANCODE_8);
    case runtime::NeutralKeyCode::Key9:
        return static_cast<std::uint16_t>(SDL_SCANCODE_9);
    case runtime::NeutralKeyCode::RightShift:
        return static_cast<std::uint16_t>(SDL_SCANCODE_RSHIFT);
    case runtime::NeutralKeyCode::RightCtrl:
        return static_cast<std::uint16_t>(SDL_SCANCODE_RCTRL);
    case runtime::NeutralKeyCode::LeftAlt:
        return static_cast<std::uint16_t>(SDL_SCANCODE_LALT);
    case runtime::NeutralKeyCode::RightAlt:
        return static_cast<std::uint16_t>(SDL_SCANCODE_RALT);
    case runtime::NeutralKeyCode::Home:
        return static_cast<std::uint16_t>(SDL_SCANCODE_HOME);
    case runtime::NeutralKeyCode::End:
        return static_cast<std::uint16_t>(SDL_SCANCODE_END);
    case runtime::NeutralKeyCode::Insert:
        return static_cast<std::uint16_t>(SDL_SCANCODE_INSERT);
    case runtime::NeutralKeyCode::Delete:
        return static_cast<std::uint16_t>(SDL_SCANCODE_DELETE);
    case runtime::NeutralKeyCode::Minus:
        return static_cast<std::uint16_t>(SDL_SCANCODE_MINUS);
    case runtime::NeutralKeyCode::Equals:
        return static_cast<std::uint16_t>(SDL_SCANCODE_EQUALS);
    case runtime::NeutralKeyCode::Comma:
        return static_cast<std::uint16_t>(SDL_SCANCODE_COMMA);
    case runtime::NeutralKeyCode::Period:
        return static_cast<std::uint16_t>(SDL_SCANCODE_PERIOD);
    case runtime::NeutralKeyCode::Slash:
        return static_cast<std::uint16_t>(SDL_SCANCODE_SLASH);
    case runtime::NeutralKeyCode::Semicolon:
        return static_cast<std::uint16_t>(SDL_SCANCODE_SEMICOLON);
    case runtime::NeutralKeyCode::Apostrophe:
        return static_cast<std::uint16_t>(SDL_SCANCODE_APOSTROPHE);
    case runtime::NeutralKeyCode::Backslash:
        return static_cast<std::uint16_t>(SDL_SCANCODE_BACKSLASH);
    case runtime::NeutralKeyCode::Grave:
        return static_cast<std::uint16_t>(SDL_SCANCODE_GRAVE);
    case runtime::NeutralKeyCode::CapsLock:
        return static_cast<std::uint16_t>(SDL_SCANCODE_CAPSLOCK);
    case runtime::NeutralKeyCode::Kp0:
        return static_cast<std::uint16_t>(SDL_SCANCODE_KP_0);
    case runtime::NeutralKeyCode::Kp1:
        return static_cast<std::uint16_t>(SDL_SCANCODE_KP_1);
    case runtime::NeutralKeyCode::Kp2:
        return static_cast<std::uint16_t>(SDL_SCANCODE_KP_2);
    case runtime::NeutralKeyCode::Kp3:
        return static_cast<std::uint16_t>(SDL_SCANCODE_KP_3);
    case runtime::NeutralKeyCode::Kp4:
        return static_cast<std::uint16_t>(SDL_SCANCODE_KP_4);
    case runtime::NeutralKeyCode::Kp5:
        return static_cast<std::uint16_t>(SDL_SCANCODE_KP_5);
    case runtime::NeutralKeyCode::Kp6:
        return static_cast<std::uint16_t>(SDL_SCANCODE_KP_6);
    case runtime::NeutralKeyCode::Kp7:
        return static_cast<std::uint16_t>(SDL_SCANCODE_KP_7);
    case runtime::NeutralKeyCode::Kp8:
        return static_cast<std::uint16_t>(SDL_SCANCODE_KP_8);
    case runtime::NeutralKeyCode::Kp9:
        return static_cast<std::uint16_t>(SDL_SCANCODE_KP_9);
    case runtime::NeutralKeyCode::KpPeriod:
        return static_cast<std::uint16_t>(SDL_SCANCODE_KP_PERIOD);
    case runtime::NeutralKeyCode::KpPlus:
        return static_cast<std::uint16_t>(SDL_SCANCODE_KP_PLUS);
    case runtime::NeutralKeyCode::KpMinus:
        return static_cast<std::uint16_t>(SDL_SCANCODE_KP_MINUS);
    case runtime::NeutralKeyCode::KpMultiply:
        return static_cast<std::uint16_t>(SDL_SCANCODE_KP_MULTIPLY);
    case runtime::NeutralKeyCode::KpDivide:
        return static_cast<std::uint16_t>(SDL_SCANCODE_KP_DIVIDE);
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<runtime::NeutralMouseButton>
SdlMouseButtonToNeutralMouse(const std::uint16_t button) noexcept
{
    switch (button)
    {
    case static_cast<std::uint16_t>(SDL_BUTTON_LEFT):
        return runtime::NeutralMouseButton::Left;
    case static_cast<std::uint16_t>(SDL_BUTTON_RIGHT):
        return runtime::NeutralMouseButton::Right;
    case static_cast<std::uint16_t>(SDL_BUTTON_MIDDLE):
        return runtime::NeutralMouseButton::Middle;
    case static_cast<std::uint16_t>(SDL_BUTTON_X1):
        return runtime::NeutralMouseButton::X1;
    case static_cast<std::uint16_t>(SDL_BUTTON_X2):
        return runtime::NeutralMouseButton::X2;
    default:
        return std::nullopt;
    }
}

[[nodiscard]] std::optional<std::uint16_t> NeutralMouseToSdlButton(
    const runtime::NeutralMouseButton button) noexcept
{
    switch (button)
    {
    case runtime::NeutralMouseButton::None:
        return std::nullopt;
    case runtime::NeutralMouseButton::Left:
        return static_cast<std::uint16_t>(SDL_BUTTON_LEFT);
    case runtime::NeutralMouseButton::Right:
        return static_cast<std::uint16_t>(SDL_BUTTON_RIGHT);
    case runtime::NeutralMouseButton::Middle:
        return static_cast<std::uint16_t>(SDL_BUTTON_MIDDLE);
    case runtime::NeutralMouseButton::X1:
        return static_cast<std::uint16_t>(SDL_BUTTON_X1);
    case runtime::NeutralMouseButton::X2:
        return static_cast<std::uint16_t>(SDL_BUTTON_X2);
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<runtime::NeutralGamepadButton>
SdlGamepadButtonToNeutralGamepad(const std::uint16_t button) noexcept
{
    switch (button)
    {
    case SdlInputService::kLeftTriggerCode: return runtime::NeutralGamepadButton::LeftTrigger;
    case SdlInputService::kRightTriggerCode: return runtime::NeutralGamepadButton::RightTrigger;
    case static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_SOUTH):
        return runtime::NeutralGamepadButton::South;
    case static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_EAST):
        return runtime::NeutralGamepadButton::East;
    case static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_WEST):
        return runtime::NeutralGamepadButton::West;
    case static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_NORTH):
        return runtime::NeutralGamepadButton::North;
    case static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER):
        return runtime::NeutralGamepadButton::LeftShoulder;
    case static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER):
        return runtime::NeutralGamepadButton::RightShoulder;
    case static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_BACK):
        return runtime::NeutralGamepadButton::Back;
    case static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_START):
        return runtime::NeutralGamepadButton::Start;
    case static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_DPAD_UP):
        return runtime::NeutralGamepadButton::DpadUp;
    case static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_DPAD_DOWN):
        return runtime::NeutralGamepadButton::DpadDown;
    case static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_DPAD_LEFT):
        return runtime::NeutralGamepadButton::DpadLeft;
    case static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_DPAD_RIGHT):
        return runtime::NeutralGamepadButton::DpadRight;
    case static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_LEFT_STICK):
        return runtime::NeutralGamepadButton::LeftStick;
    case static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_RIGHT_STICK):
        return runtime::NeutralGamepadButton::RightStick;
    default:
        return std::nullopt;
    }
}

[[nodiscard]] std::optional<std::uint16_t> NeutralGamepadToSdlButton(
    const runtime::NeutralGamepadButton button) noexcept
{
    switch (button)
    {
    case runtime::NeutralGamepadButton::None:
        return std::nullopt;
    case runtime::NeutralGamepadButton::LeftTrigger:
        return SdlInputService::kLeftTriggerCode;
    case runtime::NeutralGamepadButton::RightTrigger:
        return SdlInputService::kRightTriggerCode;
    case runtime::NeutralGamepadButton::South:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_SOUTH);
    case runtime::NeutralGamepadButton::East:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_EAST);
    case runtime::NeutralGamepadButton::West:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_WEST);
    case runtime::NeutralGamepadButton::North:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_NORTH);
    case runtime::NeutralGamepadButton::LeftShoulder:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
    case runtime::NeutralGamepadButton::RightShoulder:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    case runtime::NeutralGamepadButton::Back:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_BACK);
    case runtime::NeutralGamepadButton::Start:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_START);
    case runtime::NeutralGamepadButton::DpadUp:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_DPAD_UP);
    case runtime::NeutralGamepadButton::DpadDown:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    case runtime::NeutralGamepadButton::DpadLeft:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
    case runtime::NeutralGamepadButton::DpadRight:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
    case runtime::NeutralGamepadButton::LeftStick:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_LEFT_STICK);
    case runtime::NeutralGamepadButton::RightStick:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_RIGHT_STICK);
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<runtime::NeutralControlBinding>
InputEventToNeutralControl(const runtime::InputEvent& event) noexcept
{
    switch (event.device)
    {
    case runtime::InputDevice::Keyboard:
        if (const auto key = SdlScancodeToNeutralKey(event.code))
            return runtime::NeutralControlBinding::Key(*key);
        return std::nullopt;
    case runtime::InputDevice::MouseButton:
        if (const auto button = SdlMouseButtonToNeutralMouse(event.code))
            return runtime::NeutralControlBinding::Mouse(*button);
        return std::nullopt;
    case runtime::InputDevice::GamepadButton:
        if (const auto button = SdlGamepadButtonToNeutralGamepad(event.code))
            return runtime::NeutralControlBinding::Gamepad(*button);
        return std::nullopt;
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<runtime::InputEvent> NeutralControlToInputEvent(
    const runtime::NeutralControlBinding binding, const bool pressed) noexcept
{
    if (!binding.IsBound())
        return std::nullopt;
    switch (binding.device)
    {
    case runtime::NeutralControlDevice::Unbound:
        return std::nullopt;
    case runtime::NeutralControlDevice::Keyboard:
        if (const auto code = NeutralKeyToSdlScancode(
                static_cast<runtime::NeutralKeyCode>(binding.code)))
        {
            return runtime::InputEvent{
                .device = runtime::InputDevice::Keyboard,
                .code = *code,
                .pressed = pressed,
            };
        }
        return std::nullopt;
    case runtime::NeutralControlDevice::MouseButton:
        if (const auto code = NeutralMouseToSdlButton(
                static_cast<runtime::NeutralMouseButton>(binding.code)))
        {
            return runtime::InputEvent{
                .device = runtime::InputDevice::MouseButton,
                .code = *code,
                .pressed = pressed,
            };
        }
        return std::nullopt;
    case runtime::NeutralControlDevice::GamepadButton:
        if (const auto code = NeutralGamepadToSdlButton(
                static_cast<runtime::NeutralGamepadButton>(binding.code)))
        {
            return runtime::InputEvent{
                .device = runtime::InputDevice::GamepadButton,
                .code = *code,
                .pressed = pressed,
            };
        }
        return std::nullopt;
    }
    return std::nullopt;
}

struct ProfileBindingMatch final
{
    runtime::LogicalInputAction action = runtime::LogicalInputAction::MoveForward;
    runtime::BindingSlot slot = runtime::BindingSlot::Primary;
};

[[nodiscard]] std::optional<ProfileBindingMatch> FindControlInProfile(
    const runtime::InputBindingProfile& profile,
    const runtime::NeutralControlBinding control) noexcept
{
    if (!control.IsBound())
        return std::nullopt;
    for (std::size_t index = 0U; index < runtime::kLogicalInputActionCount; ++index)
    {
        const runtime::ActionBindingPair& pair = profile.actions[index];
        if (pair.primary == control)
        {
            return ProfileBindingMatch{
                .action = static_cast<runtime::LogicalInputAction>(index),
                .slot = runtime::BindingSlot::Primary,
            };
        }
        if (pair.secondary == control)
        {
            return ProfileBindingMatch{
                .action = static_cast<runtime::LogicalInputAction>(index),
                .slot = runtime::BindingSlot::Secondary,
            };
        }
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<runtime::InputEvent> RemapInputEvent(
    const runtime::InputEvent& raw,
    const runtime::InputBindingProfile& active_profile,
    const bool uses_default_profile) noexcept
{
    if (uses_default_profile)
        return raw;

    const auto neutral = InputEventToNeutralControl(raw);
    if (!neutral)
        return raw;

    const runtime::InputBindingProfile& defaults = DefaultProfile();
    if (const auto active_match = FindControlInProfile(active_profile, *neutral))
    {
        const runtime::ActionBindingPair& default_pair =
            defaults.actions[static_cast<std::size_t>(active_match->action)];
        const runtime::NeutralControlBinding same_slot =
            active_match->slot == runtime::BindingSlot::Primary
                ? default_pair.primary
                : default_pair.secondary;
        const runtime::NeutralControlBinding other_slot =
            active_match->slot == runtime::BindingSlot::Primary
                ? default_pair.secondary
                : default_pair.primary;

        const auto same_event =
            NeutralControlToInputEvent(same_slot, raw.pressed);
        const auto other_event =
            NeutralControlToInputEvent(other_slot, raw.pressed);
        if (same_event && same_event->device == raw.device)
            return *same_event;
        if (other_event && other_event->device == raw.device)
            return *other_event;
        if (same_event)
            return *same_event;
        if (other_event)
            return *other_event;
        return std::nullopt;
    }

    if (FindControlInProfile(defaults, *neutral).has_value())
        return std::nullopt;
    return raw;
}

[[nodiscard]] std::optional<runtime::PointerPositionQ16> TranslatePointerPosition(
    const SDL_WindowID window_id, const float x, const float y) noexcept
{
    if (!std::isfinite(x) || !std::isfinite(y))
        return std::nullopt;

    SDL_Window* window = SDL_GetWindowFromID(window_id);
    if (window == nullptr)
        return std::nullopt;

    int logical_width = 0;
    int logical_height = 0;
    if (!SDL_GetWindowSize(window, &logical_width, &logical_height) ||
        logical_width <= 0 || logical_height <= 0)
    {
        return std::nullopt;
    }

    const auto normalize_axis = [](const float coordinate,
                                    const int logical_extent) noexcept {
        const double clamped = std::clamp(
            static_cast<double>(coordinate), 0.0,
            static_cast<double>(logical_extent));
        return static_cast<std::uint32_t>(std::llround(
            clamped * static_cast<double>(runtime::kNormalizedInputExtent) /
            static_cast<double>(logical_extent)));
    };
    return runtime::PointerPositionQ16{
        .x = normalize_axis(x, logical_width),
        .y = normalize_axis(y, logical_height),
    };
}
// Main-thread SDL queries only; borrows the window, owns its returned value, and
// allocates nothing. Check finite/range values before normalization and casts.
[[nodiscard]] PreviewPointerSample TranslatePreviewPointer(
    const SDL_WindowID window_id, const float x, const float y,
    const bool pressed) noexcept
{
    PreviewPointerSample sample{.pressed = pressed};
    if (!std::isfinite(x) || !std::isfinite(y))
        return sample;
    SDL_Window* window = SDL_GetWindowFromID(window_id);
    int width = 0;
    int height = 0;
    int width_pixels = 0;
    int height_pixels = 0;
    if (window == nullptr || !SDL_GetWindowSize(window, &width, &height) ||
        width <= 0 || height <= 0 || x < 0.0F || y < 0.0F ||
        static_cast<double>(x) >= static_cast<double>(width) ||
        static_cast<double>(y) >= static_cast<double>(height) ||
        !SDL_GetWindowSizeInPixels(window, &width_pixels, &height_pixels) ||
        width_pixels <= 0 || height_pixels <= 0)
    {
        return sample;
    }
    const auto position = TranslatePointerPosition(window_id, x, y);
    if (!position)
        return sample;
    sample.position = *position;
    sample.width_pixels = static_cast<std::uint32_t>(width_pixels);
    sample.height_pixels = static_cast<std::uint32_t>(height_pixels);
    return sample;
}
} // namespace

struct SdlInputService::Impl
{
    ~Impl()
    {
        if (gamepad != nullptr)
            SDL_CloseGamepad(gamepad);
        if (subsystem_initialized)
            SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    }

    void OpenFirstAvailable(runtime::LogService* log)
    {
        if (gamepad != nullptr)
            return;

        int count = 0;
        SDL_JoystickID* gamepad_ids = SDL_GetGamepads(&count);
        if (gamepad_ids == nullptr)
        {
            if (log != nullptr)
                log->Warning("input", SdlError("SDL_GetGamepads"));
            return;
        }
        // SDL_GetGamepads requires SDL_free on its result. The log calls below build strings
        // (std::to_string/operator+) that can throw std::bad_alloc; without an RAII owner, an
        // exception there would skip the unconditional SDL_free that used to sit at the end of
        // this function and leak the array.
        const std::unique_ptr<SDL_JoystickID[], decltype(&SDL_free)> gamepad_ids_owner(
            gamepad_ids, &SDL_free);

        for (int index = 0; index < count; ++index)
        {
            SDL_Gamepad* opened = SDL_OpenGamepad(gamepad_ids[index]);
            if (opened == nullptr)
            {
                if (log != nullptr)
                {
                    log->Warning("input",
                        SdlError("SDL_OpenGamepad(" +
                                 std::to_string(gamepad_ids[index]) + ")"));
                }
                continue;
            }

            gamepad = opened;
            gamepad_id = gamepad_ids[index];
            if (log != nullptr)
            {
                log->Info("input",
                    "opened primary SDL gamepad " + std::to_string(gamepad_id));
            }
            break;
        }
    }

    std::array<float, 4U> sticks{};
    // Track physical threshold crossings through modal pumps. Clearing logical
    // controls must not turn a still-squeezed trigger into another fresh press.
    std::array<bool, 2U> physical_triggers{};
    // Unlike mapped actions, physical edges span the browsing/capture
    // transition. Holding the button that armed capture cannot bind itself.
    std::array<bool, SDL_GAMEPAD_BUTTON_COUNT> physical_buttons{};
    // Main-thread value-owned key holds span modal transitions and logical
    // resets. Movie commands require a release before another physical press.
    std::array<bool, SDL_SCANCODE_COUNT> movie_keys_down{};
    // Main-thread latch owns no resources. Keep a browser shortcut's entire
    // physical hold out of remapping, even after leaving the browser.
    bool browser_west_consumed = false;
    // Main-thread, value-owned release latches. Logical resets and profile
    // changes must not rearm a checkpoint-consumed physical hold.
    std::array<bool, SDL_GAMEPAD_BUTTON_COUNT> checkpoint_consumed{};
    std::array<bool, kCheckpointKeys.size()> checkpoint_keys_down{};

    void ClearStickSamples() noexcept
    {
        sticks.fill(0.0F);
    }

    [[nodiscard]] std::optional<runtime::InputEvent> TriggerEdge(const SDL_Event& event) noexcept
    {
        if (event.type != SDL_EVENT_GAMEPAD_AXIS_MOTION || !gamepad_enabled ||
            gamepad_id == 0U || event.gaxis.which != gamepad_id ||
            (event.gaxis.axis != SDL_GAMEPAD_AXIS_LEFT_TRIGGER &&
             event.gaxis.axis != SDL_GAMEPAD_AXIS_RIGHT_TRIGGER))
            return std::nullopt;
        const bool left = event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER;
        auto& down = physical_triggers[left ? 0U : 1U];
        const bool next = down ? event.gaxis.value > 13107 : event.gaxis.value >= 18022;
        if (next == down)
            return std::nullopt;
        down = next;
        return runtime::InputEvent{runtime::InputDevice::GamepadButton,
            left ? SdlInputService::kLeftTriggerCode : SdlInputService::kRightTriggerCode, next};
    }

    void ReleaseTriggers(runtime::InputTracker& input)
    {
        for (const auto code : {SdlInputService::kLeftTriggerCode, SdlInputService::kRightTriggerCode})
            if (const auto release = RemapOwned({runtime::InputDevice::GamepadButton, code, false}))
                input.ResetControl(release->device, release->code);
        ClearStickSamples();
    }

    [[nodiscard]] std::array<float, 2U> Stick(const std::size_t offset) const noexcept
    {
        const float x = sticks[offset];
        const float y = sticks[offset + 1U];
        const float length = std::hypot(x, y);
        const float dead_zone =
            static_cast<float>(input_tuning.gamepad_deadzone_percent) * 0.01F;
        if (length <= dead_zone || !(length > 0.0F))
            return {};
        const float gain = (std::min(length, 1.0F) - dead_zone) /
                           ((1.0F - dead_zone) * length);
        return {x * gain, -y * gain};
    }

    // Keep modal filtering scratch off the event-pump stack and cover the
    // entire configurable input budget. Only the populated prefix is read.
    std::array<runtime::InputEvent, runtime::InputTracker::kMaxEventsPerFrameLimit> pending{};
    std::array<bool, runtime::InputTracker::kMaxEventsPerFrameLimit> pending_removal{};

    // Main-thread ownership for the two source slots of each custom action.
    // Several slots may emit the same canonical physical control. Publish only
    // its first press and final release. Default/raw paths retain event counts.
    std::array<std::optional<runtime::InputEvent>, runtime::kLogicalInputActionCount * 2U>
        mapped_down{};

    void ClearMappedControls() noexcept { mapped_down.fill(std::nullopt); }

    [[nodiscard]] bool OwnsDestination(const runtime::InputEvent& event) const noexcept
    {
        return std::any_of(mapped_down.begin(), mapped_down.end(), [&](const auto& held) {
            return held && held->device == event.device && held->code == event.code;
        });
    }

    [[nodiscard]] std::optional<runtime::InputEvent> RemapOwned(
        const runtime::InputEvent& raw) noexcept
    {
        const auto mapped = RemapInputEvent(raw, binding_profile, uses_default_profile);
        if (!mapped || uses_default_profile)
            return mapped;
        const auto neutral = InputEventToNeutralControl(raw);
        const auto match = neutral ? FindControlInProfile(binding_profile, *neutral) : std::nullopt;
        if (!match)
            return mapped;
        const auto index = static_cast<std::size_t>(match->action) * 2U +
            (match->slot == runtime::BindingSlot::Primary ? 0U : 1U);
        auto& held = mapped_down[index];
        if (raw.pressed)
        {
            if (held)
                return std::nullopt;
            const bool already_down = OwnsDestination(*mapped);
            held = *mapped;
            return already_down ? std::nullopt : mapped;
        }
        if (!held)
            return std::nullopt;
        auto released = *held;
        held.reset();
        released.pressed = false;
        return OwnsDestination(released) ? std::nullopt : std::optional{released};
    }

    void Deliver(runtime::InputTracker& input, const runtime::InputEvent& raw)
    {
        const auto mapped = RemapOwned(raw);
        if (!mapped || input.PushEvent(*mapped))
            return;
        // Reconcile a dropped release on both paths. A held trigger generates
        // no further button edges until it crosses the opposite threshold.
        if (!raw.pressed)
            input.ResetControl(mapped->device, mapped->code);
        else if (!uses_default_profile)
            (void)RemapOwned({raw.device, raw.code, false});
    }

    void RemoveGamepadControls(runtime::InputTracker& input)
    {
        if (uses_default_profile)
        {
            input.ResetDevice(runtime::InputDevice::GamepadButton);
            return;
        }
        for (std::size_t i = 0U; i < mapped_down.size(); ++i)
        {
            if (!mapped_down[i])
                continue;
            const auto& source = ProfileSlotAt(binding_profile, i);
            if (source.device != runtime::NeutralControlDevice::GamepadButton)
                continue;
            if (const auto raw = NeutralControlToInputEvent(source, false))
            {
                if (const auto release = RemapOwned(*raw))
                    input.ResetControl(release->device, release->code);
            }
        }
        // Release unmanaged physical pad controls without resetting canonical
        // pad destinations still owned by a keyboard or mouse profile slot.
        for (const auto& binding : input.bindings().bindings())
        {
            const runtime::InputEvent release{binding.device, binding.code, false};
            if (binding.device == runtime::InputDevice::GamepadButton && !OwnsDestination(release))
                input.ResetControl(binding.device, binding.code);
        }
    }

    bool subsystem_initialized = false;
    bool gamepad_enabled = false;
    SDL_Gamepad* gamepad = nullptr;
    SDL_JoystickID gamepad_id = 0;
    runtime::InputBindingProfile binding_profile = DefaultProfile();
    runtime::InputTuningProfile input_tuning = DefaultProfile().tuning;
    bool uses_default_profile = true;
    bool pending_control_reset = false;
    bool right_mouse_down = false;
};

std::expected<SdlInputService, std::string> SdlInputService::Create(
    const SdlPlatformService& platform, const bool gamepad_enabled)
{
    if (!platform.ready())
        return std::unexpected("SDL platform service is not ready");

    auto impl = std::make_unique<Impl>();
    impl->gamepad_enabled = gamepad_enabled;
    if (!gamepad_enabled)
        return SdlInputService(std::move(impl));

    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD))
        return std::unexpected(SdlError("SDL_InitSubSystem(gamepad)"));
    impl->subsystem_initialized = true;

    // A missing or temporarily unopenable controller does not prevent keyboard/mouse startup.
    // PumpEvents retries deterministic enumeration when SDL reports a device arrival.
    impl->OpenFirstAvailable(nullptr);
    return SdlInputService(std::move(impl));
}

SdlInputService::SdlInputService(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl))
{
}

SdlInputService::~SdlInputService() = default;
SdlInputService::SdlInputService(SdlInputService&&) noexcept = default;

bool SdlInputService::SetBindingProfile(
    const runtime::InputBindingProfile& profile) noexcept
{
    if (!impl_ || !IsValidBindingProfile(profile))
        return false;
    impl_->input_tuning = profile.tuning;
    impl_->binding_profile.tuning = profile.tuning;
    if (profile.actions != impl_->binding_profile.actions)
    {
        impl_->ClearMappedControls();
        impl_->ClearStickSamples();
        impl_->binding_profile.actions = profile.actions;
        impl_->uses_default_profile = (profile.actions == DefaultProfile().actions);
        impl_->pending_control_reset = true;
    }
    return true;
}

bool SdlInputService::SetInputTuning(
    const runtime::InputTuningProfile& tuning) noexcept
{
    if (!impl_ || !IsValidInputTuning(tuning))
        return false;
    impl_->input_tuning = tuning;
    impl_->binding_profile.tuning = tuning;
    return true;
}

const runtime::InputTuningProfile& SdlInputService::InputTuning() const noexcept
{
    if (!impl_)
        return DefaultProfile().tuning;
    return impl_->input_tuning;
}

void SdlInputService::RequestControlReset() noexcept
{
    if (impl_)
        impl_->pending_control_reset = true;
}

bool SdlInputService::GamepadEnabled() const noexcept
{
    return impl_ && impl_->gamepad_enabled;
}

bool SdlInputService::CheckpointShortcutAvailable() const noexcept
{
    return impl_ && impl_->gamepad_enabled && impl_->gamepad != nullptr &&
        !FindControlInProfile(impl_->binding_profile,
            runtime::NeutralControlBinding::Gamepad(
                runtime::NeutralGamepadButton::RightStick)).has_value();
}

const runtime::InputBindingProfile& SdlInputService::BindingProfile()
    const noexcept
{
    if (!impl_)
        return DefaultProfile();
    return impl_->binding_profile;
}

std::optional<std::uint16_t> SdlInputService::KeyboardScancode(
    const runtime::NeutralKeyCode key) noexcept
{
    return NeutralKeyToSdlScancode(key);
}

InputPumpResult SdlInputService::PumpEvents(
    runtime::InputTracker& input, runtime::LogService& log, const ControlsInputMode mode,
    const bool collect_preview_pointer, const bool collect_level_browser_pointer,
    const bool allow_checkpoint_prompt)
{
    InputPumpResult result;
    if (!impl_)
        return result;
    const bool browser_collection = collect_level_browser_pointer &&
        mode == ControlsInputMode::Gameplay;
    const bool browser_reset = browser_collection && impl_->pending_control_reset;
    const bool checkpoint_mode = mode == ControlsInputMode::Checkpoint;
    bool checkpoint_disarmed = checkpoint_mode &&
        (!impl_->gamepad_enabled || impl_->gamepad == nullptr);
    if (checkpoint_disarmed)
        result.checkpoint_command = CheckpointCommand::Cancel;
    if (checkpoint_mode)
        for (std::size_t i = 0U; i < impl_->physical_buttons.size(); ++i)
            impl_->checkpoint_consumed[i] =
                impl_->checkpoint_consumed[i] || impl_->physical_buttons[i];
    if (impl_->pending_control_reset)
    {
        impl_->ClearMappedControls();
        impl_->ClearStickSamples();
        input.ResetAllControls();
        impl_->right_mouse_down = false;
        impl_->pending_control_reset = false;
    }
    if (mode != ControlsInputMode::Gameplay)
        impl_->ReleaseTriggers(input);
    // Gameplay mode defers neutral events until F2 has been ruled out for this
    // entire pump. Reuse startup scratch. Overflow drops the batch and
    // resets held controls instead of publishing a partially ordered frame.
    auto& pending = impl_->pending;
    auto& pending_removal = impl_->pending_removal;
    std::size_t pending_count = 0U;
    const bool browsing = mode == ControlsInputMode::Browsing ||
        mode == ControlsInputMode::TitleBrowsing;
    const bool lobby_mode = mode == ControlsInputMode::LobbyMenu ||
        mode == ControlsInputMode::LobbyTextEdit;
    bool suppress = browsing || lobby_mode || mode == ControlsInputMode::AgentNameEdit ||
        mode == ControlsInputMode::MovieBrowser || mode == ControlsInputMode::Capturing ||
        checkpoint_mode;
    bool disarmed = false;
    bool browser_view_disarmed = false;
    bool controls_pointer_disarmed = !browsing && !lobby_mode &&
        mode != ControlsInputMode::MovieBrowser && mode != ControlsInputMode::AgentNameEdit;
    bool preview_disarmed = !((collect_preview_pointer && mode == ControlsInputMode::Disabled) ||
        (browser_collection && !browser_reset));
    if (suppress)
    {
        impl_->ClearMappedControls();
        impl_->ClearStickSamples();
        input.ResetAllControls();
        input.ClearPointerPosition();
        impl_->right_mouse_down = false;
    }
    SDL_Event event{};
    while (SDL_PollEvent(&event))
    {
        if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST ||
            event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
        {
            checkpoint_disarmed = true;
            if (checkpoint_mode || result.checkpoint_command != CheckpointCommand::None)
                result.checkpoint_command = CheckpointCommand::Cancel;
            result.preview_pointer.reset();
            result.controls_pointer.reset();
            controls_pointer_disarmed = true;
            result.level_browser_back_key = false;
            result.level_details_toggle_pressed = false;
            result.level_browser_view_pressed = false;
            browser_view_disarmed = true;
            preview_disarmed = true;
        }
        // Reset clears held controls before fresh keys are delivered. Keep
        // the F1 marker paired with the new Confirm edge even on that pump.
        if (browser_collection && !suppress && !result.window_focus_lost && !result.quit_requested &&
            event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat &&
            event.key.scancode == SDL_SCANCODE_F1)
        {
            result.level_browser_back_key = true;
        }
        if (mode == ControlsInputMode::Gameplay && !suppress &&
            !result.window_focus_lost && !result.quit_requested &&
            event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat &&
            event.key.scancode == SDL_SCANCODE_F1 &&
            (event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_SHIFT | SDL_KMOD_GUI)) == 0U)
        {
            result.level_details_toggle_pressed = true;
        }
        if (!preview_disarmed &&
            (!result.preview_pointer || !result.preview_pointer->pressed))
        {
            if (event.type == SDL_EVENT_MOUSE_MOTION)
            {
                const auto sample = TranslatePreviewPointer(
                    event.motion.windowID, event.motion.x, event.motion.y, false);
                result.preview_pointer.reset();
                if (sample.width_pixels != 0U && sample.height_pixels != 0U)
                    result.preview_pointer = sample;
            }
            else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
            {
                const auto button = SdlMouseButtonToNeutralMouse(event.button.button);
                const auto& fire = impl_->binding_profile.actions[
                    static_cast<std::size_t>(runtime::LogicalInputAction::PrimaryFire)];
                if (button && (fire.primary == runtime::NeutralControlBinding::Mouse(*button) ||
                                  fire.secondary == runtime::NeutralControlBinding::Mouse(*button)))
                {
                    result.preview_pointer = TranslatePreviewPointer(
                        event.button.windowID, event.button.x, event.button.y, true);
                }
            }
        }
        if (!controls_pointer_disarmed &&
            result.controls_command == ControlsCommand::None &&
            result.lobby_command == LobbyCommand::None &&
            result.lobby_text_char == '\0' &&
            (!result.controls_pointer || !result.controls_pointer->pressed))
        {
            if (event.type == SDL_EVENT_MOUSE_MOTION)
            {
                const auto sample = TranslatePreviewPointer(
                    event.motion.windowID, event.motion.x, event.motion.y, false);
                if (sample.width_pixels != 0U && sample.height_pixels != 0U)
                    result.controls_pointer = sample;
            }
            else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
                     event.button.button == SDL_BUTTON_LEFT)
            {
                result.controls_pointer = TranslatePreviewPointer(
                    event.button.windowID, event.button.x, event.button.y, true);
            }
        }
        const bool screenshot_key_event = IsScreenshotKeyEvent(event);
        if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat &&
            screenshot_key_event)
        {
            result.screenshot_requested = true;
        }
        if ((event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat &&
                !screenshot_key_event) ||
            event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
        {
            result.keyboard_or_mouse_pressed = true;
        }

        if (event.type == SDL_EVENT_QUIT ||
            event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
        {
            result.quit_requested = true;
        }
        else if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST)
        {
            impl_->checkpoint_keys_down.fill(false);
            impl_->movie_keys_down.fill(false);
            impl_->ClearMappedControls();
            impl_->ClearStickSamples();
            input.ResetAllControls();
            input.ClearPointerPosition();
            impl_->right_mouse_down = false;
            result.window_focus_lost = true;
        }
        else if (impl_->gamepad_enabled &&
                 event.type == SDL_EVENT_GAMEPAD_ADDED &&
                 impl_->gamepad == nullptr)
        {
            impl_->OpenFirstAvailable(&log);
        }
        else if (impl_->gamepad_enabled &&
                 event.type == SDL_EVENT_GAMEPAD_REMOVED && impl_->gamepad != nullptr &&
                 event.gdevice.which == impl_->gamepad_id)
        {
            const SDL_JoystickID removed_id = impl_->gamepad_id;
            SDL_CloseGamepad(impl_->gamepad);
            impl_->gamepad = nullptr;
            impl_->gamepad_id = 0;
            impl_->ClearStickSamples();
            impl_->physical_triggers.fill(false);
            impl_->physical_buttons.fill(false);
            impl_->checkpoint_consumed.fill(false);
            checkpoint_disarmed = true;
            if (checkpoint_mode || result.checkpoint_command != CheckpointCommand::None)
                result.checkpoint_command = CheckpointCommand::Cancel;
            impl_->browser_west_consumed = false;
            result.level_browser_view_pressed = false;
            browser_view_disarmed = true;
            if (mode == ControlsInputMode::Gameplay && !impl_->uses_default_profile)
            {
                // Reconcile ownership in event order after modal filtering. A
                // keyboard press earlier in this pump can own the destination
                // before a pad sharing that destination is disconnected.
                if (pending_count == pending.size())
                {
                    suppress = true;
                    pending_count = 0U;
                }
                else
                    pending_removal[pending_count++] = true;
            }
            else
            {
                impl_->RemoveGamepadControls(input);
                if (mode == ControlsInputMode::Gameplay)
                {
                    auto end = std::remove_if(pending.begin(), pending.begin() + pending_count,
                        [](const runtime::InputEvent& queued) {
                            return queued.device == runtime::InputDevice::GamepadButton;
                        });
                    pending_count = static_cast<std::size_t>(end - pending.begin());
                }
            }
            log.Info("input",
                "closed removed primary SDL gamepad " + std::to_string(removed_id));
            impl_->OpenFirstAvailable(&log);
        }

        const bool fresh_key = event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat;
        bool fresh_movie_key = false;
        if ((event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) &&
            event.key.scancode >= SDL_SCANCODE_UNKNOWN &&
            event.key.scancode < SDL_SCANCODE_COUNT)
        {
            auto& held = impl_->movie_keys_down[static_cast<std::size_t>(event.key.scancode)];
            fresh_movie_key = fresh_key && !held;
            held = event.type == SDL_EVENT_KEY_DOWN;
        }
        // Modal entry clears the logical tracker. Keep the four physical
        // command keys armed only after release, even across that reset.
        CheckpointCommand checkpoint_key = CheckpointCommand::None;
        bool duplicate_checkpoint_key = false;
        if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP)
        {
            for (std::size_t i = 0U; i < kCheckpointKeys.size(); ++i)
            {
                const auto [key, command] = kCheckpointKeys[i];
                if (event.key.scancode != key)
                    continue;
                auto& held = impl_->checkpoint_keys_down[i];
                duplicate_checkpoint_key = held && event.type == SDL_EVENT_KEY_DOWN;
                if (fresh_key && !held)
                    checkpoint_key = command;
                held = event.type == SDL_EVENT_KEY_DOWN;
                break;
            }
        }
        const bool fresh_mouse = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
        bool fresh_button = false;
        bool consume_browser_west = false;
        bool consume_checkpoint_button = false;
        if ((event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ||
                event.type == SDL_EVENT_GAMEPAD_BUTTON_UP) &&
            impl_->gamepad_enabled && impl_->gamepad_id != 0U &&
            event.gbutton.which == impl_->gamepad_id &&
            event.gbutton.button < impl_->physical_buttons.size())
        {
            const bool pressed = event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
            auto& held = impl_->physical_buttons[event.gbutton.button];
            fresh_button = pressed && !held;
            held = pressed;
            auto& consumed = impl_->checkpoint_consumed[event.gbutton.button];
            if (pressed && (checkpoint_mode ||
                    result.checkpoint_command != CheckpointCommand::None))
                consumed = true;
            consume_checkpoint_button = consumed;
            if (!pressed)
                consumed = false;
            if (event.gbutton.button == SDL_GAMEPAD_BUTTON_WEST)
            {
                if (fresh_button && collect_preview_pointer && mode == ControlsInputMode::Disabled &&
                    !preview_disarmed && !suppress &&
                    !FindControlInProfile(impl_->binding_profile,
                        runtime::NeutralControlBinding::Gamepad(runtime::NeutralGamepadButton::West)))
                    result.preview_west_pressed = true;
                if (fresh_button && browser_collection && !suppress && !browser_view_disarmed &&
                    !result.window_focus_lost && !result.quit_requested)
                {
                    result.level_browser_view_pressed = true;
                    impl_->browser_west_consumed = true;
                }
                consume_browser_west = impl_->browser_west_consumed;
                if (!pressed)
                    impl_->browser_west_consumed = false;
            }
        }
        const auto trigger = impl_->TriggerEdge(event);
        if (!checkpoint_disarmed && mode == ControlsInputMode::Gameplay &&
            allow_checkpoint_prompt && fresh_button &&
            event.gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_STICK &&
            result.controls_command == ControlsCommand::None &&
            result.checkpoint_command == CheckpointCommand::None &&
            CheckpointShortcutAvailable())
        {
            result.checkpoint_command = CheckpointCommand::Open;
            suppress = true;
            // Include presses earlier in this pump whose pending gameplay
            // events are now discarded. Every hold needs a physical release.
            for (std::size_t i = 0U; i < impl_->physical_buttons.size(); ++i)
                impl_->checkpoint_consumed[i] =
                    impl_->checkpoint_consumed[i] || impl_->physical_buttons[i];
        }
        if (checkpoint_mode && !checkpoint_disarmed)
        {
            CheckpointCommand command = checkpoint_key;
            if (fresh_button)
            {
                switch (event.gbutton.button)
                {
                case SDL_GAMEPAD_BUTTON_SOUTH: command = CheckpointCommand::Save; break;
                case SDL_GAMEPAD_BUTTON_WEST: command = CheckpointCommand::Load; break;
                case SDL_GAMEPAD_BUTTON_EAST:
                case SDL_GAMEPAD_BUTTON_RIGHT_STICK: command = CheckpointCommand::Cancel; break;
                default: break;
                }
            }
            if (command != CheckpointCommand::None)
            {
                auto& chosen = result.checkpoint_command;
                if (chosen == CheckpointCommand::None)
                    chosen = command;
                else if (chosen != command)
                    chosen = CheckpointCommand::Cancel;
            }
        }
        // Direct delivery in Disabled mode must also stay disarmed until the
        // next pump, even if more input was queued after the focus event.
        if (result.window_focus_lost)
        {
            disarmed = true;
            suppress = true;
            pending_count = 0U;
            result.preview_west_pressed = false;
            result.controls_command = mode == ControlsInputMode::Capturing
                ? ControlsCommand::Cancel : ControlsCommand::None;
            result.lobby_command = LobbyCommand::None;
            result.lobby_text_char = '\0';
            result.captured_binding = {};
        }
        if (mode == ControlsInputMode::AgentNameEdit)
        {
            if (disarmed || result.quit_requested || result.window_focus_lost)
            {
                result.agent_name = {};
                continue;
            }
            if (fresh_movie_key && !screenshot_key_event)
            {
                switch (event.key.scancode)
                {
                case SDL_SCANCODE_RETURN:
                case SDL_SCANCODE_KP_ENTER: result.agent_name.Push(NameAction::Confirm); break;
                case SDL_SCANCODE_ESCAPE: result.agent_name.Push(NameAction::Cancel); break;
                case SDL_SCANCODE_BACKSPACE: result.agent_name.Push(NameAction::Erase); break;
                case SDL_SCANCODE_LEFT: result.agent_name.Push(NameAction::Left); break;
                case SDL_SCANCODE_RIGHT: result.agent_name.Push(NameAction::Right); break;
                case SDL_SCANCODE_UP: result.agent_name.Push(NameAction::Up); break;
                case SDL_SCANCODE_DOWN: result.agent_name.Push(NameAction::Down); break;
                default:
                    if (const char c = TranslateLobbyTextScancode(event.key.scancode, event.key.mod))
                        result.agent_name.Push(NameAction::Type, c);
                    break;
                }
            }
            else if (fresh_button)
            {
                switch (event.gbutton.button)
                {
                case SDL_GAMEPAD_BUTTON_DPAD_UP: result.agent_name.Push(NameAction::Up); break;
                case SDL_GAMEPAD_BUTTON_DPAD_DOWN: result.agent_name.Push(NameAction::Down); break;
                case SDL_GAMEPAD_BUTTON_DPAD_LEFT: result.agent_name.Push(NameAction::Left); break;
                case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: result.agent_name.Push(NameAction::Right); break;
                case SDL_GAMEPAD_BUTTON_WEST: result.agent_name.Push(NameAction::Erase); break;
                case SDL_GAMEPAD_BUTTON_SOUTH: result.agent_name.Push(NameAction::Insert); break;
                case SDL_GAMEPAD_BUTTON_START: result.agent_name.Push(NameAction::Confirm); break;
                case SDL_GAMEPAD_BUTTON_EAST: result.agent_name.Push(NameAction::Cancel); break;
                default: break;
                }
            }
            continue;
        }
        if (!disarmed && !screenshot_key_event &&
            result.checkpoint_command == CheckpointCommand::None &&
            (!result.controls_pointer || !result.controls_pointer->pressed) &&
            result.controls_command == ControlsCommand::None &&
            result.lobby_command == LobbyCommand::None &&
            result.lobby_text_char == '\0')
        {
            if (mode == ControlsInputMode::Gameplay && fresh_key &&
                event.key.scancode == SDL_SCANCODE_F2)
            {
                if ((event.key.mod & SDL_KMOD_SHIFT) != 0U)
                    result.lobby_command = LobbyCommand::TogglePanel;
                else
                    result.controls_command = ControlsCommand::Open;
                suppress = true;
            }
            else if (mode == ControlsInputMode::LobbyMenu && fresh_key)
            {
                switch (event.key.scancode)
                {
                case SDL_SCANCODE_F2:
                    if ((event.key.mod & SDL_KMOD_SHIFT) != 0U)
                        result.lobby_command = LobbyCommand::TogglePanel;
                    break;
                case SDL_SCANCODE_UP: result.lobby_command = LobbyCommand::Previous; break;
                case SDL_SCANCODE_DOWN: result.lobby_command = LobbyCommand::Next; break;
                case SDL_SCANCODE_RETURN:
                case SDL_SCANCODE_KP_ENTER: result.lobby_command = LobbyCommand::Primary; break;
                case SDL_SCANCODE_ESCAPE:
                case SDL_SCANCODE_BACKSPACE: result.lobby_command = LobbyCommand::Cancel; break;
                case SDL_SCANCODE_R: result.lobby_command = LobbyCommand::ReadyToggle; break;
                case SDL_SCANCODE_F5: result.lobby_command = LobbyCommand::StartMatch; break;
                case SDL_SCANCODE_DELETE: result.lobby_command = LobbyCommand::Leave; break;
                default: break;
                }
            }
            else if (mode == ControlsInputMode::LobbyMenu && fresh_button)
            {
                switch (event.gbutton.button)
                {
                case SDL_GAMEPAD_BUTTON_DPAD_UP: result.lobby_command = LobbyCommand::Previous; break;
                case SDL_GAMEPAD_BUTTON_DPAD_DOWN: result.lobby_command = LobbyCommand::Next; break;
                case SDL_GAMEPAD_BUTTON_SOUTH: result.lobby_command = LobbyCommand::Primary; break;
                case SDL_GAMEPAD_BUTTON_EAST: result.lobby_command = LobbyCommand::Cancel; break;
                case SDL_GAMEPAD_BUTTON_WEST: result.lobby_command = LobbyCommand::ReadyToggle; break;
                case SDL_GAMEPAD_BUTTON_START: result.lobby_command = LobbyCommand::StartMatch; break;
                default: break;
                }
            }
            else if (mode == ControlsInputMode::LobbyTextEdit && fresh_key)
            {
                if (event.key.scancode == SDL_SCANCODE_F2 &&
                    (event.key.mod & SDL_KMOD_SHIFT) != 0U)
                {
                    result.lobby_command = LobbyCommand::TogglePanel;
                }
                else if (event.key.scancode == SDL_SCANCODE_RETURN ||
                         event.key.scancode == SDL_SCANCODE_KP_ENTER)
                {
                    result.lobby_command = LobbyCommand::Primary;
                }
                else if (event.key.scancode == SDL_SCANCODE_ESCAPE)
                {
                    result.lobby_command = LobbyCommand::Cancel;
                }
                else if (event.key.scancode == SDL_SCANCODE_BACKSPACE)
                {
                    result.lobby_command = LobbyCommand::Backspace;
                }
                else
                {
                    const char ch =
                        TranslateLobbyTextScancode(event.key.scancode, event.key.mod);
                    if (ch != '\0')
                        result.lobby_text_char = ch;
                }
            }
            else if (mode == ControlsInputMode::LobbyTextEdit && fresh_button)
            {
                switch (event.gbutton.button)
                {
                case SDL_GAMEPAD_BUTTON_SOUTH: result.lobby_command = LobbyCommand::Primary; break;
                case SDL_GAMEPAD_BUTTON_EAST: result.lobby_command = LobbyCommand::Cancel; break;
                default: break;
                }
            }
            else if (browsing && fresh_key)
            {
                switch (event.key.scancode)
                {
                case SDL_SCANCODE_F3:
                    if (mode == ControlsInputMode::TitleBrowsing && fresh_movie_key)
                        result.controls_command = ControlsCommand::Movies;
                    break;
                case SDL_SCANCODE_F2:
                case SDL_SCANCODE_ESCAPE: result.controls_command = ControlsCommand::Close; break;
                case SDL_SCANCODE_UP: result.controls_command = ControlsCommand::Previous; break;
                case SDL_SCANCODE_DOWN: result.controls_command = ControlsCommand::Next; break;
                case SDL_SCANCODE_LEFT:
                case SDL_SCANCODE_RIGHT: result.controls_command = ControlsCommand::OtherColumn; break;
                case SDL_SCANCODE_TAB: result.controls_command = ControlsCommand::OtherSlot; break;
                case SDL_SCANCODE_RETURN: result.controls_command = ControlsCommand::Capture; break;
                case SDL_SCANCODE_DELETE: result.controls_command = ControlsCommand::Clear; break;
                case SDL_SCANCODE_LEFTBRACKET:
                case SDL_SCANCODE_RIGHTBRACKET:
                    result.controls_command = ControlsCommand::OtherPage;
                    break;
                case SDL_SCANCODE_F8: result.controls_command = ControlsCommand::Save; break;
                case SDL_SCANCODE_F9: result.controls_command = ControlsCommand::Defaults; break;
                default: break;
                }
            }
            else if (browsing && fresh_button)
            {
                // Physical commands keep the editor reachable even if the
                // draft clears a gameplay binding. During capture every
                // button still goes through the ordinary binding path below.
                switch (event.gbutton.button)
                {
                case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
                    if (mode == ControlsInputMode::TitleBrowsing)
                        result.controls_command = ControlsCommand::Movies;
                    break;
                case SDL_GAMEPAD_BUTTON_DPAD_UP:
                    result.controls_command = ControlsCommand::Previous;
                    break;
                case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
                    result.controls_command = ControlsCommand::Next;
                    break;
                case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
                case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
                    result.controls_command = ControlsCommand::OtherColumn;
                    break;
                case SDL_GAMEPAD_BUTTON_NORTH:
                    result.controls_command = ControlsCommand::OtherSlot;
                    break;
                case SDL_GAMEPAD_BUTTON_SOUTH:
                    result.controls_command = ControlsCommand::Capture;
                    break;
                case SDL_GAMEPAD_BUTTON_EAST:
                    result.controls_command = ControlsCommand::Close;
                    break;
                case SDL_GAMEPAD_BUTTON_WEST:
                    result.controls_command = ControlsCommand::Clear;
                    break;
                case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
                    result.controls_command = ControlsCommand::OtherPage;
                    break;
                case SDL_GAMEPAD_BUTTON_START:
                    result.controls_command = ControlsCommand::Save;
                    break;
                default: break;
                }
            }
            else if (mode == ControlsInputMode::MovieBrowser && fresh_movie_key)
            {
                switch (event.key.scancode)
                {
                case SDL_SCANCODE_UP: result.controls_command = ControlsCommand::Previous; break;
                case SDL_SCANCODE_DOWN: result.controls_command = ControlsCommand::Next; break;
                case SDL_SCANCODE_LEFT:
                case SDL_SCANCODE_PAGEUP: result.controls_command = ControlsCommand::MoviePagePrevious; break;
                case SDL_SCANCODE_RIGHT:
                case SDL_SCANCODE_PAGEDOWN: result.controls_command = ControlsCommand::MoviePageNext; break;
                case SDL_SCANCODE_RETURN: result.controls_command = ControlsCommand::Capture; break;
                case SDL_SCANCODE_ESCAPE:
                case SDL_SCANCODE_F2:
                case SDL_SCANCODE_BACKSPACE:
                case SDL_SCANCODE_F3: result.controls_command = ControlsCommand::Close; break;
                default: break;
                }
            }
            else if (mode == ControlsInputMode::MovieBrowser && fresh_button)
            {
                switch (event.gbutton.button)
                {
                case SDL_GAMEPAD_BUTTON_DPAD_UP: result.controls_command = ControlsCommand::Previous; break;
                case SDL_GAMEPAD_BUTTON_DPAD_DOWN: result.controls_command = ControlsCommand::Next; break;
                case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
                case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
                    result.controls_command = ControlsCommand::MoviePagePrevious; break;
                case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
                case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
                    result.controls_command = ControlsCommand::MoviePageNext; break;
                case SDL_GAMEPAD_BUTTON_SOUTH: result.controls_command = ControlsCommand::Capture; break;
                case SDL_GAMEPAD_BUTTON_EAST: result.controls_command = ControlsCommand::Close; break;
                default: break;
                }
            }
            else if (mode == ControlsInputMode::Capturing &&
                     (fresh_key || fresh_mouse || fresh_button || (trigger && trigger->pressed)))
            {
                if (fresh_key && (event.key.scancode == SDL_SCANCODE_ESCAPE ||
                                    event.key.scancode == SDL_SCANCODE_F2))
                    result.controls_command = ControlsCommand::Cancel;
                else
                {
                    const auto raw = trigger ? trigger : TranslateInputEvent(event, impl_->gamepad_id);
                    const auto binding = raw ? InputEventToNeutralControl(*raw) : std::nullopt;
                    result.controls_command = binding ? ControlsCommand::Bind : ControlsCommand::Unsupported;
                    if (binding)
                        result.captured_binding = *binding;
                }
            }
        }
        if (result.controls_command != ControlsCommand::None ||
            result.lobby_command != LobbyCommand::None ||
            result.lobby_text_char != '\0')
            result.controls_pointer.reset();
        if (suppress || consume_browser_west || consume_checkpoint_button ||
            (allow_checkpoint_prompt && duplicate_checkpoint_key))
            continue;

        if (event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION)
        {
            if (mode != ControlsInputMode::Gameplay || !impl_->gamepad_enabled ||
                impl_->gamepad_id == 0U || event.gaxis.which != impl_->gamepad_id)
                continue;
            const auto axis = static_cast<SDL_GamepadAxis>(event.gaxis.axis);
            if (axis >= SDL_GAMEPAD_AXIS_LEFTX && axis <= SDL_GAMEPAD_AXIS_RIGHTY)
            {
                const float value = static_cast<float>(event.gaxis.value);
                impl_->sticks[static_cast<std::size_t>(axis)] =
                    value / (value < 0.0F ? 32768.0F : 32767.0F);
            }
            if (!trigger)
                continue;
        }

        std::optional<runtime::PointerPositionQ16> pointer_position;
        if (event.type == SDL_EVENT_MOUSE_MOTION)
        {
            constexpr float kMaxMouseDeltaPerEvent = 250.0F;
            if (std::isfinite(event.motion.xrel))
            {
                result.mouse_delta_x += std::clamp(
                    event.motion.xrel, -kMaxMouseDeltaPerEvent, kMaxMouseDeltaPerEvent);
            }
            if (std::isfinite(event.motion.yrel))
            {
                result.mouse_delta_y += std::clamp(
                    event.motion.yrel, -kMaxMouseDeltaPerEvent, kMaxMouseDeltaPerEvent);
            }
            pointer_position = TranslatePointerPosition(
                event.motion.windowID, event.motion.x, event.motion.y);
        }
        else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                 event.type == SDL_EVENT_MOUSE_BUTTON_UP)
        {
            if (event.button.button == SDL_BUTTON_RIGHT)
                impl_->right_mouse_down = (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
            pointer_position = TranslatePointerPosition(
                event.button.windowID, event.button.x, event.button.y);
        }
        if (pointer_position)
        {
            const auto sampled = input.SetPointerPosition(*pointer_position);
            (void)sampled;
        }

        if (!screenshot_key_event)
        {
            if (const auto translated =
                    trigger ? trigger : TranslateInputEvent(event, impl_->gamepad_id))
            {
                if (mode == ControlsInputMode::Gameplay)
                {
                    if (pending_count == pending.size())
                    {
                        suppress = true;
                        pending_count = 0U;
                    }
                    else
                    {
                        pending_removal[pending_count] = false;
                        pending[pending_count++] = *translated;
                    }
                }
                else
                {
                    impl_->Deliver(input, *translated);
                }
            }
        }
    }
    if (suppress)
    {
        if (browser_collection)
        {
            result.preview_pointer.reset();
            result.level_browser_back_key = false;
            result.level_browser_view_pressed = false;
        }
        impl_->ClearMappedControls();
        impl_->ClearStickSamples();
        input.ResetAllControls();
        input.ClearPointerPosition();
        impl_->right_mouse_down = false;
        result.mouse_delta_x = 0.0F;
        result.mouse_delta_y = 0.0F;
        result.keyboard_or_mouse_pressed = false;
    }
    else
    {
        for (std::size_t i = 0U; i < pending_count; ++i)
        {
            if (pending_removal[i])
            {
                impl_->RemoveGamepadControls(input);
                continue;
            }
            impl_->Deliver(input, pending[i]);
        }
        const float mouse_scale =
            static_cast<float>(impl_->input_tuning.mouse_sensitivity_percent) * 0.01F;
        result.mouse_delta_x *= mouse_scale;
        if (result.mouse_delta_y != 0.0F)
        {
            result.mouse_delta_y *= mouse_scale *
                (impl_->input_tuning.mouse_invert_y ? -1.0F : 1.0F);
        }
    }
    if (!suppress && mode == ControlsInputMode::Gameplay)
    {
        const std::size_t move_offset = impl_->input_tuning.gamepad_swap_sticks ? 2U : 0U;
        const std::size_t look_offset = impl_->input_tuning.gamepad_swap_sticks ? 0U : 2U;
        const auto move = impl_->Stick(move_offset);
        const auto look = impl_->Stick(look_offset);
        const float look_scale =
            static_cast<float>(impl_->input_tuning.gamepad_look_sensitivity_percent) * 0.01F;
        result.move_x = move[0U];
        result.move_y = move[1U];
        result.look_x = look[0U] * look_scale;
        result.look_y = look[1U] == 0.0F
            ? 0.0F
            : look[1U] * look_scale * (impl_->input_tuning.gamepad_invert_y ? -1.0F : 1.0F);
    }
    result.right_mouse_held = impl_->right_mouse_down;
    return result;
}
} // namespace omega::app
