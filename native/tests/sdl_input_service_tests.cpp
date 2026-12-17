#include "sdl_input_service.h"
#include "sdl_platform_service.h"

#include "omega/runtime/input_bindings.h"
#include "omega/runtime/input_tracker.h"
#include "omega/runtime/log_service.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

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

constexpr std::uint32_t kKeyboardAction = 10U;
constexpr std::uint32_t kMouseAction = 20U;
constexpr std::uint32_t kGamepadAction = 30U;
constexpr std::uint16_t kKeyboardCode = static_cast<std::uint16_t>(SDL_SCANCODE_A);
constexpr std::uint16_t kMouseCode = static_cast<std::uint16_t>(SDL_BUTTON_LEFT);
constexpr std::uint16_t kGamepadCode =
    static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_SOUTH);

[[nodiscard]] SDL_JoystickID AttachVirtualGamepad(const char* name)
{
    SDL_VirtualJoystickDesc descriptor;
    SDL_INIT_INTERFACE(&descriptor);
    descriptor.type = static_cast<Uint16>(SDL_JOYSTICK_TYPE_GAMEPAD);
    descriptor.vendor_id = static_cast<Uint16>(0xF00DU);
    descriptor.product_id = static_cast<Uint16>(0x0001U);
    descriptor.naxes = static_cast<Uint16>(SDL_GAMEPAD_AXIS_COUNT);
    descriptor.nbuttons = static_cast<Uint16>(SDL_GAMEPAD_BUTTON_COUNT);
    descriptor.name = name;
    return SDL_AttachVirtualJoystick(&descriptor);
}

[[nodiscard]] bool PushEvent(SDL_Event event)
{
    return SDL_PushEvent(&event);
}

[[nodiscard]] bool PushKey(const bool down, const bool repeat = false,
    const SDL_Scancode scancode = SDL_SCANCODE_A)
{
    SDL_Event event{};
    event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    event.key.scancode = scancode;
    event.key.down = down;
    event.key.repeat = repeat;
    return PushEvent(event);
}

[[nodiscard]] bool PushMouseButton(const bool down,
    const SDL_WindowID window_id = 0U, const float x = 0.0F,
    const float y = 0.0F, const Uint8 button = SDL_BUTTON_LEFT)
{
    SDL_Event event{};
    event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.windowID = window_id;
    event.button.button = button;
    event.button.down = down;
    event.button.x = x;
    event.button.y = y;
    return PushEvent(event);
}

[[nodiscard]] bool PushMouseMotion(const SDL_WindowID window_id,
    const float x, const float y, const float xrel = 0.0F, const float yrel = 0.0F)
{
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.windowID = window_id;
    event.motion.x = x;
    event.motion.y = y;
    event.motion.xrel = xrel;
    event.motion.yrel = yrel;
    return PushEvent(event);
}

[[nodiscard]] bool PushGamepadButton(
    const SDL_JoystickID id, const bool down)
{
    SDL_Event event{};
    event.type = down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
    event.gbutton.which = id;
    event.gbutton.button = static_cast<Uint8>(SDL_GAMEPAD_BUTTON_SOUTH);
    event.gbutton.down = down;
    return PushEvent(event);
}

[[nodiscard]] bool SetVirtualButton(const SDL_JoystickID id, const bool down,
    const SDL_GamepadButton button = SDL_GAMEPAD_BUTTON_SOUTH)
{
    SDL_Gamepad* gamepad = SDL_GetGamepadFromID(id);
    if (gamepad == nullptr)
        return false;
    SDL_Joystick* joystick = SDL_GetGamepadJoystick(gamepad);
    return joystick != nullptr &&
           SDL_SetJoystickVirtualButton(joystick, button, down);
}

[[nodiscard]] bool HasLogMessage(const omega::runtime::RingLogSink& sink,
    const std::string_view fragment)
{
    const auto records = sink.Snapshot();
    return std::ranges::any_of(records,
        [fragment](const omega::runtime::LogRecord& record) {
            return record.message.find(fragment) != std::string::npos;
        });
}
} // namespace

