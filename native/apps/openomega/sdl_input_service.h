#pragma once

#include "omega/runtime/input_bindings.h"

#include <expected>
#include <memory>
#include <string>

namespace omega::runtime
{
class InputTracker;
class LogService;
}

namespace omega::app
{
class SdlPlatformService;

struct InputPumpResult
{
    bool quit_requested = false;
    // True only when this pump consumed a fresh physical keyboard or mouse
    // button press. Releases, key-repeat events, pointer motion, and gamepad
    // events never set this app-layer modal-input signal.
    bool keyboard_or_mouse_pressed = false;
    // True only for one fresh, non-repeat F12 key-down. The reserved
    // application command is not forwarded to InputTracker and does not count
    // as modal keyboard input, so taking a screenshot cannot skip a movie or
    // activate a menu item.
    bool screenshot_requested = false;
    // Per-pump accumulated relative pointer motion (clamped per event to [-250, 250],
    // ignoring non-finite values). Motion events never set keyboard_or_mouse_pressed.
    float mouse_delta_x = 0.0F;
    float mouse_delta_y = 0.0F;
    // Physical right mouse button held state after draining this pump's SDL events.
    bool right_mouse_held = false;
    // True when SDL_EVENT_WINDOW_FOCUS_LOST was observed during this pump.
    bool window_focus_lost = false;
};

// Non-hot-reloadable main-thread SDL event owner with opt-in primary-gamepad
// support. This leaf borrows the process-global platform lifetime, which must
// outlive it.
class SdlInputService final
{
public:
    // [main thread, startup] Keyboard/mouse-only construction is the default and
    // does not initialize SDL's gamepad subsystem. When explicitly enabled, the
    // service initializes that subsystem and selects the first openable attached
    // gamepad. Having no attached or openable gamepad is not a startup failure.
    [[nodiscard]] static std::expected<SdlInputService, std::string> Create(
        const SdlPlatformService& platform, bool gamepad_enabled = false);

    // [main thread, before the platform service is destroyed]
    ~SdlInputService();
    SdlInputService(SdlInputService&&) noexcept;
    SdlInputService& operator=(SdlInputService&&) noexcept = delete;
    SdlInputService(const SdlInputService&) = delete;
    SdlInputService& operator=(const SdlInputService&) = delete;

    // [main thread] Validates and activates a neutral input binding profile.
    // Fails closed without modifying the active profile if any binding is
    // invalid, if any two bound slots conflict, or if this service was moved from.
    [[nodiscard]] bool SetBindingProfile(
        const runtime::InputBindingProfile& profile) noexcept;

    // [main thread] Returns the currently active validated input binding profile
    // (initialized to DefaultInputBindingProfile()).
    [[nodiscard]] const runtime::InputBindingProfile& BindingProfile() const noexcept;

    // [main thread] Owns the SDL event queue, translating neutral controls into the borrowed
    // tracker. OmegaApp owns frame closure and quit-action policy.
    [[nodiscard]] InputPumpResult PumpEvents(
        runtime::InputTracker& input, runtime::LogService& log);

private:
    struct Impl;
    explicit SdlInputService(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};
} // namespace omega::app
