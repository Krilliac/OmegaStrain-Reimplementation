#include "sdl_input_service.h"

#include "sdl_platform_service.h"

#include "omega/runtime/input_tracker.h"
#include "omega/runtime/log_service.h"

#include <SDL3/SDL.h>

#include <algorithm>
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

[[nodiscard]] bool IsValidBindingProfile(
    const runtime::InputBindingProfile& profile) noexcept
{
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
    case runtime::NeutralGamepadButton::LeftTrigger:
    case runtime::NeutralGamepadButton::RightTrigger:
        return std::nullopt;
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

    bool subsystem_initialized = false;
    bool gamepad_enabled = false;
    SDL_Gamepad* gamepad = nullptr;
    SDL_JoystickID gamepad_id = 0;
    runtime::InputBindingProfile binding_profile = DefaultProfile();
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
    if (profile != impl_->binding_profile)
    {
        impl_->binding_profile = profile;
        impl_->uses_default_profile = (profile == DefaultProfile());
        impl_->pending_control_reset = true;
    }
    return true;
}

const runtime::InputBindingProfile& SdlInputService::BindingProfile()
    const noexcept
{
    if (!impl_)
        return DefaultProfile();
    return impl_->binding_profile;
}

InputPumpResult SdlInputService::PumpEvents(
    runtime::InputTracker& input, runtime::LogService& log)
{
    InputPumpResult result;
    if (!impl_)
        return result;
    if (impl_->pending_control_reset)
    {
        input.ResetAllControls();
        impl_->right_mouse_down = false;
        impl_->pending_control_reset = false;
    }
    SDL_Event event{};
    while (SDL_PollEvent(&event))
    {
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
            input.ResetDevice(runtime::InputDevice::GamepadButton);
            log.Info("input",
                "closed removed primary SDL gamepad " + std::to_string(removed_id));
            impl_->OpenFirstAvailable(&log);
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
                    TranslateInputEvent(event, impl_->gamepad_id))
            {
                if (const auto remapped = RemapInputEvent(
                        *translated, impl_->binding_profile,
                        impl_->uses_default_profile))
                {
                    const auto accepted = input.PushEvent(*remapped);
                    (void)accepted;
                }
            }
        }
    }
    result.right_mouse_held = impl_->right_mouse_down;
    return result;
}
} // namespace omega::app