int main()
{
    using omega::app::SdlInputService;
    using omega::runtime::InputBinding;
    using omega::runtime::InputBindingTable;
    using omega::runtime::InputDevice;
    using omega::runtime::InputTracker;
    using omega::runtime::LogService;
    using omega::runtime::LogServiceConfig;
    using omega::runtime::PointerPositionQ16;
    using omega::runtime::RingLogSink;

    static_assert(std::is_move_constructible_v<SdlInputService>);
    static_assert(!std::is_move_assignable_v<SdlInputService>);
    static_assert(!std::is_copy_constructible_v<SdlInputService>);

    Check(SDL_SetHintWithPriority(
              SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1", SDL_HINT_OVERRIDE),
        "background gamepad events are enabled for the headless test");
    Check(SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT,
              "0xF00D/0x0001", SDL_HINT_OVERRIDE),
        "the test excludes non-fixture gamepads");
    Check(SDL_SetHintWithPriority(
              SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE),
        "the pointer fixture selects SDL's headless video driver");

    auto platform = omega::app::SdlPlatformService::Create();
    Check(platform.has_value(), "the SDL process-global runtime initializes");
    if (!platform)
    {
        std::cerr << platform.error() << '\n';
        return 1;
    }

    Check(SDL_InitSubSystem(SDL_INIT_VIDEO),
        "the pointer fixture initializes SDL's video subsystem");
    SDL_Window* pointer_window = SDL_CreateWindow(
        "Omega pointer input fixture", 800, 600,
        SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE |
            SDL_WINDOW_HIGH_PIXEL_DENSITY);
    Check(pointer_window != nullptr,
        "the pointer fixture creates a hidden resizable window");
    if (pointer_window == nullptr)
        return 1;
    const SDL_WindowID pointer_window_id = SDL_GetWindowID(pointer_window);
    Check(pointer_window_id != 0U,
        "the pointer fixture exposes a stable SDL window identifier");

    Check((SDL_WasInit(SDL_INIT_GAMEPAD) & SDL_INIT_GAMEPAD) == 0U,
        "the process-global platform does not initialize the gamepad subsystem");
    {
        auto keyboard_mouse_only = SdlInputService::Create(*platform);
        Check(keyboard_mouse_only.has_value(),
            "default input construction succeeds before any gamepad subsystem owner exists");
        Check((SDL_WasInit(SDL_INIT_GAMEPAD) & SDL_INIT_GAMEPAD) == 0U,
            "default input construction does not initialize the gamepad subsystem");
    }
    Check((SDL_WasInit(SDL_INIT_GAMEPAD) & SDL_INIT_GAMEPAD) == 0U,
        "default input teardown leaves the gamepad subsystem uninitialized");

    Check(SDL_InitSubSystem(SDL_INIT_GAMEPAD),
        "the test fixture holds a gamepad-subsystem reference");

    {
        auto no_controller = SdlInputService::Create(*platform, true);
        Check(no_controller.has_value(),
            "explicit gamepad opt-in tolerates no attached controller");
    }

    const SDL_JoystickID first_attached = AttachVirtualGamepad("Omega virtual gamepad A");
    const SDL_JoystickID second_attached = AttachVirtualGamepad("Omega virtual gamepad B");
    Check(first_attached != 0 && second_attached != 0 && first_attached != second_attached,
        "two distinct virtual gamepads attach");
    SDL_UpdateJoysticks();

    int gamepad_count = 0;
    SDL_JoystickID* gamepad_ids = SDL_GetGamepads(&gamepad_count);
    Check(gamepad_ids != nullptr && gamepad_count == 2,
        "the fixture exposes exactly two gamepads");
    if (gamepad_ids == nullptr || gamepad_count != 2)
    {
        SDL_free(gamepad_ids);
        if (first_attached != 0)
            (void)SDL_DetachVirtualJoystick(first_attached);
        if (second_attached != 0)
            (void)SDL_DetachVirtualJoystick(second_attached);
        SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
        return 1;
    }
    const SDL_JoystickID primary_id = gamepad_ids[0];
    const SDL_JoystickID secondary_id = gamepad_ids[1];
    SDL_free(gamepad_ids);
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

    auto ring = RingLogSink::Create(32U);
    Check(ring.has_value(), "the input test log ring initializes");
    if (!ring)
        return 1;
    LogServiceConfig log_config;
    log_config.sinks.push_back(ring->get());
    auto created_log = LogService::Create(std::move(log_config));
    Check(created_log.has_value(), "the input test log service initializes");
    if (!created_log)
        return 1;
    LogService log = std::move(*created_log);

    constexpr std::array bindings = {
        InputBinding{.device = InputDevice::Keyboard,
            .code = kKeyboardCode,
            .action = kKeyboardAction},
        InputBinding{.device = InputDevice::MouseButton,
            .code = kMouseCode,
            .action = kMouseAction},
        InputBinding{.device = InputDevice::GamepadButton,
            .code = kGamepadCode,
            .action = kGamepadAction},
    };
    auto table = InputBindingTable::FromBindings(bindings);
    Check(table.has_value(), "the input test binding table initializes");
    if (!table)
        return 1;
    auto created_tracker = InputTracker::Create(std::move(*table), 64U);
    Check(created_tracker.has_value(), "the input test tracker initializes");
    if (!created_tracker)
        return 1;
    InputTracker tracker = std::move(*created_tracker);

    {
        auto keyboard_mouse_only = SdlInputService::Create(*platform);
        Check(keyboard_mouse_only.has_value(),
            "default input construction remains keyboard/mouse only");
        if (!keyboard_mouse_only)
            return 1;
        Check(SDL_GetGamepadFromID(primary_id) == nullptr &&
                  SDL_GetGamepadFromID(secondary_id) == nullptr,
            "default input construction does not open an attached gamepad");
        Check(PushKey(true) && PushMouseButton(true),
            "keyboard and mouse presses enter the default input queue");
        const auto keyboard_mouse_press_pump =
            keyboard_mouse_only->PumpEvents(tracker, log);
        Check(keyboard_mouse_press_pump.keyboard_or_mouse_pressed &&
                  !keyboard_mouse_press_pump.quit_requested,
            "fresh keyboard and mouse downs publish the app-layer modal-input signal");
        const auto keyboard_mouse_pressed = tracker.EndFrame();
        Check(keyboard_mouse_pressed.IsHeld(kKeyboardAction) &&
                  keyboard_mouse_pressed.IsHeld(kMouseAction) &&
                  !keyboard_mouse_pressed.IsHeld(kGamepadAction),
            "default input accepts keyboard and mouse while gamepad stays disabled");
        Check(PushKey(false) && PushMouseButton(false),
            "keyboard and mouse releases enter the default input queue");
        const auto keyboard_mouse_release_pump =
            keyboard_mouse_only->PumpEvents(tracker, log);
        Check(!keyboard_mouse_release_pump.keyboard_or_mouse_pressed,
            "keyboard and mouse releases do not publish the modal-input signal");
        const auto keyboard_mouse_released = tracker.EndFrame();
        Check(!keyboard_mouse_released.IsHeld(kKeyboardAction) &&
                  !keyboard_mouse_released.IsHeld(kMouseAction),
            "default keyboard and mouse releases reconcile normally");

        Check(PushKey(true, true),
            "a repeated key-down enters the default input queue");
        const auto repeated_key_pump =
            keyboard_mouse_only->PumpEvents(tracker, log);
        const auto repeated_key = tracker.EndFrame();
        Check(!repeated_key_pump.keyboard_or_mouse_pressed &&
                  !repeated_key_pump.screenshot_requested &&
                  !repeated_key.IsHeld(kKeyboardAction) &&
                  repeated_key.accepted_event_count() == 0U,
            "key repeat is neither a digital edge nor an app-layer modal-input press");

        Check(PushKey(true, false, SDL_SCANCODE_F12),
            "a fresh F12 key-down enters the default input queue");
        const auto screenshot_press_pump =
            keyboard_mouse_only->PumpEvents(tracker, log);
        const auto screenshot_press = tracker.EndFrame();
        Check(screenshot_press_pump.screenshot_requested &&
                  !screenshot_press_pump.keyboard_or_mouse_pressed &&
                  !screenshot_press_pump.quit_requested &&
                  screenshot_press.accepted_event_count() == 0U &&
                  screenshot_press.rejected_event_count() == 0U,
            "fresh F12 publishes only the reserved screenshot request");

        Check(PushKey(true, true, SDL_SCANCODE_F12),
            "a repeated F12 key-down enters the default input queue");
        const auto screenshot_repeat_pump =
            keyboard_mouse_only->PumpEvents(tracker, log);
        const auto screenshot_repeat = tracker.EndFrame();
        Check(!screenshot_repeat_pump.screenshot_requested &&
                  !screenshot_repeat_pump.keyboard_or_mouse_pressed &&
                  screenshot_repeat.accepted_event_count() == 0U &&
                  screenshot_repeat.rejected_event_count() == 0U,
            "F12 repeat is neither a screenshot request nor ordinary input");

        Check(PushKey(false, false, SDL_SCANCODE_F12),
            "an F12 release enters the default input queue");
        const auto screenshot_release_pump =
            keyboard_mouse_only->PumpEvents(tracker, log);
        const auto screenshot_release = tracker.EndFrame();
        Check(!screenshot_release_pump.screenshot_requested &&
                  !screenshot_release_pump.keyboard_or_mouse_pressed &&
                  screenshot_release.accepted_event_count() == 0U &&
                  screenshot_release.rejected_event_count() == 0U,
            "F12 release remains isolated from the logical input tracker");

        Check(PushMouseMotion(pointer_window_id, 200.0F, 150.0F),
            "absolute mouse motion enters the default input queue");
        const auto mouse_motion_pump =
            keyboard_mouse_only->PumpEvents(tracker, log);
        Check(!mouse_motion_pump.keyboard_or_mouse_pressed,
            "mouse motion does not publish the modal-input signal");
        const auto mouse_motion = tracker.EndFrame();
        Check(mouse_motion.pointer_position() ==
                  PointerPositionQ16{.x = 16'384U, .y = 16'384U} &&
                  mouse_motion.accepted_event_count() == 0U &&
                  mouse_motion.rejected_event_count() == 0U,
            "default input publishes normalized absolute motion without consuming the digital-event budget");

        (void)keyboard_mouse_only->PumpEvents(tracker, log);
        const auto mouse_motion_persisted = tracker.EndFrame();
        Check(mouse_motion_persisted.pointer_position() ==
                  PointerPositionQ16{.x = 16'384U, .y = 16'384U},
            "absolute pointer position persists until replaced or cleared");

        const bool resized = SDL_SetWindowSize(pointer_window, 400, 200) &&
                             SDL_SyncWindow(pointer_window);
        int resized_width = 0;
        int resized_height = 0;
        Check(resized &&
                  SDL_GetWindowSize(
                      pointer_window, &resized_width, &resized_height) &&
                  resized_width == 400 && resized_height == 200,
            "the pointer fixture synchronously resizes its logical window");
        Check(PushMouseMotion(pointer_window_id, 200.0F, 100.0F),
            "motion after resize enters the SDL queue");
        (void)keyboard_mouse_only->PumpEvents(tracker, log);
        const auto resized_motion = tracker.EndFrame();
        Check(resized_motion.pointer_position() ==
                  PointerPositionQ16{.x = 32'768U, .y = 32'768U},
            "normalization uses the window's current logical size");

        Check(PushMouseMotion(pointer_window_id, -10.0F, 300.0F),
            "out-of-window absolute motion enters the SDL queue");
        (void)keyboard_mouse_only->PumpEvents(tracker, log);
        const auto clamped_motion = tracker.EndFrame();
        Check(clamped_motion.pointer_position() ==
                  PointerPositionQ16{.x = 0U, .y = 65'536U},
            "finite absolute coordinates clamp to the complete normalized extent");

        Check(PushMouseButton(true, pointer_window_id, 300.0F, 50.0F),
            "a positioned mouse press enters the SDL queue");
        const auto positioned_button_pump =
            keyboard_mouse_only->PumpEvents(tracker, log);
        Check(positioned_button_pump.keyboard_or_mouse_pressed,
            "a positioned mouse down publishes the modal-input signal");
        const auto positioned_button = tracker.EndFrame();
        Check(positioned_button.pointer_position() ==
                  PointerPositionQ16{.x = 49'152U, .y = 16'384U} &&
                  positioned_button.IsHeld(kMouseAction) &&
                  positioned_button.accepted_event_count() == 1U,
            "a button event updates aim even without preceding motion and still reports its digital edge");
        Check(PushMouseButton(false, pointer_window_id, 300.0F, 50.0F),
            "the positioned mouse release enters the SDL queue");
        const auto positioned_release_pump =
            keyboard_mouse_only->PumpEvents(tracker, log);
        Check(!positioned_release_pump.keyboard_or_mouse_pressed,
            "a positioned mouse release does not publish the modal-input signal");
        (void)tracker.EndFrame();

        Check(PushMouseMotion(pointer_window_id,
                  std::numeric_limits<float>::quiet_NaN(), 1.0F) &&
                  PushMouseMotion(std::numeric_limits<SDL_WindowID>::max(),
                      1.0F, 1.0F),
            "malformed and unknown-window pointer events enter the SDL queue");
        (void)keyboard_mouse_only->PumpEvents(tracker, log);
        const auto malformed_mouse_motion = tracker.EndFrame();
        Check(malformed_mouse_motion.pointer_position() ==
                  PointerPositionQ16{.x = 49'152U, .y = 16'384U} &&
                  malformed_mouse_motion.accepted_event_count() == 0U &&
                  malformed_mouse_motion.rejected_event_count() == 0U,
            "invalid absolute samples leave the prior position and digital-event counters unchanged");

        // Wave 16: relative mouse-look deltas, per-event warp clamp, non-finite guard,
        // right-mouse held tracking, and focus-loss reset without modal-input signal.
        Check(PushMouseMotion(pointer_window_id, 200.0F, 100.0F, 12.5F, -6.0F) &&
                  PushMouseMotion(pointer_window_id, 204.0F, 101.5F, -4.0F, 1.5F) &&
                  PushMouseMotion(pointer_window_id, 204.0F, 101.5F,
                      std::numeric_limits<float>::quiet_NaN(),
                      std::numeric_limits<float>::infinity()),
            "relative mouse motion events (including non-finite guard) enter the SDL queue");
        const auto rel_motion_pump =
            keyboard_mouse_only->PumpEvents(tracker, log);
        const auto rel_motion_frame = tracker.EndFrame();
        Check(!rel_motion_pump.keyboard_or_mouse_pressed &&
                  !rel_motion_pump.window_focus_lost &&
                  !rel_motion_pump.right_mouse_held &&
                  std::fabs(rel_motion_pump.mouse_delta_x - 8.5F) < 1e-4F &&
                  std::fabs(rel_motion_pump.mouse_delta_y - (-4.5F)) < 1e-4F &&
                  rel_motion_frame.accepted_event_count() == 0U,
            "SDL_EVENT_MOUSE_MOTION accumulates finite xrel/yrel and ignores NaN/Inf without setting keyboard_or_mouse_pressed");

        Check(PushMouseMotion(pointer_window_id, 204.0F, 101.5F, 900.0F, -900.0F) &&
                  PushMouseMotion(pointer_window_id, 204.0F, 101.5F, 300.0F, -400.0F),
            "large mouse warp events enter the SDL queue");
        const auto clamped_warp_pump =
            keyboard_mouse_only->PumpEvents(tracker, log);
        (void)tracker.EndFrame();
        Check(!clamped_warp_pump.keyboard_or_mouse_pressed &&
                  std::fabs(clamped_warp_pump.mouse_delta_x - 500.0F) < 1e-4F &&
                  std::fabs(clamped_warp_pump.mouse_delta_y - (-500.0F)) < 1e-4F,
            "each SDL_EVENT_MOUSE_MOTION xrel/yrel clamps to [-250, 250] before accumulation");

        const auto idle_after_warp =
            keyboard_mouse_only->PumpEvents(tracker, log);
        (void)tracker.EndFrame();
        Check(idle_after_warp.mouse_delta_x == 0.0F &&
                  idle_after_warp.mouse_delta_y == 0.0F &&
                  !idle_after_warp.right_mouse_held &&
                  !idle_after_warp.window_focus_lost,
            "subsequent empty pump resets per-frame mouse deltas to zero");

        Check(PushMouseButton(true, pointer_window_id, 100.0F, 100.0F, SDL_BUTTON_RIGHT),
            "right mouse button down enters the SDL queue");
        const auto rmb_down_pump =
            keyboard_mouse_only->PumpEvents(tracker, log);
        (void)tracker.EndFrame();
        Check(rmb_down_pump.right_mouse_held &&
                  rmb_down_pump.keyboard_or_mouse_pressed &&
                  !rmb_down_pump.window_focus_lost,
            "right mouse button down sets right_mouse_held");

        Check(PushMouseMotion(pointer_window_id, 110.0F, 100.0F, 10.0F, 0.0F),
            "mouse drag while holding RMB enters the SDL queue");
        const auto rmb_drag_pump =
            keyboard_mouse_only->PumpEvents(tracker, log);
        (void)tracker.EndFrame();
        Check(rmb_drag_pump.right_mouse_held &&
                  !rmb_drag_pump.keyboard_or_mouse_pressed &&
                  std::fabs(rmb_drag_pump.mouse_delta_x - 10.0F) < 1e-4F,
            "right_mouse_held persists across motion pumps while RMB stays down");

        SDL_Event rmb_focus_lost{};
        rmb_focus_lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
        Check(PushEvent(rmb_focus_lost), "window focus loss enters the SDL queue while RMB is held");
        const auto rmb_focus_pump =
            keyboard_mouse_only->PumpEvents(tracker, log);
        (void)tracker.EndFrame();
        Check(rmb_focus_pump.window_focus_lost &&
                  !rmb_focus_pump.right_mouse_held &&
                  !rmb_focus_pump.keyboard_or_mouse_pressed,
            "SDL_EVENT_WINDOW_FOCUS_LOST clears right_mouse_held and sets window_focus_lost without modal-input press");

        Check(PushMouseButton(true, pointer_window_id, 100.0F, 100.0F, SDL_BUTTON_RIGHT) &&
                  PushMouseButton(false, pointer_window_id, 100.0F, 100.0F, SDL_BUTTON_RIGHT),
            "RMB press+release pair enters the SDL queue");
        const auto rmb_release_pump =
            keyboard_mouse_only->PumpEvents(tracker, log);
        (void)tracker.EndFrame();
        Check(!rmb_release_pump.right_mouse_held &&
                  !rmb_release_pump.window_focus_lost,
            "RMB button-up clears right_mouse_held");
    }

    {
        auto created_input = SdlInputService::Create(*platform, true);
        Check(created_input.has_value(),
            "the explicitly enabled SDL gamepad input service initializes");
        if (!created_input)
        {
            std::cerr << created_input.error() << '\n';
            return 1;
        }
        SdlInputService input = std::move(*created_input);

        Check(SDL_GetGamepadFromID(primary_id) != nullptr,
            "Create selects the first enumerated preattached gamepad");
        Check(SDL_GetGamepadFromID(secondary_id) == nullptr,
            "Create owns only one primary gamepad");

        Check(SetVirtualButton(primary_id, true), "the primary virtual button presses");
        SDL_UpdateJoysticks();
        const auto primary_press_pump = input.PumpEvents(tracker, log);
        Check(!primary_press_pump.keyboard_or_mouse_pressed,
            "gamepad button-down does not publish the keyboard/mouse modal-input signal");
        const auto primary_press = tracker.EndFrame();
        Check(primary_press.IsHeld(kGamepadAction) &&
                  primary_press.WasPressed(kGamepadAction) &&
                  !primary_press.WasReleased(kGamepadAction),
            "primary gamepad button-down reaches the tracker");

        Check(SetVirtualButton(primary_id, false), "the primary virtual button releases");
        SDL_UpdateJoysticks();
        (void)input.PumpEvents(tracker, log);
        const auto primary_release = tracker.EndFrame();
        Check(!primary_release.IsHeld(kGamepadAction) &&
                  primary_release.WasReleased(kGamepadAction),
            "primary gamepad button-up reaches the tracker");

        Check(PushGamepadButton(secondary_id, true),
            "a synthetic secondary button event enters SDL's queue");
        (void)input.PumpEvents(tracker, log);
        const auto ignored_secondary = tracker.EndFrame();
        Check(!ignored_secondary.IsHeld(kGamepadAction) &&
                  !ignored_secondary.WasPressed(kGamepadAction) &&
                  ignored_secondary.accepted_event_count() == 0U,
            "button events from the unopened secondary gamepad are ignored");

        Check(SetVirtualButton(primary_id, true) && PushKey(true) && PushMouseButton(true),
            "primary, keyboard, and mouse controls press before detach");
        SDL_UpdateJoysticks();
        (void)input.PumpEvents(tracker, log);
        const auto three_devices_held = tracker.EndFrame();
        Check(three_devices_held.IsHeld(kGamepadAction) &&
                  three_devices_held.IsHeld(kKeyboardAction) &&
                  three_devices_held.IsHeld(kMouseAction),
            "all three device classes are held before primary detach");

        Check(SDL_DetachVirtualJoystick(primary_id), "the primary virtual gamepad detaches");
        SDL_UpdateJoysticks();
        (void)input.PumpEvents(tracker, log);
        const auto detached = tracker.EndFrame();
        Check(!detached.IsHeld(kGamepadAction) && detached.WasReleased(kGamepadAction),
            "primary detach reconciles the gamepad control exactly once");
        Check(detached.IsHeld(kKeyboardAction) && !detached.WasReleased(kKeyboardAction) &&
                  detached.IsHeld(kMouseAction) && !detached.WasReleased(kMouseAction),
            "primary detach preserves keyboard and mouse controls");
        Check(SDL_GetGamepadFromID(secondary_id) != nullptr,
            "primary removal promotes the next enumerated gamepad");

        (void)input.PumpEvents(tracker, log);
        const auto post_detach = tracker.EndFrame();
        Check(!post_detach.WasReleased(kGamepadAction),
            "the frame after detach has no duplicate gamepad release");

        Check(PushGamepadButton(primary_id, false) && PushGamepadButton(primary_id, true),
            "stale events for the removed primary enter SDL's queue");
        (void)input.PumpEvents(tracker, log);
        const auto stale_primary = tracker.EndFrame();
        Check(!stale_primary.IsHeld(kGamepadAction) &&
                  !stale_primary.WasPressed(kGamepadAction) &&
                  !stale_primary.WasReleased(kGamepadAction) &&
                  stale_primary.accepted_event_count() == 0U,
            "stale old-ID events are ignored and cannot duplicate the detach release");
        Check(stale_primary.IsHeld(kKeyboardAction) && stale_primary.IsHeld(kMouseAction),
            "stale gamepad events preserve other device classes");

        Check(SetVirtualButton(secondary_id, true),
            "the promoted secondary virtual button presses");
        SDL_UpdateJoysticks();
        (void)input.PumpEvents(tracker, log);
        const auto promoted_press = tracker.EndFrame();
        Check(promoted_press.IsHeld(kGamepadAction) &&
                  promoted_press.WasPressed(kGamepadAction),
            "the promoted secondary becomes the accepted primary");

        Check(PushMouseMotion(pointer_window_id, 100.0F, 100.0F),
            "pointer motion enters the queue immediately before focus loss");
        SDL_Event focus_lost{};
        focus_lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
        Check(PushEvent(focus_lost), "focus loss enters SDL's queue");
        (void)input.PumpEvents(tracker, log);
        const auto focus_reset = tracker.EndFrame();
        Check(!focus_reset.IsHeld(kKeyboardAction) &&
                  focus_reset.WasReleased(kKeyboardAction) &&
                  !focus_reset.IsHeld(kMouseAction) && focus_reset.WasReleased(kMouseAction) &&
                  !focus_reset.IsHeld(kGamepadAction) &&
                  focus_reset.WasReleased(kGamepadAction) &&
                  !focus_reset.pointer_position().has_value(),
            "focus loss atomically resets every control class and clears pointer availability");

        SDL_Event quit{};
        quit.type = SDL_EVENT_QUIT;
        Check(PushEvent(quit), "quit enters SDL's queue");
        const auto quit_pump = input.PumpEvents(tracker, log);
        Check(quit_pump.quit_requested &&
                  !quit_pump.keyboard_or_mouse_pressed,
            "PumpEvents reports quit without manufacturing a modal-input press");
        (void)tracker.EndFrame();

        SDL_Event close_requested{};
        close_requested.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
        Check(PushEvent(close_requested),
            "window close request enters SDL's queue");
        const auto close_pump = input.PumpEvents(tracker, log);
        Check(close_pump.quit_requested &&
                  !close_pump.keyboard_or_mouse_pressed,
            "window close request remains a host quit with no modal-input press");
        (void)tracker.EndFrame();

        Check(HasLogMessage(**ring, "closed removed primary SDL gamepad"),
            "primary removal is logged through the borrowed log service");
        Check(HasLogMessage(**ring, "opened primary SDL gamepad"),
            "event-driven secondary promotion is logged");
    }

    {
        using omega::runtime::BindingSlot;
        using omega::runtime::DefaultInputBindingProfile;
        using omega::runtime::InputBindingProfile;
        using omega::runtime::LogicalInputAction;
        using omega::runtime::NeutralControlBinding;
        using omega::runtime::NeutralControlDevice;
        using omega::runtime::NeutralGamepadButton;
        using omega::runtime::NeutralKeyCode;
        using omega::runtime::NeutralMouseButton;
        using omega::runtime::RebindAction;
        using omega::runtime::RebindConflictPolicy;

        constexpr std::uint32_t kLeftAction = 101U;
        constexpr std::uint32_t kRightAction = 102U;
        constexpr std::uint32_t kPrimaryFireAction = 103U;
        constexpr std::uint32_t kSecondaryTargetAction = 104U;
        constexpr std::uint32_t kConfirmAction = 105U;
        constexpr std::array profile_bindings = {
            InputBinding{.device = InputDevice::Keyboard,
                .code = static_cast<std::uint16_t>(SDL_SCANCODE_A),
                .action = kLeftAction},
            InputBinding{.device = InputDevice::Keyboard,
                .code = static_cast<std::uint16_t>(SDL_SCANCODE_D),
                .action = kRightAction},
            InputBinding{.device = InputDevice::MouseButton,
                .code = static_cast<std::uint16_t>(SDL_BUTTON_LEFT),
                .action = kPrimaryFireAction},
            InputBinding{.device = InputDevice::MouseButton,
                .code = static_cast<std::uint16_t>(SDL_BUTTON_RIGHT),
                .action = kSecondaryTargetAction},
            InputBinding{.device = InputDevice::GamepadButton,
                .code = static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_SOUTH),
                .action = kConfirmAction},
        };
        auto profile_table = InputBindingTable::FromBindings(profile_bindings);
        Check(profile_table.has_value(),
            "the custom binding-profile test table initializes");
        auto created_profile_tracker =
            profile_table ? InputTracker::Create(std::move(*profile_table), 64U)
                          : std::unexpected(std::string("missing table"));
        Check(created_profile_tracker.has_value(),
            "the custom binding-profile test tracker initializes");

        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        auto created_profile_input = SdlInputService::Create(*platform, true);
        Check(created_profile_input.has_value(),
            "the binding-profile input service initializes with the remaining virtual gamepad");
        if (created_profile_tracker && created_profile_input)
        {
            InputTracker profile_tracker = std::move(*created_profile_tracker);
            SdlInputService profile_input = std::move(*created_profile_input);

            Check(profile_input.BindingProfile() == DefaultInputBindingProfile(),
                "SdlInputService initializes with DefaultInputBindingProfile");

            InputBindingProfile custom_profile = DefaultInputBindingProfile();
            Check(RebindAction(custom_profile, LogicalInputAction::MoveLeft,
                      BindingSlot::Primary,
                      NeutralControlBinding::Key(NeutralKeyCode::Q))
                      .has_value(),
                "custom profile rebinds MoveLeft primary to Q");
            Check(RebindAction(custom_profile, LogicalInputAction::MoveRight,
                      BindingSlot::Primary,
                      NeutralControlBinding::Key(NeutralKeyCode::E))
                      .has_value(),
                "custom profile rebinds MoveRight primary to E");
            Check(RebindAction(custom_profile, LogicalInputAction::PrimaryFire,
                      BindingSlot::Primary,
                      NeutralControlBinding::Mouse(NeutralMouseButton::Right),
                      RebindConflictPolicy::SwapWithConflictingSlot)
                      .has_value(),
                "custom profile swaps PrimaryFire and SecondaryTarget mouse buttons");
            Check(RebindAction(custom_profile, LogicalInputAction::Confirm,
                      BindingSlot::Secondary,
                      NeutralControlBinding::Gamepad(NeutralGamepadButton::West))
                      .has_value(),
                "custom profile rebinds Confirm secondary to Gamepad West");

            Check(profile_input.SetBindingProfile(custom_profile),
                "SetBindingProfile accepts a valid conflict-free custom profile");
            Check(profile_input.BindingProfile() == custom_profile,
                "BindingProfile reports the activated custom profile");

            // Old default key A is no longer bound to MoveLeft and must not fire it.
            Check(PushKey(true, false, SDL_SCANCODE_A) &&
                      PushKey(false, false, SDL_SCANCODE_A),
                "rebound-away default key A events enter the queue");
            (void)profile_input.PumpEvents(profile_tracker, log);
            const auto unbound_old_key = profile_tracker.EndFrame();
            Check(!unbound_old_key.IsHeld(kLeftAction) &&
                      !unbound_old_key.WasPressed(kLeftAction) &&
                      unbound_old_key.accepted_event_count() == 0U,
                "rebound-away default key A does not spuriously fire MoveLeft");

            // Remapped opposite-direction keys Q and E can be held simultaneously.
            Check(PushKey(true, false, SDL_SCANCODE_Q) &&
                      PushKey(true, false, SDL_SCANCODE_E),
                "remapped opposite-direction keys Q and E enter the queue");
            (void)profile_input.PumpEvents(profile_tracker, log);
            const auto remapped_keys_down = profile_tracker.EndFrame();
            Check(remapped_keys_down.IsHeld(kLeftAction) &&
                      remapped_keys_down.WasPressed(kLeftAction) &&
                      remapped_keys_down.IsHeld(kRightAction) &&
                      remapped_keys_down.WasPressed(kRightAction),
                "remapped keyboard bindings route Q/E to MoveLeft/MoveRight simultaneously");

            Check(PushKey(false, false, SDL_SCANCODE_Q),
                "remapped key Q release enters the queue");
            (void)profile_input.PumpEvents(profile_tracker, log);
            const auto remapped_left_up = profile_tracker.EndFrame();
            Check(!remapped_left_up.IsHeld(kLeftAction) &&
                      remapped_left_up.WasReleased(kLeftAction) &&
                      remapped_left_up.IsHeld(kRightAction),
                "releasing remapped MoveLeft preserves simultaneous MoveRight");
            Check(PushKey(false, false, SDL_SCANCODE_E),
                "remapped key E release enters the queue");
            (void)profile_input.PumpEvents(profile_tracker, log);
            (void)profile_tracker.EndFrame();

            // Remapped mouse buttons route Right -> PrimaryFire and Left -> SecondaryTarget.
            Check(PushMouseButton(true, 0U, 0.0F, 0.0F, SDL_BUTTON_RIGHT),
                "remapped right mouse button press enters the queue");
            const auto remapped_mouse_pump =
                profile_input.PumpEvents(profile_tracker, log);
            Check(remapped_mouse_pump.keyboard_or_mouse_pressed,
                "remapped mouse press preserves the modal-input signal");
            const auto remapped_mouse_down = profile_tracker.EndFrame();
            Check(remapped_mouse_down.IsHeld(kPrimaryFireAction) &&
                      remapped_mouse_down.WasPressed(kPrimaryFireAction) &&
                      !remapped_mouse_down.IsHeld(kSecondaryTargetAction),
                "remapped right mouse button activates PrimaryFire");
            Check(PushMouseButton(false, 0U, 0.0F, 0.0F, SDL_BUTTON_RIGHT) &&
                      PushMouseButton(true, 0U, 0.0F, 0.0F, SDL_BUTTON_LEFT),
                "remapped mouse release and swapped left press enter the queue");
            (void)profile_input.PumpEvents(profile_tracker, log);
            const auto swapped_left_down = profile_tracker.EndFrame();
            Check(!swapped_left_down.IsHeld(kPrimaryFireAction) &&
                      swapped_left_down.IsHeld(kSecondaryTargetAction) &&
                      swapped_left_down.WasPressed(kSecondaryTargetAction),
                "swapped left mouse button activates SecondaryTarget");
            Check(PushMouseButton(false, 0U, 0.0F, 0.0F, SDL_BUTTON_LEFT),
                "swapped left mouse button release enters the queue");
            (void)profile_input.PumpEvents(profile_tracker, log);
            (void)profile_tracker.EndFrame();

            // Remapped gamepad binding routes West -> Confirm and suppresses old South.
            Check(SetVirtualButton(secondary_id, true, SDL_GAMEPAD_BUTTON_SOUTH),
                "old default gamepad South presses on the virtual gamepad");
            SDL_UpdateJoysticks();
            (void)profile_input.PumpEvents(profile_tracker, log);
            const auto suppressed_south = profile_tracker.EndFrame();
            Check(!suppressed_south.IsHeld(kConfirmAction) &&
                      suppressed_south.accepted_event_count() == 0U,
                "rebound-away default gamepad South does not spuriously fire Confirm");
            Check(SetVirtualButton(secondary_id, false, SDL_GAMEPAD_BUTTON_SOUTH),
                "old default gamepad South releases on the virtual gamepad");
            SDL_UpdateJoysticks();
            (void)profile_input.PumpEvents(profile_tracker, log);
            (void)profile_tracker.EndFrame();

            Check(SetVirtualButton(secondary_id, true, SDL_GAMEPAD_BUTTON_WEST),
                "remapped gamepad West presses on the virtual gamepad");
            SDL_UpdateJoysticks();
            const auto remapped_pad_pump =
                profile_input.PumpEvents(profile_tracker, log);
            Check(!remapped_pad_pump.keyboard_or_mouse_pressed,
                "remapped gamepad press does not set the keyboard/mouse modal signal");
            const auto remapped_pad_down = profile_tracker.EndFrame();
            Check(remapped_pad_down.IsHeld(kConfirmAction) &&
                      remapped_pad_down.WasPressed(kConfirmAction),
                "remapped gamepad West activates Confirm in InputTracker");
            Check(SetVirtualButton(secondary_id, false, SDL_GAMEPAD_BUTTON_WEST),
                "remapped gamepad West releases on the virtual gamepad");
            SDL_UpdateJoysticks();
            (void)profile_input.PumpEvents(profile_tracker, log);
            const auto remapped_pad_up = profile_tracker.EndFrame();
            Check(!remapped_pad_up.IsHeld(kConfirmAction) &&
                      remapped_pad_up.WasReleased(kConfirmAction),
                "remapped gamepad West release reaches InputTracker");

            // F12 remains strictly reserved for screenshots under custom profiles.
            Check(PushKey(true, false, SDL_SCANCODE_F12) &&
                      PushKey(false, false, SDL_SCANCODE_F12),
                "reserved F12 events enter the queue while a custom profile is active");
            const auto custom_f12_pump =
                profile_input.PumpEvents(profile_tracker, log);
            const auto custom_f12_frame = profile_tracker.EndFrame();
            Check(custom_f12_pump.screenshot_requested &&
                      !custom_f12_pump.keyboard_or_mouse_pressed &&
                      custom_f12_frame.accepted_event_count() == 0U,
                "F12 stays reserved for screenshots and never enters InputTracker under custom profiles");

            // Conflicting and invalid profiles fail closed without mutating active bindings.
            InputBindingProfile conflicting_profile = custom_profile;
            conflicting_profile
                .actions[static_cast<std::size_t>(LogicalInputAction::MoveBack)]
                .primary = NeutralControlBinding::Key(NeutralKeyCode::Q);
            Check(!profile_input.SetBindingProfile(conflicting_profile),
                "SetBindingProfile rejects a profile with conflicting bound controls");
            Check(profile_input.BindingProfile() == custom_profile,
                "conflicting profile rejection leaves active bindings unchanged");

            InputBindingProfile invalid_code_profile = custom_profile;
            invalid_code_profile
                .actions[static_cast<std::size_t>(LogicalInputAction::MoveBack)]
                .primary = NeutralControlBinding{
                .device = NeutralControlDevice::Keyboard,
                .code = 9999U,
            };
            Check(!profile_input.SetBindingProfile(invalid_code_profile),
                "SetBindingProfile rejects an invalid control code");
            Check(profile_input.BindingProfile() == custom_profile,
                "invalid control rejection leaves active bindings unchanged");

            InputBindingProfile malformed_unbound_profile = custom_profile;
            malformed_unbound_profile
                .actions[static_cast<std::size_t>(LogicalInputAction::MoveBack)]
                .secondary = NeutralControlBinding{
                .device = NeutralControlDevice::Unbound,
                .code = 1U,
            };
            Check(!profile_input.SetBindingProfile(malformed_unbound_profile),
                "SetBindingProfile rejects an Unbound control with non-zero code");
            Check(profile_input.BindingProfile() == custom_profile,
                "malformed Unbound rejection leaves active bindings unchanged");

            // Restoring DefaultInputBindingProfile restores direct default key A routing.
            Check(profile_input.SetBindingProfile(DefaultInputBindingProfile()),
                "SetBindingProfile accepts restoring DefaultInputBindingProfile");
            Check(profile_input.BindingProfile() == DefaultInputBindingProfile(),
                "BindingProfile matches DefaultInputBindingProfile after reset");
            Check(PushKey(true, false, SDL_SCANCODE_A) &&
                      PushKey(false, false, SDL_SCANCODE_A),
                "restored default key A events enter the queue");
            (void)profile_input.PumpEvents(profile_tracker, log);
            const auto restored_default_key = profile_tracker.EndFrame();
            Check(restored_default_key.WasPressed(kLeftAction) &&
                      restored_default_key.WasReleased(kLeftAction),
                "restoring default profile immediately restores default key A routing");

            // Mid-session SetBindingProfile clears held controls on the next PumpEvents
            // so rebound-away keys can never remain stuck held.
            Check(PushKey(true, false, SDL_SCANCODE_A),
                "default key A presses before mid-session rebind");
            (void)profile_input.PumpEvents(profile_tracker, log);
            const auto held_before_rebind = profile_tracker.EndFrame();
            Check(held_before_rebind.IsHeld(kLeftAction),
                "MoveLeft is held before mid-session SetBindingProfile");

            Check(profile_input.SetBindingProfile(custom_profile),
                "mid-session SetBindingProfile switches to custom profile while key A is held");
            (void)profile_input.PumpEvents(profile_tracker, log);
            const auto cleared_after_rebind = profile_tracker.EndFrame();
            Check(!cleared_after_rebind.IsHeld(kLeftAction) &&
                      cleared_after_rebind.WasReleased(kLeftAction),
                "mid-session SetBindingProfile clears held controls immediately on next PumpEvents");

            Check(PushKey(false, false, SDL_SCANCODE_A),
                "physical release of rebound-away key A enters the queue after reset");
            (void)profile_input.PumpEvents(profile_tracker, log);
            const auto late_old_release = profile_tracker.EndFrame();
            Check(!late_old_release.IsHeld(kLeftAction) &&
                      !late_old_release.WasReleased(kLeftAction) &&
                      late_old_release.accepted_event_count() == 0U,
                "delayed physical release of rebound-away key A produces no duplicate release");

            // Re-applying the identical active profile is a no-op and preserves held controls.
            Check(PushKey(true, false, SDL_SCANCODE_Q),
                "remapped key Q presses before identical-profile SetBindingProfile");
            (void)profile_input.PumpEvents(profile_tracker, log);
            const auto held_before_noop_rebind = profile_tracker.EndFrame();
            Check(held_before_noop_rebind.IsHeld(kLeftAction),
                "remapped MoveLeft is held before identical-profile SetBindingProfile");
            Check(profile_input.SetBindingProfile(custom_profile),
                "re-applying identical active profile succeeds");
            (void)profile_input.PumpEvents(profile_tracker, log);
            const auto held_after_noop_rebind = profile_tracker.EndFrame();
            Check(held_after_noop_rebind.IsHeld(kLeftAction) &&
                      !held_after_noop_rebind.WasReleased(kLeftAction),
                "re-applying identical active profile does not spuriously reset held controls");
            Check(PushKey(false, false, SDL_SCANCODE_Q),
                "remapped key Q releases cleanly");
            (void)profile_input.PumpEvents(profile_tracker, log);
            (void)profile_tracker.EndFrame();
            Check(profile_input.SetBindingProfile(DefaultInputBindingProfile()),
                "restoring DefaultInputBindingProfile before move check succeeds");
            (void)profile_input.PumpEvents(profile_tracker, log);
            (void)profile_tracker.EndFrame();

            // Moved-from service fails closed on SetBindingProfile and exposes safe defaults.
            SdlInputService moved_profile_input = std::move(profile_input);
            Check(!profile_input.SetBindingProfile(DefaultInputBindingProfile()),
                "moved-from SdlInputService fails closed on SetBindingProfile");
            Check(profile_input.BindingProfile() == DefaultInputBindingProfile(),
                "moved-from SdlInputService BindingProfile falls back safely to defaults");
            Check(moved_profile_input.BindingProfile() ==
                      DefaultInputBindingProfile(),
                "move-constructed SdlInputService retains its active binding profile");
        }
    }

    Check(SDL_GetGamepadFromID(secondary_id) == nullptr,
        "the input-service destructor closes its gamepad before platform teardown");
    Check(SDL_DetachVirtualJoystick(secondary_id),
        "the remaining virtual gamepad detaches after service teardown");
    SDL_UpdateJoysticks();
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    SDL_DestroyWindow(pointer_window);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
    SDL_ResetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT);
    SDL_ResetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS);

    if (failures == 0)
        std::cout << "omega_sdl_input_tests: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
