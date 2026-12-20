#pragma once

#include <SDL3/SDL.h>

#include <optional>
#include <string>

namespace omega::test
{
// Attach before app creation and restore SDL hints after app destruction.
struct VirtualPadFixture final
{
    std::optional<std::string> previous_filter{};
    std::optional<std::string> previous_background{};
    SDL_JoystickID id = 0U;
    bool initialized = false;

    VirtualPadFixture()
    {
        if (const char* value = SDL_GetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT))
            previous_filter = value;
        if (const char* value = SDL_GetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS))
            previous_background = value;
        SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT,
            "0xF00D/0x0001", SDL_HINT_OVERRIDE);
        SDL_SetHintWithPriority(
            SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1", SDL_HINT_OVERRIDE);
        initialized = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
        if (!initialized)
            return;
        SDL_VirtualJoystickDesc desc{};
        SDL_INIT_INTERFACE(&desc);
        desc.type = static_cast<Uint16>(SDL_JOYSTICK_TYPE_GAMEPAD);
        desc.vendor_id = static_cast<Uint16>(0xF00DU);
        desc.product_id = static_cast<Uint16>(0x0001U);
        desc.naxes = static_cast<Uint16>(SDL_GAMEPAD_AXIS_COUNT);
        desc.nbuttons = static_cast<Uint16>(SDL_GAMEPAD_BUTTON_COUNT);
        desc.name = "OpenOmega test gamepad";
        id = SDL_AttachVirtualJoystick(&desc);
    }

    VirtualPadFixture(const VirtualPadFixture&) = delete;
    VirtualPadFixture& operator=(const VirtualPadFixture&) = delete;

    ~VirtualPadFixture()
    {
        if (SDL_WasInit(SDL_INIT_GAMEPAD) != 0U)
        {
            if (id != 0U && SDL_IsJoystickVirtual(id))
                SDL_DetachVirtualJoystick(id);
            if (initialized)
                SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
        }
        if (previous_filter)
        {
            SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT,
                previous_filter->c_str(), SDL_HINT_OVERRIDE);
        }
        else
        {
            SDL_ResetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT);
        }
        if (previous_background)
        {
            SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,
                previous_background->c_str(), SDL_HINT_OVERRIDE);
        }
        else
        {
            SDL_ResetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS);
        }
    }
};
} // namespace omega::test
