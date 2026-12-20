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
    const SDL_JoystickID id, const bool down,
    const SDL_GamepadButton button = SDL_GAMEPAD_BUTTON_SOUTH)
{
    SDL_Event event{};
    event.type = down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
    event.gbutton.which = id;
    event.gbutton.button = static_cast<Uint8>(button);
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

// Main-thread test owns its tracker/service; borrows platform/log and fixture IDs.
void CheckMovieBrowserInput(const omega::app::SdlPlatformService& platform,
    omega::runtime::LogService& log, const SDL_JoystickID primary_id,
    const SDL_WindowID window_id)
{
    using namespace omega::runtime;
    using omega::app::CheckpointCommand;
    using omega::app::ControlsCommand;
    using omega::app::ControlsInputMode;
    using omega::app::SdlInputService;
    constexpr std::array bindings{
        InputBinding{.device = InputDevice::Keyboard, .code = kKeyboardCode,
            .action = kKeyboardAction},
        InputBinding{.device = InputDevice::MouseButton, .code = kMouseCode,
            .action = kMouseAction},
        InputBinding{.device = InputDevice::GamepadButton, .code = kGamepadCode,
            .action = kGamepadAction}};
    auto table = InputBindingTable::FromBindings(bindings);
    auto tracker = table ? InputTracker::Create(std::move(*table), 64U)
                         : std::unexpected(std::string("missing movie table"));
    auto input = SdlInputService::Create(platform, true);
    Check(tracker && input, "movie input fixture initializes");
    if (!tracker || !input)
        return;
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    const auto pump = [&](const ControlsInputMode mode = ControlsInputMode::MovieBrowser) {
        const auto result = input->PumpEvents(*tracker, log, mode, true, true, true);
        const auto frame = tracker->EndFrame();
        if (mode == ControlsInputMode::MovieBrowser)
            Check(frame.accepted_event_count() == 0U &&
                      !frame.IsHeld(kKeyboardAction) && !frame.IsHeld(kMouseAction) &&
                      !frame.IsHeld(kGamepadAction) && !frame.pointer_position() &&
                      result.checkpoint_command == CheckpointCommand::None &&
                      !result.captured_binding.IsBound() && !result.preview_pointer &&
                      !result.keyboard_or_mouse_pressed && !result.right_mouse_held &&
                      result.move_x == 0.0F && result.look_x == 0.0F,
                "movie browser suppresses bindings, checkpoint and gameplay");
        return result;
    };
    const auto key = [&](const SDL_Scancode code, const bool down, const bool repeat = false) {
        Check(PushKey(down, repeat, code), "movie key queues");
    };
    const auto button = [&](const SDL_GamepadButton code, const bool down) {
        Check(PushGamepadButton(primary_id, down, code), "movie pad edge queues");
    };
    key(SDL_SCANCODE_F3, true);
    Check(pump(ControlsInputMode::Browsing).controls_command == ControlsCommand::None,
        "gameplay controls do not offer movies");
    key(SDL_SCANCODE_F3, false);
    (void)pump(ControlsInputMode::Browsing);
    key(SDL_SCANCODE_F3, true);
    Check(pump(ControlsInputMode::TitleBrowsing).controls_command == ControlsCommand::Movies,
        "fresh F3 offers movies from controls browsing");
    key(SDL_SCANCODE_F3, true);
    Check(pump().controls_command == ControlsCommand::None,
        "opening F3 hold cannot close movie browser");
    key(SDL_SCANCODE_F3, false);
    (void)pump();
    constexpr std::array keys{
        std::pair{SDL_SCANCODE_UP, ControlsCommand::Previous},
        std::pair{SDL_SCANCODE_DOWN, ControlsCommand::Next},
        std::pair{SDL_SCANCODE_LEFT, ControlsCommand::MoviePagePrevious},
        std::pair{SDL_SCANCODE_PAGEUP, ControlsCommand::MoviePagePrevious},
        std::pair{SDL_SCANCODE_RIGHT, ControlsCommand::MoviePageNext},
        std::pair{SDL_SCANCODE_PAGEDOWN, ControlsCommand::MoviePageNext},
        std::pair{SDL_SCANCODE_RETURN, ControlsCommand::Capture},
        std::pair{SDL_SCANCODE_ESCAPE, ControlsCommand::Close},
        std::pair{SDL_SCANCODE_F2, ControlsCommand::Close},
        std::pair{SDL_SCANCODE_BACKSPACE, ControlsCommand::Close},
        std::pair{SDL_SCANCODE_F3, ControlsCommand::Close}};
    for (const auto& [code, command] : keys)
    {
        key(code, true);
        Check(pump().controls_command == command, "movie keyboard command maps");
        key(code, true, true);
        Check(pump().controls_command == ControlsCommand::None, "movie key repeat ignored");
        key(code, true);
        Check(pump().controls_command == ControlsCommand::None, "duplicate movie key down ignored");
        key(code, false);
        Check(pump().controls_command == ControlsCommand::None, "movie key release ignored");
    }
    for (const auto mode : {ControlsInputMode::Disabled, ControlsInputMode::Gameplay,
             ControlsInputMode::Capturing, ControlsInputMode::Checkpoint})
    {
        key(SDL_SCANCODE_F3, true);
        Check(pump(mode).controls_command != ControlsCommand::Movies,
            "movie shortcut unavailable outside browsing");
        key(SDL_SCANCODE_F3, true);
        Check(pump(ControlsInputMode::TitleBrowsing).controls_command == ControlsCommand::None,
            "F3 held in another mode cannot open movies");
        key(SDL_SCANCODE_F3, false);
        (void)pump();
        button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, true);
        Check(pump(mode).controls_command != ControlsCommand::Movies,
            "movie shoulder shortcut unavailable outside browsing");
        button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, true);
        Check(pump(ControlsInputMode::TitleBrowsing).controls_command == ControlsCommand::None,
            "shoulder held in another mode cannot open movies");
        button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, false);
        (void)pump();
    }
    for (const auto code : {SDL_SCANCODE_A, SDL_SCANCODE_TAB, SDL_SCANCODE_DELETE,
             SDL_SCANCODE_F8, SDL_SCANCODE_F9, SDL_SCANCODE_F6, SDL_SCANCODE_F7})
    {
        key(code, true);
        Check(pump().controls_command == ControlsCommand::None, "editor and game keys inert in movies");
        key(code, false);
        (void)pump();
    }
    button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, true);
    Check(pump(ControlsInputMode::TitleBrowsing).controls_command == ControlsCommand::Movies,
        "primary pad shoulder opens movies from browsing");
    button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, true);
    Check(pump().controls_command == ControlsCommand::None, "opening shoulder hold cannot page movies");
    button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, false);
    (void)pump();
    constexpr std::array buttons{
        std::pair{SDL_GAMEPAD_BUTTON_DPAD_UP, ControlsCommand::Previous},
        std::pair{SDL_GAMEPAD_BUTTON_DPAD_DOWN, ControlsCommand::Next},
        std::pair{SDL_GAMEPAD_BUTTON_DPAD_LEFT, ControlsCommand::MoviePagePrevious},
        std::pair{SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, ControlsCommand::MoviePagePrevious},
        std::pair{SDL_GAMEPAD_BUTTON_DPAD_RIGHT, ControlsCommand::MoviePageNext},
        std::pair{SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, ControlsCommand::MoviePageNext},
        std::pair{SDL_GAMEPAD_BUTTON_SOUTH, ControlsCommand::Capture},
        std::pair{SDL_GAMEPAD_BUTTON_EAST, ControlsCommand::Close}};
    for (const auto& [code, command] : buttons)
    {
        button(code, true);
        Check(pump().controls_command == command, "movie pad command maps");
        button(code, true);
        Check(pump().controls_command == ControlsCommand::None, "held movie pad ignored");
        button(code, false);
        Check(pump().controls_command == ControlsCommand::None, "movie pad release ignored");
    }
    for (const auto code : {SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH,
             SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_RIGHT_STICK})
    {
        button(code, true);
        Check(pump().controls_command == ControlsCommand::None, "editor pad commands inert in movies");
        button(code, false);
        (void)pump();
    }
    const SDL_JoystickID other_id = AttachVirtualGamepad("Omega movie nonprimary pad");
    Check(other_id != 0U && other_id != primary_id, "movie nonprimary fixture attaches");
    if (other_id != 0U)
    {
        SDL_UpdateJoysticks();
        (void)pump();
        Check(PushGamepadButton(other_id, true, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER),
            "nonprimary movie shortcut queues");
        Check(pump(ControlsInputMode::TitleBrowsing).controls_command == ControlsCommand::None,
            "nonprimary shoulder cannot open movies");
        Check(PushGamepadButton(other_id, true, SDL_GAMEPAD_BUTTON_SOUTH),
            "nonprimary movie play queues");
        Check(pump().controls_command == ControlsCommand::None, "nonprimary pad cannot play movies");
        Check(SDL_DetachVirtualJoystick(other_id), "movie nonprimary fixture detaches");
        SDL_UpdateJoysticks();
        (void)pump();
    }
    for (const bool pointer_first : {false, true})
    {
        if (pointer_first)
            Check(PushMouseButton(true, window_id, 20.0F, 20.0F), "movie click queues first");
        key(SDL_SCANCODE_DOWN, true);
        if (!pointer_first)
            Check(PushMouseButton(true, window_id, 20.0F, 20.0F), "movie click queues second");
        const auto result = pump();
        Check(pointer_first
                  ? result.controls_command == ControlsCommand::None && result.controls_pointer &&
                        result.controls_pointer->pressed
                  : result.controls_command == ControlsCommand::Next && !result.controls_pointer,
            "movie click and keyboard share first-command precedence");
        key(SDL_SCANCODE_DOWN, false);
        Check(PushMouseButton(false, window_id), "movie click releases");
        Check(!pump().controls_pointer, "movie click release cannot activate another row");
    }
    Check(PushMouseMotion(window_id, 20.0F, 20.0F), "movie hover queues");
    Check(pump().controls_pointer.has_value(), "movie browser collects hover");
    Check(!pump().controls_pointer, "movie browser never reuses stale hover");
    Check(PushMouseButton(true), "movie invalid click queues");
    key(SDL_SCANCODE_RETURN, true);
    const auto miss = pump();
    Check(miss.controls_command == ControlsCommand::None && miss.controls_pointer &&
              miss.controls_pointer->pressed && miss.controls_pointer->width_pixels == 0U,
        "movie invalid click consumes later play command");
    key(SDL_SCANCODE_RETURN, false);
    Check(PushMouseButton(false), "movie invalid click releases");
    (void)pump();
    for (const bool pointer_first : {false, true})
    {
        if (pointer_first)
            Check(PushMouseButton(true, window_id, 20.0F, 20.0F), "movie click precedes pad");
        button(SDL_GAMEPAD_BUTTON_DPAD_DOWN, true);
        if (!pointer_first)
            Check(PushMouseButton(true, window_id, 20.0F, 20.0F), "movie click follows pad");
        const auto result = pump();
        Check(pointer_first
                  ? result.controls_command == ControlsCommand::None && result.controls_pointer &&
                        result.controls_pointer->pressed
                  : result.controls_command == ControlsCommand::Next && !result.controls_pointer,
            "movie click and pad share first-command precedence");
        button(SDL_GAMEPAD_BUTTON_DPAD_DOWN, false);
        Check(PushMouseButton(false, window_id), "movie pad click releases");
        (void)pump();
    }
    key(SDL_SCANCODE_DOWN, true);
    SDL_Event focus{};
    focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    Check(PushEvent(focus), "movie focus loss queues after command");
    Check(PushMouseButton(true, window_id, 20.0F, 20.0F), "movie post-focus click queues");
    key(SDL_SCANCODE_RETURN, true);
    const auto lost = pump();
    Check(lost.window_focus_lost && lost.controls_command == ControlsCommand::None &&
              !lost.controls_pointer,
        "movie focus loss clears command and disarms later pointer/key events");
    key(SDL_SCANCODE_DOWN, false);
    key(SDL_SCANCODE_RETURN, false);
    Check(PushMouseButton(false, window_id), "movie post-focus click releases");
    (void)pump();
    auto disabled = SdlInputService::Create(platform);
    Check(disabled.has_value(), "movie disabled-pad fixture initializes");
    if (disabled)
    {
        button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, true);
        Check(disabled->PumpEvents(*tracker, log, ControlsInputMode::TitleBrowsing).controls_command == ControlsCommand::None,
            "disabled gamepad cannot offer movies");
        (void)tracker->EndFrame();
        button(SDL_GAMEPAD_BUTTON_SOUTH, true);
        Check(disabled->PumpEvents(*tracker, log, ControlsInputMode::MovieBrowser).controls_command == ControlsCommand::None,
            "disabled gamepad cannot play movies");
        (void)tracker->EndFrame();
    }
}

void CheckCheckpointInput(const omega::app::SdlPlatformService& platform,
    omega::runtime::LogService& log, const SDL_JoystickID primary_id,
    const SDL_WindowID window_id)
{
    using namespace omega::runtime;
    using omega::app::CheckpointCommand;
    using omega::app::ControlsCommand;
    using omega::app::ControlsInputMode;
    using omega::app::SdlInputService;
    constexpr std::array bindings = {
        InputBinding{.device = InputDevice::Keyboard, .code = kKeyboardCode,
            .action = kKeyboardAction},
        InputBinding{.device = InputDevice::MouseButton, .code = kMouseCode,
            .action = kMouseAction},
        InputBinding{.device = InputDevice::GamepadButton, .code = kGamepadCode,
            .action = kGamepadAction},
    };
    auto table = InputBindingTable::FromBindings(bindings);
    auto tracker = table ? InputTracker::Create(std::move(*table), 64U)
                         : std::unexpected(std::string("missing checkpoint table"));
    auto input = SdlInputService::Create(platform, true);
    Check(tracker.has_value() && input.has_value(), "checkpoint SDL fixture initializes");
    if (!tracker || !input)
        return;
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    const auto pump = [&](const ControlsInputMode mode = ControlsInputMode::Checkpoint,
                          const bool allow = false) {
        auto result = input->PumpEvents(*tracker, log, mode, false, false, allow);
        return std::pair{result, tracker->EndFrame()};
    };
    const auto button = [&](const SDL_GamepadButton code, const bool down) {
        Check(PushGamepadButton(primary_id, down, code), "checkpoint pad edge queues");
    };
    const auto key = [&](const SDL_Scancode code, const bool down, const bool repeat = false) {
        Check(PushKey(down, repeat, code), "checkpoint key edge queues");
    };
    const auto axis = [&](const SDL_GamepadAxis code) {
        SDL_Event event{};
        event.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
        event.gaxis.which = primary_id;
        event.gaxis.axis = static_cast<Uint8>(code);
        event.gaxis.value = 30000;
        Check(PushEvent(event), "checkpoint stick sample queues");
    };
    const auto no_gameplay = [&](const auto& sample) {
        const auto& [result, frame] = sample;
        Check(!frame.IsHeld(kKeyboardAction) && !frame.WasPressed(kKeyboardAction) &&
                  !frame.IsHeld(kMouseAction) && !frame.WasPressed(kMouseAction) &&
                  !frame.IsHeld(kGamepadAction) && !frame.WasPressed(kGamepadAction) &&
                  result.move_x == 0.0F && result.move_y == 0.0F &&
                  result.look_x == 0.0F && result.look_y == 0.0F &&
                  result.mouse_delta_x == 0.0F && result.mouse_delta_y == 0.0F &&
                  !result.right_mouse_held && !result.preview_pointer &&
                  !result.controls_pointer && !result.level_browser_view_pressed &&
                  !result.keyboard_or_mouse_pressed,
            "checkpoint modal pump suppresses gameplay and pointer/menu signals");
    };

    Check(input->CheckpointShortcutAvailable(), "unbound RightStick on a primary pad offers checkpoint shortcut");
    auto disabled = SdlInputService::Create(platform);
    Check(disabled && !disabled->CheckpointShortcutAvailable(),
        "keyboard-only service does not offer checkpoint shortcut");
    const SDL_JoystickID other_id = AttachVirtualGamepad("Omega checkpoint nonprimary pad");
    Check(other_id != 0U && other_id != primary_id, "checkpoint nonprimary fixture attaches");
    SDL_UpdateJoysticks();
    (void)pump(ControlsInputMode::Gameplay);
    Check(PushGamepadButton(other_id, true, SDL_GAMEPAD_BUTTON_RIGHT_STICK),
        "nonprimary checkpoint opener queues");
    Check(pump(ControlsInputMode::Gameplay, true).first.checkpoint_command == CheckpointCommand::None,
        "nonprimary RightStick cannot open checkpoint prompt");
    Check(PushGamepadButton(other_id, true, SDL_GAMEPAD_BUTTON_SOUTH) &&
              PushGamepadButton(other_id, true, SDL_GAMEPAD_BUTTON_WEST) &&
              PushGamepadButton(other_id, true, SDL_GAMEPAD_BUTTON_EAST),
        "nonprimary checkpoint choices queue");
    Check(pump().first.checkpoint_command == CheckpointCommand::None,
        "nonprimary physical choices cannot operate checkpoint prompt");
    Check(SDL_DetachVirtualJoystick(other_id), "checkpoint nonprimary fixture detaches");
    SDL_UpdateJoysticks();
    Check(pump().first.checkpoint_command == CheckpointCommand::None &&
              input->CheckpointShortcutAvailable(),
        "nonprimary disconnect cannot cancel checkpoint prompt or remove shortcut");
    for (const auto mode : {ControlsInputMode::Disabled, ControlsInputMode::Gameplay,
             ControlsInputMode::Browsing, ControlsInputMode::Capturing})
    {
        button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, true);
        Check(pump(mode, mode != ControlsInputMode::Gameplay).first.checkpoint_command ==
                  CheckpointCommand::None,
            "checkpoint Open requires Gameplay and explicit caller opt-in");
        button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, false);
        (void)pump(mode);
    }
    for (const bool opener_first : {false, true})
    {
        if (opener_first)
            button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, true);
        key(SDL_SCANCODE_A, true);
        Check(PushMouseButton(true, window_id), "checkpoint opening mouse press queues");
        button(SDL_GAMEPAD_BUTTON_SOUTH, true);
        axis(SDL_GAMEPAD_AXIS_LEFTX);
        axis(SDL_GAMEPAD_AXIS_RIGHTY);
        if (!opener_first)
            button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, true);
        const auto opened = pump(ControlsInputMode::Gameplay, true);
        Check(opened.first.checkpoint_command == CheckpointCommand::Open &&
                  opened.first.controls_command == ControlsCommand::None,
            "fresh opted-in primary RightStick opens checkpoint prompt");
        no_gameplay(opened);
        button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, true);
        Check(pump().first.checkpoint_command == CheckpointCommand::None,
            "held opener cannot immediately cancel checkpoint prompt");
        key(SDL_SCANCODE_A, false);
        Check(PushMouseButton(false, window_id), "checkpoint opening mouse release queues");
        button(SDL_GAMEPAD_BUTTON_SOUTH, false);
        button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, false);
        (void)pump();
    }

    auto remapped = DefaultInputBindingProfile();
    Check(RebindAction(remapped, LogicalInputAction::Confirm, BindingSlot::Secondary,
              NeutralControlBinding::Gamepad(NeutralGamepadButton::RightStick)).has_value() &&
              input->SetBindingProfile(remapped), "RightStick gameplay remap applies");
    (void)pump(ControlsInputMode::Gameplay);
    Check(!input->CheckpointShortcutAvailable(), "bound RightStick removes checkpoint shortcut hint");
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, true);
    const auto mapped = pump(ControlsInputMode::Gameplay, true);
    Check(mapped.first.checkpoint_command == CheckpointCommand::None &&
              mapped.second.WasPressed(kGamepadAction),
        "RightStick gameplay remap wins over opted-in checkpoint shortcut");
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, false);
    (void)pump(ControlsInputMode::Gameplay);

    const std::array commands{
        std::pair{SDL_GAMEPAD_BUTTON_SOUTH, CheckpointCommand::Save},
        std::pair{SDL_GAMEPAD_BUTTON_WEST, CheckpointCommand::Load},
        std::pair{SDL_GAMEPAD_BUTTON_EAST, CheckpointCommand::Cancel},
        std::pair{SDL_GAMEPAD_BUTTON_RIGHT_STICK, CheckpointCommand::Cancel},
    };
    const std::array neutral_buttons{NeutralGamepadButton::South, NeutralGamepadButton::West,
        NeutralGamepadButton::East, NeutralGamepadButton::RightStick};
    for (std::size_t i = 0; i < commands.size(); ++i)
    {
        const auto [code, command] = commands[i];
        remapped = DefaultInputBindingProfile();
        Check(RebindAction(remapped, LogicalInputAction::Confirm, BindingSlot::Secondary,
                  NeutralControlBinding::Gamepad(neutral_buttons[i]),
                  RebindConflictPolicy::SwapWithConflictingSlot).has_value() &&
                  input->SetBindingProfile(remapped), "checkpoint command gameplay remap applies");
        (void)pump(ControlsInputMode::Gameplay);
        button(code, true);
        const auto selected = pump();
        Check(selected.first.checkpoint_command == command,
            "checkpoint commands use physical buttons independent of gameplay remap and opt-in");
        no_gameplay(selected);
        button(code, true);
        Check(pump().first.checkpoint_command == CheckpointCommand::None,
            "duplicate checkpoint DOWN cannot select a second command");
        button(code, true);
        const auto closed = pump(ControlsInputMode::Gameplay, true);
        Check(closed.first.checkpoint_command == CheckpointCommand::None &&
                  !closed.second.IsHeld(kGamepadAction) && !closed.second.WasPressed(kGamepadAction),
            "held checkpoint choice cannot leak through its gameplay remap after prompt closes");
        button(code, false);
        (void)pump(ControlsInputMode::Gameplay);
        button(code, true);
        Check(pump(ControlsInputMode::Gameplay, true).second.WasPressed(kGamepadAction),
            "physical UP rearms remapped gameplay after checkpoint choice");
        button(code, false);
        (void)pump(ControlsInputMode::Gameplay);
    }
    Check(input->SetBindingProfile(DefaultInputBindingProfile()), "restore checkpoint fixture default bindings");
    (void)pump(ControlsInputMode::Gameplay);
    button(SDL_GAMEPAD_BUTTON_SOUTH, true);
    (void)pump(ControlsInputMode::Gameplay);
    button(SDL_GAMEPAD_BUTTON_SOUTH, true);
    const auto held = pump();
    Check(held.first.checkpoint_command == CheckpointCommand::None,
        "South held before prompt entry is not a fresh save");
    no_gameplay(held);
    button(SDL_GAMEPAD_BUTTON_SOUTH, false);
    (void)pump();

    for (const auto [code, command] : std::array{
             std::pair{SDL_SCANCODE_F6, CheckpointCommand::Save},
             std::pair{SDL_SCANCODE_F7, CheckpointCommand::Load},
             std::pair{SDL_SCANCODE_ESCAPE, CheckpointCommand::Cancel},
             std::pair{SDL_SCANCODE_BACKSPACE, CheckpointCommand::Cancel}})
    {
        key(code, true);
        const auto selected = pump();
        Check(selected.first.checkpoint_command == command,
            "fresh checkpoint keyboard shortcut selects its physical command");
        no_gameplay(selected);
        key(code, true, true);
        key(code, true);
        Check(pump().first.checkpoint_command == CheckpointCommand::None,
            "checkpoint keyboard repeat and duplicate DOWN cannot repeat command");
        key(code, false);
        (void)pump();
    }
    key(SDL_SCANCODE_F6, true);
    (void)pump(ControlsInputMode::Gameplay);
    key(SDL_SCANCODE_F6, true);
    Check(pump().first.checkpoint_command == CheckpointCommand::None,
        "F6 held before prompt entry cannot save");
    key(SDL_SCANCODE_F6, false);
    (void)pump();
    key(SDL_SCANCODE_A, true);
    Check(PushMouseButton(true, window_id) &&
              PushMouseMotion(window_id, 10.0F, 20.0F, 8.0F, -4.0F) &&
              PushMouseButton(true, window_id, 0.0F, 0.0F, SDL_BUTTON_RIGHT),
        "checkpoint modal gameplay pointer samples queue");
    axis(SDL_GAMEPAD_AXIS_LEFTX);
    axis(SDL_GAMEPAD_AXIS_RIGHTY);
    key(SDL_SCANCODE_F12, true);
    const auto screenshot = pump();
    Check(screenshot.first.screenshot_requested &&
              screenshot.first.checkpoint_command == CheckpointCommand::None,
        "F12 remains screenshot-only in checkpoint prompt");
    no_gameplay(screenshot);
    key(SDL_SCANCODE_F12, false);
    key(SDL_SCANCODE_A, false);
    Check(PushMouseButton(false, window_id) &&
              PushMouseButton(false, window_id, 0.0F, 0.0F, SDL_BUTTON_RIGHT),
        "checkpoint modal pointer releases queue");
    (void)pump();

    for (const bool reversed : {false, true})
    {
        button(reversed ? SDL_GAMEPAD_BUTTON_WEST : SDL_GAMEPAD_BUTTON_SOUTH, true);
        button(reversed ? SDL_GAMEPAD_BUTTON_SOUTH : SDL_GAMEPAD_BUTTON_WEST, true);
        Check(pump().first.checkpoint_command == CheckpointCommand::Cancel,
            "simultaneous save and load cancel regardless of queue order");
        button(SDL_GAMEPAD_BUTTON_SOUTH, false);
        button(SDL_GAMEPAD_BUTTON_WEST, false);
        (void)pump();
        if (reversed)
            button(SDL_GAMEPAD_BUTTON_EAST, true);
        key(SDL_SCANCODE_F6, true);
        if (!reversed)
            button(SDL_GAMEPAD_BUTTON_EAST, true);
        Check(pump().first.checkpoint_command == CheckpointCommand::Cancel,
            "physical cancel beats keyboard save regardless of queue order");
        key(SDL_SCANCODE_F6, false);
        button(SDL_GAMEPAD_BUTTON_EAST, false);
        (void)pump();
    }
    for (const Uint32 type : {SDL_EVENT_WINDOW_FOCUS_LOST, SDL_EVENT_QUIT,
             SDL_EVENT_WINDOW_CLOSE_REQUESTED, SDL_EVENT_GAMEPAD_REMOVED})
    {
        for (const bool interrupt_first : {false, true})
        {
            for (const auto choice : {SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_WEST})
            {
                SDL_Event interrupt{};
                interrupt.type = type;
                if (type == SDL_EVENT_GAMEPAD_REMOVED)
                    interrupt.gdevice.which = primary_id;
                if (interrupt_first)
                    Check(PushEvent(interrupt), "checkpoint interruption queues before choice");
                button(choice, true);
                if (!interrupt_first)
                    Check(PushEvent(interrupt), "checkpoint interruption queues after choice");
                const auto interrupted = pump();
                Check(interrupted.first.checkpoint_command == CheckpointCommand::Cancel &&
                          (type != SDL_EVENT_WINDOW_FOCUS_LOST || interrupted.first.window_focus_lost) &&
                          ((type != SDL_EVENT_QUIT && type != SDL_EVENT_WINDOW_CLOSE_REQUESTED) ||
                              interrupted.first.quit_requested),
                    "focus, quit, close and primary disconnect override checkpoint writes in either event order");
                no_gameplay(interrupted);
                button(choice, false);
                (void)pump();
            }
        }
    }
}
void CheckExpandedKeysAndInputTuning(const omega::app::SdlPlatformService& platform,
    omega::runtime::LogService& log, const SDL_JoystickID primary_id,
    const SDL_WindowID window_id)
{
    using namespace omega::runtime;
    using omega::app::ControlsCommand;
    using omega::app::ControlsInputMode;
    using omega::app::SdlInputService;

    // 1. Verify all 33 expanded NeutralKeyCode <-> SDL_SCANCODE_* mappings and Capturing round-trip.
    constexpr std::array<std::pair<NeutralKeyCode, SDL_Scancode>, 33U> kExpandedKeys{{
        {NeutralKeyCode::RightShift, SDL_SCANCODE_RSHIFT},
        {NeutralKeyCode::RightCtrl, SDL_SCANCODE_RCTRL},
        {NeutralKeyCode::LeftAlt, SDL_SCANCODE_LALT},
        {NeutralKeyCode::RightAlt, SDL_SCANCODE_RALT},
        {NeutralKeyCode::Home, SDL_SCANCODE_HOME},
        {NeutralKeyCode::End, SDL_SCANCODE_END},
        {NeutralKeyCode::Insert, SDL_SCANCODE_INSERT},
        {NeutralKeyCode::Delete, SDL_SCANCODE_DELETE},
        {NeutralKeyCode::Minus, SDL_SCANCODE_MINUS},
        {NeutralKeyCode::Equals, SDL_SCANCODE_EQUALS},
        {NeutralKeyCode::Comma, SDL_SCANCODE_COMMA},
        {NeutralKeyCode::Period, SDL_SCANCODE_PERIOD},
        {NeutralKeyCode::Slash, SDL_SCANCODE_SLASH},
        {NeutralKeyCode::Semicolon, SDL_SCANCODE_SEMICOLON},
        {NeutralKeyCode::Apostrophe, SDL_SCANCODE_APOSTROPHE},
        {NeutralKeyCode::Backslash, SDL_SCANCODE_BACKSLASH},
        {NeutralKeyCode::Grave, SDL_SCANCODE_GRAVE},
        {NeutralKeyCode::CapsLock, SDL_SCANCODE_CAPSLOCK},
        {NeutralKeyCode::Kp0, SDL_SCANCODE_KP_0},
        {NeutralKeyCode::Kp1, SDL_SCANCODE_KP_1},
        {NeutralKeyCode::Kp2, SDL_SCANCODE_KP_2},
        {NeutralKeyCode::Kp3, SDL_SCANCODE_KP_3},
        {NeutralKeyCode::Kp4, SDL_SCANCODE_KP_4},
        {NeutralKeyCode::Kp5, SDL_SCANCODE_KP_5},
        {NeutralKeyCode::Kp6, SDL_SCANCODE_KP_6},
        {NeutralKeyCode::Kp7, SDL_SCANCODE_KP_7},
        {NeutralKeyCode::Kp8, SDL_SCANCODE_KP_8},
        {NeutralKeyCode::Kp9, SDL_SCANCODE_KP_9},
        {NeutralKeyCode::KpPeriod, SDL_SCANCODE_KP_PERIOD},
        {NeutralKeyCode::KpPlus, SDL_SCANCODE_KP_PLUS},
        {NeutralKeyCode::KpMinus, SDL_SCANCODE_KP_MINUS},
        {NeutralKeyCode::KpMultiply, SDL_SCANCODE_KP_MULTIPLY},
        {NeutralKeyCode::KpDivide, SDL_SCANCODE_KP_DIVIDE},
    }};
    constexpr std::array bindings{
        InputBinding{.device = InputDevice::Keyboard, .code = kKeyboardCode,
            .action = kKeyboardAction},
    };
    auto table = InputBindingTable::FromBindings(bindings);
    auto tracker = table ? InputTracker::Create(std::move(*table), 64U)
                         : std::unexpected(std::string{"missing table"});
    auto input = SdlInputService::Create(platform, true);
    Check(tracker.has_value() && input.has_value(),
        "expanded-key and tuning fixture initializes");
    if (!tracker || !input)
        return;

    const auto pump = [&](const ControlsInputMode mode) {
        const auto result = input->PumpEvents(*tracker, log, mode);
        (void)tracker->EndFrame();
        return result;
    };
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    for (const auto& [neutral, scancode] : kExpandedKeys)
    {
        Check(SdlInputService::KeyboardScancode(neutral) ==
                  static_cast<std::uint16_t>(scancode),
            "KeyboardScancode maps expanded NeutralKeyCode to expected SDL scancode");
        Check(PushKey(true, false, scancode) && PushKey(false, false, scancode),
            "expanded capture key queues");
        const auto captured = pump(ControlsInputMode::Capturing);
        Check(captured.controls_command == ControlsCommand::Bind &&
                  captured.captured_binding == NeutralControlBinding::Key(neutral),
            "Capturing binds expanded SDL scancode to exact NeutralKeyCode");
    }

    // 2. Delete clears in Browsing and binds NeutralKeyCode::Delete in Capturing.
    Check(PushKey(true, false, SDL_SCANCODE_DELETE) &&
              PushKey(false, false, SDL_SCANCODE_DELETE),
        "Delete browsing event queues");
    Check(pump(ControlsInputMode::Browsing).controls_command == ControlsCommand::Clear,
        "Delete continues to issue Clear in Browsing mode");
    Check(PushKey(true, false, SDL_SCANCODE_DELETE) &&
              PushKey(false, false, SDL_SCANCODE_DELETE),
        "Delete capture event queues");
    const auto del_capture = pump(ControlsInputMode::Capturing);
    Check(del_capture.controls_command == ControlsCommand::Bind &&
              del_capture.captured_binding ==
                  NeutralControlBinding::Key(NeutralKeyCode::Delete),
        "Delete binds NeutralKeyCode::Delete in Capturing mode");

    // 3. Page toggle shortcuts in Browsing ([ / ] / RB) do not interfere with Capturing.
    for (const SDL_Scancode key : {SDL_SCANCODE_LEFTBRACKET, SDL_SCANCODE_RIGHTBRACKET})
    {
        Check(PushKey(true, false, key) && PushKey(false, false, key),
            "page shortcut key queues");
        Check(pump(ControlsInputMode::Browsing).controls_command == ControlsCommand::OtherPage,
            "bracket keys toggle Controls page in Browsing mode");
    }
    Check(PushGamepadButton(primary_id, true, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) &&
              PushGamepadButton(primary_id, false, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER),
        "RB page shortcut queues");
    Check(pump(ControlsInputMode::Browsing).controls_command == ControlsCommand::OtherPage,
        "primary pad RightShoulder toggles Controls page in Browsing mode");

    // 4. InputTuningProfile validation and all 6 tuning fields.
    InputTuningProfile bad_deadzone{};
    bad_deadzone.gamepad_deadzone_percent = kMaxGamepadDeadzonePercent + 1U;
    InputTuningProfile bad_look_low{};
    bad_look_low.gamepad_look_sensitivity_percent = kMinSensitivityPercent - 1U;
    InputTuningProfile bad_mouse_high{};
    bad_mouse_high.mouse_sensitivity_percent = kMaxSensitivityPercent + 1U;
    Check(!input->SetInputTuning(bad_deadzone) &&
              !input->SetInputTuning(bad_look_low) &&
              !input->SetInputTuning(bad_mouse_high) &&
              input->InputTuning() == InputTuningProfile{},
        "SetInputTuning rejects out-of-range settings fail-closed without mutating state");

    InputBindingProfile bad_profile = DefaultInputBindingProfile();
    bad_profile.tuning = bad_mouse_high;
    Check(!input->SetBindingProfile(bad_profile),
        "SetBindingProfile rejects a profile with out-of-range tuning");

    const auto push_axis = [&](const SDL_GamepadAxis kind, const Sint16 value) {
        SDL_Event event{};
        event.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
        event.gaxis.which = primary_id;
        event.gaxis.axis = static_cast<Uint8>(kind);
        event.gaxis.value = value;
        Check(PushEvent(event), "tuning axis event queues");
    };

    // Deadzone 0% allows 10% drift; deadzone 50% zeroes 40% deflection.
    InputTuningProfile zero_dz{};
    zero_dz.gamepad_deadzone_percent = 0U;
    Check(input->SetInputTuning(zero_dz), "0% deadzone applies");
    push_axis(SDL_GAMEPAD_AXIS_LEFTX, 3277); // ~0.10
    push_axis(SDL_GAMEPAD_AXIS_LEFTY, 0);
    auto sample = pump(ControlsInputMode::Gameplay);
    Check(sample.move_x > 0.09F && sample.move_x < 0.11F && sample.move_y == 0.0F,
        "0% deadzone preserves small stick deflection without division by zero");

    InputTuningProfile high_dz{};
    high_dz.gamepad_deadzone_percent = 50U;
    Check(input->SetInputTuning(high_dz), "50% deadzone applies");
    push_axis(SDL_GAMEPAD_AXIS_LEFTX, 13107); // ~0.40 < 0.50
    sample = pump(ControlsInputMode::Gameplay);
    Check(sample.move_x == 0.0F && sample.move_y == 0.0F,
        "50% deadzone suppresses 40% stick deflection");

    // Look sensitivity (200%) + invert Y + stick swap.
    InputTuningProfile look_tuning{};
    look_tuning.gamepad_deadzone_percent = 0U;
    look_tuning.gamepad_look_sensitivity_percent = 200U;
    look_tuning.gamepad_invert_y = true;
    look_tuning.gamepad_swap_sticks = false;
    Check(input->SetInputTuning(look_tuning), "look sensitivity + invert Y applies");
    push_axis(SDL_GAMEPAD_AXIS_LEFTX, 16384);   // +0.5
    push_axis(SDL_GAMEPAD_AXIS_LEFTY, 0);
    push_axis(SDL_GAMEPAD_AXIS_RIGHTX, 16384);  // +0.5 -> look_x ~ +1.0
    push_axis(SDL_GAMEPAD_AXIS_RIGHTY, -16384); // up (+0.5 before invert) -> look_y ~ -1.0
    sample = pump(ControlsInputMode::Gameplay);
    Check(std::fabs(sample.move_x - 0.5F) < 0.02F &&
              std::fabs(sample.look_x - 1.0F) < 0.02F &&
              std::fabs(sample.look_y - (-1.0F)) < 0.02F,
        "gamepad look sensitivity scales look axes and invert_y flips look_y only");

    look_tuning.gamepad_swap_sticks = true;
    Check(input->SetInputTuning(look_tuning), "stick swap applies");
    push_axis(SDL_GAMEPAD_AXIS_LEFTX, 16384);   // now feeds look_x (~ +1.0)
    push_axis(SDL_GAMEPAD_AXIS_LEFTY, -16384);  // now feeds look_y (~ -1.0)
    push_axis(SDL_GAMEPAD_AXIS_RIGHTX, -16384); // now feeds move_x (~ -0.5)
    push_axis(SDL_GAMEPAD_AXIS_RIGHTY, 0);
    sample = pump(ControlsInputMode::Gameplay);
    Check(std::fabs(sample.move_x - (-0.5F)) < 0.02F &&
              std::fabs(sample.look_x - 1.0F) < 0.02F &&
              std::fabs(sample.look_y - (-1.0F)) < 0.02F,
        "gamepad_swap_sticks routes right stick to move and left stick to look with look tuning");

    // Mouse sensitivity (200%) + invert Y, keeping right_mouse_held physical.
    InputTuningProfile mouse_tuning{};
    mouse_tuning.mouse_sensitivity_percent = 200U;
    mouse_tuning.mouse_invert_y = true;
    Check(input->SetInputTuning(mouse_tuning), "mouse sensitivity + invert Y applies");
    Check(PushMouseButton(true, window_id, 50.0F, 50.0F, SDL_BUTTON_RIGHT) &&
              PushMouseMotion(window_id, 60.0F, 55.0F, 10.0F, -4.0F),
        "mouse tuning events queue");
    sample = pump(ControlsInputMode::Gameplay);
    Check(std::fabs(sample.mouse_delta_x - 20.0F) < 1e-4F &&
              std::fabs(sample.mouse_delta_y - 8.0F) < 1e-4F &&
              sample.right_mouse_held,
        "mouse sensitivity scales deltas, invert_y flips mouse_delta_y, and right_mouse_held stays physical");
    Check(PushMouseButton(false, window_id, 60.0F, 55.0F, SDL_BUTTON_RIGHT),
        "RMB release queues");
    (void)pump(ControlsInputMode::Gameplay);

    // SetBindingProfile propagates profile.tuning into InputTuning().
    InputBindingProfile tuned_profile = DefaultInputBindingProfile();
    tuned_profile.tuning.mouse_sensitivity_percent = 50U;
    tuned_profile.tuning.mouse_invert_y = false;
    Check(input->SetBindingProfile(tuned_profile) &&
              input->InputTuning() == tuned_profile.tuning,
        "SetBindingProfile syncs embedded InputTuningProfile");
    Check(input->SetInputTuning(InputTuningProfile{}), "restore default tuning");
}

void CheckLobbyInput(const omega::app::SdlPlatformService& platform,
    omega::runtime::LogService& log, const SDL_JoystickID pad_id)
{
    using omega::app::ControlsCommand;
    using omega::app::ControlsInputMode;
    using omega::app::LobbyCommand;
    using omega::app::SdlInputService;
    using omega::runtime::InputBinding;
    using omega::runtime::InputBindingTable;
    using omega::runtime::InputDevice;
    using omega::runtime::InputTracker;

    auto input = SdlInputService::Create(platform, true);
    Check(input.has_value(), "lobby input test creates SdlInputService");
    constexpr std::array bindings{
        InputBinding{.device = InputDevice::Keyboard,
            .code = static_cast<std::uint16_t>(SDL_SCANCODE_W),
            .action = 10U},
        InputBinding{.device = InputDevice::Keyboard,
            .code = static_cast<std::uint16_t>(SDL_SCANCODE_F10),
            .action = 11U},
    };
    auto table = InputBindingTable::FromBindings(bindings);
    auto tracker = table ? InputTracker::Create(std::move(*table), 64U)
                         : std::unexpected(std::string{});
    Check(tracker.has_value(), "lobby input test creates tracker");
    if (!input || !tracker)
        return;

    const auto push_key_mod = [](const SDL_Scancode scancode, const bool down,
                                  const SDL_Keymod mod = SDL_KMOD_NONE) {
        SDL_Event event{};
        event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
        event.key.scancode = scancode;
        event.key.mod = mod;
        event.key.down = down;
        event.key.repeat = false;
        return PushEvent(event);
    };

    const auto pump = [&](const ControlsInputMode mode) {
        const auto res = input->PumpEvents(*tracker, log, mode);
        return std::pair{res, tracker->EndFrame()};
    };

    // Shift+F2 toggles lobby in Gameplay while plain F2 still opens PC Controls and F10 still quits.
    Check(push_key_mod(SDL_SCANCODE_F2, true, SDL_KMOD_LSHIFT) &&
              push_key_mod(SDL_SCANCODE_F2, false, SDL_KMOD_LSHIFT),
        "Shift+F2 events queue");
    auto [shift_f2, snap0] = pump(ControlsInputMode::Gameplay);
    Check(shift_f2.lobby_command == LobbyCommand::TogglePanel &&
              shift_f2.controls_command == ControlsCommand::None,
        "Shift+F2 emits LobbyCommand::TogglePanel in Gameplay without opening PC Controls");

    Check(push_key_mod(SDL_SCANCODE_F2, true) && push_key_mod(SDL_SCANCODE_F2, false),
        "plain F2 events queue");
    auto [plain_f2, snap1] = pump(ControlsInputMode::Gameplay);
    Check(plain_f2.controls_command == ControlsCommand::Open &&
              plain_f2.lobby_command == LobbyCommand::None,
        "plain F2 still emits ControlsCommand::Open in Gameplay");

    Check(push_key_mod(SDL_SCANCODE_F10, true) && push_key_mod(SDL_SCANCODE_F10, false),
        "F10 events queue");
    auto [f10_res, snap_f10] = pump(ControlsInputMode::Gameplay);
    Check(f10_res.lobby_command == LobbyCommand::None && snap_f10.WasPressed(11U),
        "F10 quit action stays completely untouched in Gameplay");

    // LobbyMenu maps navigation, ready, start, leave, cancel, and suppresses gameplay W.
    const std::array menu_cases{
        std::pair{SDL_SCANCODE_UP, LobbyCommand::Previous},
        std::pair{SDL_SCANCODE_DOWN, LobbyCommand::Next},
        std::pair{SDL_SCANCODE_RETURN, LobbyCommand::Primary},
        std::pair{SDL_SCANCODE_ESCAPE, LobbyCommand::Cancel},
        std::pair{SDL_SCANCODE_R, LobbyCommand::ReadyToggle},
        std::pair{SDL_SCANCODE_F5, LobbyCommand::StartMatch},
        std::pair{SDL_SCANCODE_DELETE, LobbyCommand::Leave},
    };
    for (const auto& [code, expected] : menu_cases)
    {
        Check(push_key_mod(SDL_SCANCODE_W, true) && push_key_mod(code, true) &&
                  push_key_mod(code, false) && push_key_mod(SDL_SCANCODE_W, false),
            "LobbyMenu key events queue");
        auto [res, snap] = pump(ControlsInputMode::LobbyMenu);
        Check(res.lobby_command == expected && !snap.WasPressed(10U) && !snap.IsHeld(10U),
            "LobbyMenu dispatches expected command and suppresses gameplay action");
    }

    // LobbyTextEdit captures "127.0.0.1:33333", Backspace, Return, Escape while suppressing W.
    const std::array<std::pair<SDL_Scancode, bool>, 15U> addr_keys{{
        {SDL_SCANCODE_1, false}, {SDL_SCANCODE_2, false},
        {SDL_SCANCODE_7, false}, {SDL_SCANCODE_PERIOD, false},
        {SDL_SCANCODE_0, false}, {SDL_SCANCODE_PERIOD, false},
        {SDL_SCANCODE_0, false}, {SDL_SCANCODE_PERIOD, false},
        {SDL_SCANCODE_1, false}, {SDL_SCANCODE_SEMICOLON, true},
        {SDL_SCANCODE_3, false}, {SDL_SCANCODE_3, false},
        {SDL_SCANCODE_3, false}, {SDL_SCANCODE_3, false},
        {SDL_SCANCODE_3, false},
    }};
    std::string typed;
    for (const auto& [code, shift] : addr_keys)
    {
        const SDL_Keymod mod = shift ? SDL_KMOD_LSHIFT : SDL_KMOD_NONE;
        Check(push_key_mod(code, true, mod) && push_key_mod(code, false, mod),
            "LobbyTextEdit address character queues");
        auto [res, snap] = pump(ControlsInputMode::LobbyTextEdit);
        if (res.lobby_text_char != '\0')
            typed.push_back(res.lobby_text_char);
        Check(res.lobby_command == LobbyCommand::None && !snap.WasPressed(10U),
            "LobbyTextEdit character produces no command and suppresses gameplay");
    }
    Check(typed == "127.0.0.1:33333",
        "LobbyTextEdit translates full IPv4:port string cleanly without SDL_StartTextInput");

    // Lowercase and uppercase letter + underscore + Backspace + Primary + Cancel.
    Check(push_key_mod(SDL_SCANCODE_W, true, SDL_KMOD_LSHIFT) &&
              push_key_mod(SDL_SCANCODE_W, false, SDL_KMOD_LSHIFT),
        "LobbyTextEdit Shift+W queues");
    auto [upper_w, snap_w] = pump(ControlsInputMode::LobbyTextEdit);
    Check(upper_w.lobby_text_char == 'W' && !snap_w.WasPressed(10U),
        "LobbyTextEdit translates Shift+W to 'W' while suppressing MoveForward");

    Check(push_key_mod(SDL_SCANCODE_BACKSPACE, true) &&
              push_key_mod(SDL_SCANCODE_BACKSPACE, false),
        "LobbyTextEdit Backspace queues");
    auto [bs_res, snap_bs] = pump(ControlsInputMode::LobbyTextEdit);
    Check(bs_res.lobby_command == LobbyCommand::Backspace && bs_res.lobby_text_char == '\0',
        "LobbyTextEdit Backspace emits LobbyCommand::Backspace");

    Check(push_key_mod(SDL_SCANCODE_RETURN, true) &&
              push_key_mod(SDL_SCANCODE_RETURN, false),
        "LobbyTextEdit Return queues");
    auto [ret_res, snap_ret] = pump(ControlsInputMode::LobbyTextEdit);
    Check(ret_res.lobby_command == LobbyCommand::Primary,
        "LobbyTextEdit Return emits LobbyCommand::Primary");

    Check(push_key_mod(SDL_SCANCODE_ESCAPE, true) &&
              push_key_mod(SDL_SCANCODE_ESCAPE, false),
        "LobbyTextEdit Escape queues");
    auto [esc_res, snap_esc] = pump(ControlsInputMode::LobbyTextEdit);
    Check(esc_res.lobby_command == LobbyCommand::Cancel,
        "LobbyTextEdit Escape emits LobbyCommand::Cancel");

    // Gamepad D-pad / West / Start in LobbyMenu.
    Check(PushGamepadButton(pad_id, true, SDL_GAMEPAD_BUTTON_WEST) &&
              PushGamepadButton(pad_id, false, SDL_GAMEPAD_BUTTON_WEST),
        "LobbyMenu pad West queues");
    auto [pad_ready, snap_pad] = pump(ControlsInputMode::LobbyMenu);
    Check(pad_ready.lobby_command == LobbyCommand::ReadyToggle,
        "LobbyMenu pad West emits LobbyCommand::ReadyToggle");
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
        SDL_Event disabled_axis{};
        disabled_axis.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
        disabled_axis.gaxis.which = primary_id;
        disabled_axis.gaxis.axis = static_cast<Uint8>(SDL_GAMEPAD_AXIS_LEFTX);
        disabled_axis.gaxis.value = 32767;
        Check(PushEvent(disabled_axis), "disabled controller axis event queues");
        const auto disabled_sample = keyboard_mouse_only->PumpEvents(
            tracker, log, omega::app::ControlsInputMode::Gameplay);
        (void)tracker.EndFrame();
        Check(disabled_sample.move_x == 0.0F && disabled_sample.look_y == 0.0F,
            "keyboard-only service ignores axis input even in Gameplay mode");
        disabled_axis.gaxis.axis = static_cast<Uint8>(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
        Check(PushGamepadButton(primary_id, true) && PushEvent(disabled_axis),
            "disabled controller capture events queue");
        const auto disabled_capture = keyboard_mouse_only->PumpEvents(
            tracker, log, omega::app::ControlsInputMode::Capturing);
        (void)tracker.EndFrame();
        Check(disabled_capture.controls_command == omega::app::ControlsCommand::None &&
                  !disabled_capture.captured_binding.IsBound(),
            "keyboard-only capture ignores controller buttons and triggers");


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

        {
            using omega::app::ControlsInputMode;
            using omega::runtime::BindingSlot;
            using omega::runtime::LogicalInputAction;
            using omega::runtime::NeutralControlBinding;
            using omega::runtime::NeutralMouseButton;
            const auto pump_preview = [&](const ControlsInputMode mode = ControlsInputMode::Disabled,
                                          const bool collect = true) {
                const auto result = keyboard_mouse_only->PumpEvents(tracker, log, mode, collect);
                (void)tracker.EndFrame();
                return result;
            };
            SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
            int pixel_width = 0;
            int pixel_height = 0;
            Check(SDL_GetWindowSizeInPixels(pointer_window, &pixel_width, &pixel_height) &&
                      pixel_width > 0 && pixel_height > 0,
                "preview fixture exposes positive drawable pixel dimensions");
            Check(PushMouseMotion(pointer_window_id, 100.0F, 100.0F) &&
                      PushMouseMotion(pointer_window_id, 200.0F, 150.0F),
                "preview hover motions enter the queue");
            const auto hover = pump_preview();
            Check(hover.preview_pointer && !hover.preview_pointer->pressed &&
                      hover.preview_pointer->position == PointerPositionQ16{16'384U, 16'384U} &&
                      hover.preview_pointer->width_pixels == static_cast<std::uint32_t>(pixel_width) &&
                      hover.preview_pointer->height_pixels == static_cast<std::uint32_t>(pixel_height),
                "preview uses latest actual motion and drawable dimensions");
            Check(!pump_preview().preview_pointer,
                "preview hover does not persist across pumps");
            Check(PushMouseMotion(pointer_window_id, 200.0F, 150.0F),
                "opt-out preview motion enters the queue");
            Check(!pump_preview(ControlsInputMode::Disabled, false).preview_pointer,
                "preview collection is opt-in");
            Check(PushMouseMotion(pointer_window_id, 100.0F, 100.0F) &&
                      PushMouseButton(true, pointer_window_id, 200.0F, 150.0F) &&
                      PushMouseMotion(pointer_window_id, 400.0F, 300.0F) &&
                      PushMouseButton(false, pointer_window_id, 400.0F, 300.0F) &&
                      PushMouseButton(true, pointer_window_id, 600.0F, 450.0F) &&
                      PushMouseButton(false, pointer_window_id, 600.0F, 450.0F),
                "preview press arbitration events enter the queue");
            const auto press = pump_preview();
            Check(press.preview_pointer && press.preview_pointer->pressed &&
                      press.preview_pointer->position == PointerPositionQ16{16'384U, 16'384U},
                "first Fire press wins over earlier hover, later motion, release and second press");
            Check(!pump_preview().preview_pointer,
                "preview press does not persist across pumps");

            for (const float invalid_x : {-1.0F, 800.0F,
                     std::numeric_limits<float>::quiet_NaN(),
                     std::numeric_limits<float>::infinity()})
            {
                Check(PushMouseMotion(pointer_window_id, 200.0F, 150.0F) &&
                          PushMouseMotion(pointer_window_id, invalid_x, 100.0F),
                    "invalid preview hover enters the queue after valid hover");
                Check(!pump_preview().preview_pointer,
                    "latest invalid or outside hover clears earlier hover");
                Check(PushMouseButton(true, pointer_window_id, invalid_x, 100.0F) &&
                          PushMouseButton(false, pointer_window_id, invalid_x, 100.0F) &&
                          PushMouseMotion(pointer_window_id, 200.0F, 150.0F),
                    "invalid preview press enters the queue");
                const auto invalid = pump_preview();
                Check(invalid.preview_pointer && invalid.preview_pointer->pressed &&
                          invalid.preview_pointer->width_pixels == 0U &&
                          invalid.preview_pointer->height_pixels == 0U,
                    "invalid Fire press is preserved as a miss despite later valid hover");
            }
            Check(PushMouseButton(true, std::numeric_limits<SDL_WindowID>::max()) &&
                      PushMouseButton(false), "unknown-window preview press enters the queue");
            const auto unknown_window = pump_preview();
            Check(unknown_window.preview_pointer && unknown_window.preview_pointer->pressed &&
                      unknown_window.preview_pointer->width_pixels == 0U &&
                      unknown_window.preview_pointer->height_pixels == 0U,
                "unknown-window Fire press is preserved as a miss");

            auto remapped = omega::runtime::DefaultInputBindingProfile();
            Check(omega::runtime::RebindAction(remapped, LogicalInputAction::PrimaryFire,
                      BindingSlot::Primary, NeutralControlBinding::Mouse(NeutralMouseButton::Right),
                      omega::runtime::RebindConflictPolicy::SwapWithConflictingSlot).has_value() &&
                      keyboard_mouse_only->SetBindingProfile(remapped),
                "preview Fire binding swaps to right mouse");
            Check(PushMouseButton(true, pointer_window_id, 200.0F, 150.0F) &&
                      PushMouseButton(false, pointer_window_id),
                "rebound-away left preview press enters the queue");
            Check(!pump_preview().preview_pointer,
                "preview ignores rebound-away Fire button and releases");
            Check(PushMouseButton(true, pointer_window_id, 400.0F, 300.0F, SDL_BUTTON_RIGHT) &&
                      PushMouseButton(false, pointer_window_id, 400.0F, 300.0F, SDL_BUTTON_RIGHT),
                "remapped preview Fire press enters the queue");
            const auto remapped_press = pump_preview();
            Check(remapped_press.preview_pointer && remapped_press.preview_pointer->pressed &&
                      remapped_press.preview_pointer->position == PointerPositionQ16{32'768U, 32'768U},
                "preview follows active Fire profile");
            Check(keyboard_mouse_only->SetBindingProfile(omega::runtime::DefaultInputBindingProfile()),
                "preview tests restore default bindings");
            for (const auto mode : {ControlsInputMode::Gameplay,
                     ControlsInputMode::Browsing, ControlsInputMode::Capturing})
            {
                Check(PushMouseButton(true, pointer_window_id, 200.0F, 150.0F) &&
                          PushMouseMotion(pointer_window_id, 400.0F, 300.0F) &&
                          PushMouseButton(false, pointer_window_id),
                    "non-preview mode events enter the queue");
                Check(!pump_preview(mode).preview_pointer,
                    "preview collection remains disabled in gameplay and controls modal modes");
            }
            for (const auto terminal : {SDL_EVENT_WINDOW_FOCUS_LOST, SDL_EVENT_QUIT,
                     SDL_EVENT_WINDOW_CLOSE_REQUESTED})
            {
                SDL_Event event{};
                event.type = terminal;
                event.window.windowID = pointer_window_id;
                Check(PushMouseButton(true, pointer_window_id, 200.0F, 150.0F) &&
                          PushEvent(event) &&
                          PushMouseMotion(pointer_window_id, 400.0F, 300.0F) &&
                          PushMouseButton(false, pointer_window_id),
                    "preview terminal event enters the queue between pointer events");
                Check(!pump_preview().preview_pointer,
                    "focus loss or quit clears and disarms preview for the rest of the pump");
            }
            keyboard_mouse_only->RequestControlReset();
            (void)pump_preview();
        }

        {
            using omega::app::ControlsInputMode;
            constexpr std::uint32_t kBrowserConfirm = 401U;
            constexpr std::array browser_bindings = {
                InputBinding{.device = InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_F1), .action = kBrowserConfirm},
                InputBinding{.device = InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_RETURN), .action = kBrowserConfirm},
            };
            auto browser_table = InputBindingTable::FromBindings(browser_bindings);
            auto browser_tracker = browser_table
                ? InputTracker::Create(std::move(*browser_table), 64U)
                : std::unexpected(std::string("missing browser table"));
            Check(browser_tracker.has_value(), "browser Confirm fixture initializes");
            if (browser_tracker)
            {
                const auto pump_browser = [&](const ControlsInputMode mode = ControlsInputMode::Gameplay,
                                              const bool collect = true) {
                    return keyboard_mouse_only->PumpEvents(*browser_tracker, log, mode, false, collect);
                };
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                for (const auto key : {SDL_SCANCODE_F1, SDL_SCANCODE_RETURN})
                {
                    Check(PushKey(true, false, key), "browser Confirm key queues");
                    const auto keyed = pump_browser();
                    Check(keyed.level_browser_back_key == (key == SDL_SCANCODE_F1) &&
                              browser_tracker->EndFrame().WasPressed(kBrowserConfirm),
                        "F1 alone marks Back while both F1 and Enter retain logical Confirm");
                    Check(PushKey(true, true, key) && PushKey(false, false, key),
                        "browser repeat and key release queue");
                    Check(!pump_browser().level_browser_back_key,
                        "repeat and release never mark browser Back");
                    (void)browser_tracker->EndFrame();
                }
                Check(!pump_browser().level_browser_back_key,
                    "browser Back is current-pump only");
                (void)browser_tracker->EndFrame();
                Check(PushMouseMotion(pointer_window_id, 200.0F, 150.0F),
                    "browser hover queues");
                const auto hover = pump_browser();
                Check(hover.preview_pointer && !hover.preview_pointer->pressed &&
                          hover.preview_pointer->position == PointerPositionQ16{16'384U, 16'384U},
                    "Gameplay browser opt-in publishes actual hover");
                (void)browser_tracker->EndFrame();
                Check(PushMouseButton(true, pointer_window_id, 200.0F, 150.0F) &&
                          PushMouseMotion(pointer_window_id, 400.0F, 300.0F) &&
                          PushMouseButton(false, pointer_window_id),
                    "browser Fire arbitration queues");
                const auto press = pump_browser();
                Check(press.preview_pointer && press.preview_pointer->pressed &&
                          press.preview_pointer->position == PointerPositionQ16{16'384U, 16'384U},
                    "browser first Fire press wins over later hover");
                (void)browser_tracker->EndFrame();
                Check(PushMouseButton(true, pointer_window_id, -1.0F, 100.0F) &&
                          PushMouseButton(false, pointer_window_id) &&
                          PushMouseMotion(pointer_window_id, 200.0F, 150.0F),
                    "invalid browser Fire press queues");
                const auto invalid = pump_browser();
                Check(invalid.preview_pointer && invalid.preview_pointer->pressed &&
                          invalid.preview_pointer->width_pixels == 0U &&
                          invalid.preview_pointer->height_pixels == 0U,
                    "browser invalid Fire press remains a miss");
                (void)browser_tracker->EndFrame();
                Check(!pump_browser().preview_pointer, "browser pointer does not persist");
                (void)browser_tracker->EndFrame();
                auto remapped = omega::runtime::DefaultInputBindingProfile();
                Check(omega::runtime::RebindAction(remapped,
                          omega::runtime::LogicalInputAction::PrimaryFire,
                          omega::runtime::BindingSlot::Primary,
                          omega::runtime::NeutralControlBinding::Mouse(
                              omega::runtime::NeutralMouseButton::Right),
                          omega::runtime::RebindConflictPolicy::SwapWithConflictingSlot).has_value() &&
                          keyboard_mouse_only->SetBindingProfile(remapped),
                    "browser Fire swaps to right mouse");
                (void)pump_browser();
                (void)browser_tracker->EndFrame();
                Check(PushMouseButton(true, pointer_window_id, 200.0F, 150.0F) &&
                          PushMouseButton(false, pointer_window_id),
                    "browser rebound-away Fire queues");
                Check(!pump_browser().preview_pointer, "browser ignores rebound-away Fire");
                (void)browser_tracker->EndFrame();
                Check(PushMouseButton(true, pointer_window_id, 400.0F, 300.0F, SDL_BUTTON_RIGHT) &&
                          PushMouseButton(false, pointer_window_id, 400.0F, 300.0F, SDL_BUTTON_RIGHT),
                    "browser remapped Fire queues");
                const auto remapped_press = pump_browser();
                Check(remapped_press.preview_pointer && remapped_press.preview_pointer->pressed &&
                          remapped_press.preview_pointer->position == PointerPositionQ16{32'768U, 32'768U},
                    "browser follows the active Fire binding");
                (void)browser_tracker->EndFrame();
                Check(keyboard_mouse_only->SetBindingProfile(omega::runtime::DefaultInputBindingProfile()),
                    "browser restores default binding profile");
                (void)pump_browser();
                (void)browser_tracker->EndFrame();
                for (const auto mode : {ControlsInputMode::Disabled, ControlsInputMode::Gameplay,
                         ControlsInputMode::Browsing, ControlsInputMode::Capturing})
                {
                    const bool collect = mode != ControlsInputMode::Gameplay;
                    Check(PushKey(true, false, SDL_SCANCODE_F1) &&
                              PushMouseMotion(pointer_window_id, 200.0F, 150.0F) &&
                              PushKey(false, false, SDL_SCANCODE_F1),
                        "excluded browser input queues");
                    const auto excluded = pump_browser(mode, collect);
                    Check(!excluded.preview_pointer && !excluded.level_browser_back_key,
                        "browser collection requires its own opt-in and Gameplay mode");
                    (void)browser_tracker->EndFrame();
                }
                for (const auto terminal : {SDL_EVENT_WINDOW_FOCUS_LOST, SDL_EVENT_QUIT,
                         SDL_EVENT_WINDOW_CLOSE_REQUESTED})
                {
                    SDL_Event event{};
                    event.type = terminal;
                    event.window.windowID = pointer_window_id;
                    Check(PushKey(true, false, SDL_SCANCODE_F1) &&
                              PushMouseMotion(pointer_window_id, 200.0F, 150.0F) && PushEvent(event) &&
                              PushKey(true, false, SDL_SCANCODE_F1) &&
                              PushMouseButton(true, pointer_window_id, 200.0F, 150.0F) &&
                              PushMouseButton(false, pointer_window_id) &&
                              PushKey(false, false, SDL_SCANCODE_F1),
                        "terminal browser event queues between input events");
                    const auto ended = pump_browser();
                    Check(!ended.preview_pointer && !ended.level_browser_back_key,
                        "terminal events clear and disarm browser pointer and Back");
                    (void)browser_tracker->EndFrame();
                }
                Check(PushKey(true, false, SDL_SCANCODE_F1) &&
                          PushMouseMotion(pointer_window_id, 200.0F, 150.0F) &&
                          PushKey(true, false, SDL_SCANCODE_F2) &&
                          PushMouseButton(true, pointer_window_id, 200.0F, 150.0F),
                    "F2 queues amid browser input");
                const auto opened = pump_browser();
                Check(opened.controls_command == omega::app::ControlsCommand::Open &&
                          !opened.preview_pointer && !opened.level_browser_back_key,
                    "F2 suppresses all same-pump browser signals");
                (void)browser_tracker->EndFrame();
                keyboard_mouse_only->RequestControlReset();
                Check(PushKey(true, false, SDL_SCANCODE_F1) &&
                          PushMouseMotion(pointer_window_id, 200.0F, 150.0F),
                    "browser input queues during requested reset");
                const auto reset = pump_browser();
                const auto reset_frame = browser_tracker->EndFrame();
                Check(!reset.preview_pointer && reset_frame.WasPressed(kBrowserConfirm) &&
                          reset.level_browser_back_key,
                    "a fresh F1 after reset remains Back even though the tracker emits Confirm");
                Check(PushKey(false, false, SDL_SCANCODE_F1) &&
                          PushKey(false, false, SDL_SCANCODE_F2) &&
                          PushMouseButton(false, pointer_window_id), "browser fixture releases input");
                (void)pump_browser();
                (void)browser_tracker->EndFrame();
                Check(PushKey(true, false, SDL_SCANCODE_F1) &&
                          PushMouseMotion(pointer_window_id, 200.0F, 150.0F),
                    "browser signals queue ahead of gameplay overflow");
                for (std::size_t i = 0U; i <= InputTracker::kMaxEventsPerFrameLimit; ++i)
                    Check(PushKey((i % 2U) == 0U), "browser overflow input queues");
                const auto overflow = pump_browser();
                Check(!overflow.preview_pointer && !overflow.level_browser_back_key,
                    "gameplay batch suppression clears browser signals");
                (void)browser_tracker->EndFrame();
            }
            keyboard_mouse_only->RequestControlReset();
        }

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

        Check(PushEvent(rmb_focus_lost) && PushKey(true) &&
                  PushMouseButton(true, pointer_window_id, 100.0F, 100.0F, SDL_BUTTON_RIGHT) &&
                  PushMouseMotion(pointer_window_id, 120.0F, 100.0F, 20.0F, 0.0F),
            "late keyboard and mouse events queue after focus loss");
        const auto interrupted = keyboard_mouse_only->PumpEvents(tracker, log);
        const auto interrupted_frame = tracker.EndFrame();
        Check(interrupted.window_focus_lost && !interrupted.right_mouse_held &&
                  !interrupted.keyboard_or_mouse_pressed && interrupted.mouse_delta_x == 0.0F &&
                  !interrupted_frame.pointer_position() && !interrupted_frame.IsHeld(kKeyboardAction) &&
                  !interrupted_frame.WasPressed(kKeyboardAction),
            "default input pump cannot re-arm keys or pointer after focus loss");
        Check(PushKey(true), "fresh key queues on the next pump");
        (void)keyboard_mouse_only->PumpEvents(tracker, log);
        Check(tracker.EndFrame().WasPressed(kKeyboardAction),
            "fresh keyboard input resumes on the next pump");
        Check(PushKey(false), "fresh key release queues");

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

        // Real gamepad axis events use the fixture's primary virtual controller.
        {
            using omega::app::ControlsInputMode;
            using omega::runtime::DefaultInputBindingProfile;
            using omega::runtime::LogicalInputAction;
            using omega::runtime::NeutralControlBinding;
            using omega::runtime::NeutralKeyCode;
            const std::array axis_bindings{
                InputBinding{InputDevice::GamepadButton, SdlInputService::kLeftTriggerCode, 301U},
                InputBinding{InputDevice::GamepadButton, SdlInputService::kRightTriggerCode, 302U},
                InputBinding{InputDevice::MouseButton, SDL_BUTTON_LEFT, 302U},
                InputBinding{InputDevice::Keyboard, SDL_SCANCODE_SPACE, 303U},
            };
            auto axis_table = InputBindingTable::FromBindings(axis_bindings);
            auto axis_tracker = InputTracker::Create(std::move(*axis_table), 64U);
            Check(axis_tracker.has_value(), "axis input tracker creates");
            if (!axis_tracker)
                return 1;
            const auto axis = [&](SDL_JoystickID id, SDL_GamepadAxis kind, Sint16 value) {
                SDL_Event event{};
                event.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
                event.gaxis.which = id;
                event.gaxis.axis = static_cast<Uint8>(kind);
                event.gaxis.value = value;
                Check(PushEvent(event), "virtual controller axis event queues");
            };
            const auto pump = [&](ControlsInputMode mode = ControlsInputMode::Gameplay) {
                return input.PumpEvents(*axis_tracker, log, mode);
            };
            axis(secondary_id, SDL_GAMEPAD_AXIS_LEFTX, 32767);
            auto sample = pump();
            (void)axis_tracker->EndFrame();
            Check(sample.move_x == 0.0F && sample.move_y == 0.0F,
                "secondary controller axes cannot move the primary");
            axis(primary_id, SDL_GAMEPAD_AXIS_LEFTX, 4000);
            axis(primary_id, SDL_GAMEPAD_AXIS_LEFTY, -4000);
            axis(primary_id, SDL_GAMEPAD_AXIS_RIGHTX, 2000);
            sample = pump();
            (void)axis_tracker->EndFrame();
            Check(sample.move_x == 0.0F && sample.move_y == 0.0F && sample.look_x == 0.0F,
                "radial dead zone removes small stick drift");
            axis(primary_id, SDL_GAMEPAD_AXIS_LEFTX, 32767);
            axis(primary_id, SDL_GAMEPAD_AXIS_LEFTY, -32768);
            axis(primary_id, SDL_GAMEPAD_AXIS_RIGHTX, -32768);
            axis(primary_id, SDL_GAMEPAD_AXIS_RIGHTY, 32767);
            sample = pump();
            (void)axis_tracker->EndFrame();
            Check(sample.move_x > 0.7F && sample.move_y > 0.7F &&
                      sample.look_x < -0.7F && sample.look_y < -0.7F &&
                      std::hypot(sample.move_x, sample.move_y) <= 1.00001F &&
                      std::hypot(sample.look_x, sample.look_y) <= 1.00001F,
                "both sticks normalize diagonal magnitude and invert SDL Y");
            auto carried = pump();
            (void)axis_tracker->EndFrame();
            Check(carried.move_x == sample.move_x && carried.look_y == sample.look_y,
                "stick positions persist between event pumps");
            axis(primary_id, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 18021);
            axis(primary_id, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 18022);
            (void)pump();
            auto triggers = axis_tracker->EndFrame();
            Check(!triggers.IsHeld(301U) && triggers.WasPressed(302U),
                "trigger threshold presses only the correct side at 55 percent");
            axis(primary_id, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 15000);
            axis(primary_id, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 32767);
            (void)pump();
            triggers = axis_tracker->EndFrame();
            Check(triggers.IsHeld(301U) && triggers.IsHeld(302U) && !triggers.WasPressed(302U),
                "trigger hysteresis retains a hold above the release threshold");
            axis(primary_id, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 13107);
            (void)pump();
            triggers = axis_tracker->EndFrame();
            Check(triggers.WasReleased(302U) && triggers.IsHeld(301U),
                "trigger release threshold clears only the released side");
            axis(primary_id, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
            (void)pump();
            Check(axis_tracker->EndFrame().IsHeld(302U), "budget test starts with Fire held");
            for (std::size_t n = 0U; n < axis_tracker->max_events_per_frame(); ++n)
                Check(PushKey((n % 2U) == 0U), "trigger release budget fixture queues keys");
            axis(primary_id, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0);
            (void)pump();
            triggers = axis_tracker->EndFrame();
            Check(triggers.rejected_event_count() == 1U && !triggers.IsHeld(302U) &&
                      triggers.WasReleased(302U) && triggers.IsHeld(301U),
                "budget rejection reconciles the released trigger without dropping the other one");
            sample = pump(ControlsInputMode::Browsing);
            triggers = axis_tracker->EndFrame();
            Check(sample.move_x == 0.0F && sample.look_y == 0.0F && !triggers.IsHeld(301U),
                "entering the editor releases trigger input and stick samples");
            axis(primary_id, SDL_GAMEPAD_AXIS_LEFTX, -32768);
            axis(primary_id, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 32767);
            sample = pump(ControlsInputMode::Disabled);
            triggers = axis_tracker->EndFrame();
            Check(sample.move_x == 0.0F && !triggers.IsHeld(301U),
                "menu and movie input modes ignore controller axes");
            sample = pump();
            (void)axis_tracker->EndFrame();
            Check(sample.move_x == 0.0F, "inactive axes cannot resume on entering gameplay");
            auto custom = DefaultInputBindingProfile();
            custom.actions[static_cast<std::size_t>(LogicalInputAction::PrimaryFire)].primary =
                NeutralControlBinding::Key(NeutralKeyCode::B);
            Check(input.SetBindingProfile(custom), "controller profile with keyboard fire applies");
            (void)pump(); (void)axis_tracker->EndFrame();
            Check(PushKey(true, false, SDL_SCANCODE_B), "keyboard fire owner presses");
            axis(primary_id, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
            (void)pump();
            Check(axis_tracker->EndFrame().IsHeld(302U), "keyboard and trigger both hold Fire");
            axis(primary_id, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0);
            (void)pump();
            Check(axis_tracker->EndFrame().IsHeld(302U), "trigger release preserves keyboard Fire");
            Check(PushKey(false, false, SDL_SCANCODE_B), "keyboard fire owner releases");
            (void)pump();
            Check(!axis_tracker->EndFrame().IsHeld(302U), "final Fire owner releases");
            axis(primary_id, SDL_GAMEPAD_AXIS_LEFTX, 32767);
            SDL_Event focus{};
            focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
            Check(PushEvent(focus), "axis focus reset queues");
            sample = pump();
            (void)axis_tracker->EndFrame();
            Check(sample.move_x == 0.0F && sample.window_focus_lost,
                "focus loss zeroes all stick samples");
            // The same trigger token can be reassigned to another logical action.
            auto trigger_jump = DefaultInputBindingProfile();
            trigger_jump.actions[static_cast<std::size_t>(LogicalInputAction::PrimaryFire)].secondary = {};
            trigger_jump.actions[static_cast<std::size_t>(LogicalInputAction::Jump)].primary =
                NeutralControlBinding::Gamepad(omega::runtime::NeutralGamepadButton::RightTrigger);
            Check(input.SetBindingProfile(trigger_jump), "trigger can be rebound to Jump");
            (void)pump(); (void)axis_tracker->EndFrame();
            axis(primary_id, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
            (void)pump();
            triggers = axis_tracker->EndFrame();
            Check(triggers.WasPressed(303U) && !triggers.IsHeld(302U),
                "rebound trigger reaches Jump instead of its previous Fire action");
            axis(primary_id, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0);
            (void)pump(); (void)axis_tracker->EndFrame();

            axis(primary_id, SDL_GAMEPAD_AXIS_LEFTX, 16384);
            axis(primary_id, SDL_GAMEPAD_AXIS_LEFTY, 0);
            sample = pump(); (void)axis_tracker->EndFrame();
            Check(sample.move_x > 0.37F && sample.move_x < 0.38F && sample.move_y == 0.0F,
                "stick response smoothly rescales the range outside the dead zone");
            for (std::size_t n = 0U; n <= InputTracker::kMaxEventsPerFrameLimit; ++n)
                Check(PushKey((n % 2U) == 0U), "axis overflow fixture queues events");
            sample = pump(); (void)axis_tracker->EndFrame();
            Check(sample.move_x == 0.0F && sample.look_x == 0.0F,
                "digital queue overflow also clears the retained axis samples");
            axis(primary_id, SDL_GAMEPAD_AXIS_LEFTX, 32767);
            sample = pump(); (void)axis_tracker->EndFrame();
            Check(sample.move_x == 1.0F, "stick reaches its full endpoint");
            Check(input.SetBindingProfile(custom), "profile replacement clears retained controller input");
            sample = pump(); (void)axis_tracker->EndFrame();
            Check(sample.move_x == 0.0F, "profile changes discard held axis samples");
            SDL_Event removed{};
            removed.type = SDL_EVENT_GAMEPAD_REMOVED;
            removed.gdevice.which = primary_id;
            axis(primary_id, SDL_GAMEPAD_AXIS_LEFTX, 32767);
            Check(PushEvent(removed), "axis disconnect event queues");
            sample = pump(); (void)axis_tracker->EndFrame();
            Check(sample.move_x == 0.0F && sample.look_y == 0.0F,
                "primary disconnect clears both controller sticks");
            Check(input.SetBindingProfile(DefaultInputBindingProfile()), "axis test restores defaults");
            (void)pump(ControlsInputMode::Disabled);
            (void)axis_tracker->EndFrame();
        }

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

        Check(PushGamepadButton(secondary_id, true, SDL_GAMEPAD_BUTTON_WEST) &&
                  PushGamepadButton(secondary_id, false, SDL_GAMEPAD_BUTTON_WEST),
            "the attached non-primary controller queues physical West");
        Check(!input.PumpEvents(tracker, log, omega::app::ControlsInputMode::Gameplay,
                   false, true).level_browser_view_pressed &&
                  tracker.EndFrame().accepted_event_count() == 0U,
            "browser View ignores the attached non-primary controller");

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

            // Browser View uses physical West regardless of the logical binding.
            // These main-thread lambdas borrow the fixture; they own no resources.
            {
                using omega::app::ControlsInputMode;
                constexpr std::array view_bindings{
                    InputBinding{InputDevice::GamepadButton,
                        static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_SOUTH), 201U},
                    InputBinding{InputDevice::GamepadButton,
                        static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_EAST), 202U},
                    InputBinding{InputDevice::GamepadButton,
                        SdlInputService::kRightTriggerCode, 203U},
                    InputBinding{InputDevice::Keyboard,
                        static_cast<std::uint16_t>(SDL_SCANCODE_LEFT), 204U}};
                auto view_table = InputBindingTable::FromBindings(view_bindings);
                auto view_tracker = view_table ? InputTracker::Create(std::move(*view_table), 64U)
                                              : std::unexpected(std::string("missing View table"));
                Check(view_tracker.has_value(), "browser View tracker initializes");
                if (view_tracker)
                {
                    const auto west = [&](const bool down, const SDL_JoystickID id) {
                        Check(PushGamepadButton(id, down, SDL_GAMEPAD_BUTTON_WEST),
                            "browser View physical button queues");
                    };
                    const auto pump_view = [&](const ControlsInputMode mode = ControlsInputMode::Gameplay,
                                               const bool browser = true) {
                        return profile_input.PumpEvents(*view_tracker, log, mode, false, browser);
                    };
                    for (const auto action : {LogicalInputAction::Confirm, LogicalInputAction::CancelBack,
                             LogicalInputAction::PrimaryFire, LogicalInputAction::MoveLeft})
                    {
                        auto collision = DefaultInputBindingProfile();
                        Check(RebindAction(collision, action, BindingSlot::Secondary,
                                  NeutralControlBinding::Gamepad(NeutralGamepadButton::West)).has_value() &&
                                  profile_input.SetBindingProfile(collision),
                            "West collision profile activates");
                        Check(SetVirtualButton(secondary_id, true, SDL_GAMEPAD_BUTTON_WEST),
                            "browser View presses on the virtual controller");
                        SDL_UpdateJoysticks();
                        const auto pressed = pump_view();
                        const auto frame = view_tracker->EndFrame();
                        Check(pressed.level_browser_view_pressed && !pressed.keyboard_or_mouse_pressed &&
                                  frame.accepted_event_count() == 0U,
                            "fresh browser West requests View without a remapped action");
                        west(true, secondary_id);
                        Check(!pump_view().level_browser_view_pressed,
                            "duplicate held West cannot request another View");
                        Check(view_tracker->EndFrame().accepted_event_count() == 0U,
                            "held shortcut cannot leak a remapped action");
                        profile_input.RequestControlReset();
                        west(true, secondary_id);
                        Check(!pump_view().level_browser_view_pressed,
                            "control reset preserves physical West freshness");
                        (void)view_tracker->EndFrame();
                        Check(SetVirtualButton(secondary_id, false, SDL_GAMEPAD_BUTTON_WEST),
                            "browser View releases on the virtual controller");
                        SDL_UpdateJoysticks();
                        Check(!pump_view(ControlsInputMode::Gameplay, false).level_browser_view_pressed,
                            "shortcut release after leaving browser cannot request View");
                        Check(view_tracker->EndFrame().accepted_event_count() == 0U,
                            "consumed shortcut release cannot leak into remapping");
                        west(true, secondary_id);
                        Check(!pump_view(ControlsInputMode::Gameplay, false).level_browser_view_pressed,
                            "normal gameplay West never requests View");
                        Check(view_tracker->EndFrame().accepted_event_count() == 1U,
                            "normal gameplay preserves the West remapped action");
                        west(true, secondary_id);
                        Check(!pump_view().level_browser_view_pressed,
                            "entering browser with West held cannot request View");
                        (void)view_tracker->EndFrame();
                        west(false, secondary_id);
                        (void)pump_view();
                        (void)view_tracker->EndFrame();
                    }
                    west(true, primary_id);
                    west(false, primary_id);
                    Check(!pump_view().level_browser_view_pressed &&
                              view_tracker->EndFrame().accepted_event_count() == 0U,
                        "non-primary West is ignored by browser View");
                    for (const auto mode : {ControlsInputMode::Disabled, ControlsInputMode::Browsing,
                             ControlsInputMode::Capturing})
                    {
                        west(true, secondary_id);
                        Check(!pump_view(mode).level_browser_view_pressed,
                            "non-gameplay modes cannot request browser View");
                        (void)view_tracker->EndFrame();
                        west(false, secondary_id);
                        (void)pump_view(mode);
                        (void)view_tracker->EndFrame();
                    }
                    for (const auto terminal : {SDL_EVENT_WINDOW_FOCUS_LOST, SDL_EVENT_QUIT,
                             SDL_EVENT_WINDOW_CLOSE_REQUESTED, SDL_EVENT_GAMEPAD_REMOVED})
                    {
                        for (const bool terminal_first : {false, true})
                        {
                            SDL_Event event{};
                            event.type = terminal;
                            event.gdevice.which = secondary_id;
                            if (!terminal_first)
                                west(true, secondary_id);
                            Check(PushEvent(event), "browser View terminal event queues");
                            if (terminal_first)
                                west(true, secondary_id);
                            const auto ended = pump_view();
                            Check(!ended.level_browser_view_pressed,
                                "terminal events suppress stale browser View requests");
                            (void)view_tracker->EndFrame();
                            if (terminal == SDL_EVENT_WINDOW_FOCUS_LOST)
                            {
                                west(true, secondary_id);
                                Check(!pump_view().level_browser_view_pressed,
                                    "focus reset cannot turn held West into a fresh View");
                                (void)view_tracker->EndFrame();
                            }
                            west(false, secondary_id);
                            (void)pump_view();
                            (void)view_tracker->EndFrame();
                        }
                    }
                    for (const bool f2_first : {false, true})
                    {
                        if (!f2_first)
                            west(true, secondary_id);
                        Check(PushKey(true, false, SDL_SCANCODE_F2), "browser View F2 queues");
                        if (f2_first)
                            west(true, secondary_id);
                        Check(!pump_view().level_browser_view_pressed &&
                                  view_tracker->EndFrame().accepted_event_count() == 0U,
                            "F2 suppresses View in either event order");
                        west(true, secondary_id);
                        Check(!pump_view().level_browser_view_pressed,
                            "F2 suppression preserves physical West freshness");
                        (void)view_tracker->EndFrame();
                        west(false, secondary_id);
                        Check(PushKey(false, false, SDL_SCANCODE_F2), "browser View F2 releases");
                        (void)pump_view();
                        (void)view_tracker->EndFrame();
                    }
                    west(true, secondary_id);
                    for (std::size_t i = 0U; i <= InputTracker::kMaxEventsPerFrameLimit; ++i)
                        Check(PushKey((i % 2U) == 0U), "browser View overflow input queues");
                    Check(!pump_view().level_browser_view_pressed &&
                              view_tracker->EndFrame().accepted_event_count() == 0U,
                        "overflow suppresses browser View and the complete logical batch");
                    west(false, secondary_id);
                    (void)pump_view();
                    (void)view_tracker->EndFrame();
                }
                Check(profile_input.SetBindingProfile(custom_profile),
                    "custom profile restores after browser View checks");
                (void)profile_input.PumpEvents(profile_tracker, log);
                (void)profile_tracker.EndFrame();
            }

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

            // Modal commands are physical controls and are never remapped into
            // gameplay. Opening discards the entire batch, including earlier
            // events, while screenshots and window lifecycle stay available.
            using omega::app::ControlsCommand;
            using omega::app::ControlsInputMode;
            Check(PushKey(true, false, SDL_SCANCODE_A) &&
                      PushMouseButton(true, pointer_window_id, 10.0F, 10.0F, SDL_BUTTON_RIGHT) &&
                      PushMouseMotion(pointer_window_id, 15.0F, 15.0F, 5.0F, 5.0F) &&
                      PushKey(true, false, SDL_SCANCODE_F2) &&
                      PushKey(true, false, SDL_SCANCODE_D),
                "opening controls batches gameplay and pointer events around F2");
            const auto opened = profile_input.PumpEvents(profile_tracker, log, ControlsInputMode::Gameplay);
            const auto opening_frame = profile_tracker.EndFrame();
            Check(opened.controls_command == ControlsCommand::Open &&
                      !opened.right_mouse_held && !opened.keyboard_or_mouse_pressed &&
                      opened.mouse_delta_x == 0.0F && opened.mouse_delta_y == 0.0F &&
                      !opening_frame.IsHeld(kLeftAction) && !opening_frame.WasPressed(kLeftAction) &&
                      !opening_frame.WasPressed(kRightAction) &&
                      !opening_frame.pointer_position().has_value(),
                "F2 suppresses every same-pump gameplay edge, held button and pointer sample");
            SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

            const std::array modal_keys{
                std::pair{SDL_SCANCODE_F2, ControlsCommand::Close},
                std::pair{SDL_SCANCODE_ESCAPE, ControlsCommand::Close},
                std::pair{SDL_SCANCODE_UP, ControlsCommand::Previous},
                std::pair{SDL_SCANCODE_DOWN, ControlsCommand::Next},
                std::pair{SDL_SCANCODE_LEFT, ControlsCommand::OtherColumn},
                std::pair{SDL_SCANCODE_RIGHT, ControlsCommand::OtherColumn},
                std::pair{SDL_SCANCODE_TAB, ControlsCommand::OtherSlot},
                std::pair{SDL_SCANCODE_RETURN, ControlsCommand::Capture},
                std::pair{SDL_SCANCODE_DELETE, ControlsCommand::Clear},
                std::pair{SDL_SCANCODE_F8, ControlsCommand::Save},
                std::pair{SDL_SCANCODE_F9, ControlsCommand::Defaults},
            };
            for (const auto& [key, command] : modal_keys)
            {
                Check(PushKey(true, false, key) && PushKey(false, false, key) &&
                          PushKey(true, false, SDL_SCANCODE_A), "browser command batch queues");
                const auto modal = profile_input.PumpEvents(profile_tracker, log, ControlsInputMode::Browsing);
                const auto frame = profile_tracker.EndFrame();
                Check(modal.controls_command == command && !frame.WasPressed(kLeftAction) &&
                          !modal.keyboard_or_mouse_pressed,
                    "browser reports one physical editor command and blocks gameplay");
            }
            // Controls pointer routing is physical, independent of preview opt-in
            // and the gameplay Fire profile. All samples are owned by this pump.
            {
                int width = 0;
                int height = 0;
                int pixel_width = 0;
                int pixel_height = 0;
                Check(SDL_GetWindowSize(pointer_window, &width, &height) &&
                          SDL_GetWindowSizeInPixels(pointer_window, &pixel_width, &pixel_height) &&
                          width > 0 && height > 0 && pixel_width > 0 && pixel_height > 0,
                    "controls pointer fixture exposes logical and drawable dimensions");
                const float x = static_cast<float>(width) / 4.0F;
                const float y = static_cast<float>(height) / 4.0F;
                const auto pump_controls = [&](const bool preview = false) {
                    const auto result = profile_input.PumpEvents(
                        profile_tracker, log, ControlsInputMode::Browsing, preview);
                    const auto frame = profile_tracker.EndFrame();
                    Check(frame.accepted_event_count() == 0U &&
                              !frame.IsHeld(kPrimaryFireAction) &&
                              !frame.IsHeld(kSecondaryTargetAction) &&
                              !frame.pointer_position() && !result.preview_pointer &&
                              !result.keyboard_or_mouse_pressed && !result.right_mouse_held &&
                              result.mouse_delta_x == 0.0F && result.mouse_delta_y == 0.0F,
                        "controls pointer events never leak into gameplay or preview");
                    return result;
                };
                auto remapped_fire = DefaultInputBindingProfile();
                Check(RebindAction(remapped_fire, LogicalInputAction::PrimaryFire,
                          BindingSlot::Primary,
                          NeutralControlBinding::Mouse(NeutralMouseButton::Right),
                          RebindConflictPolicy::SwapWithConflictingSlot).has_value() &&
                          profile_input.SetBindingProfile(remapped_fire),
                    "controls pointer fixture remaps Fire away from physical left");
                (void)pump_controls();
                for (const bool preview : {false, true})
                {
                    Check(PushMouseMotion(pointer_window_id, x / 2.0F, y / 2.0F) &&
                              PushMouseMotion(pointer_window_id, x, y) &&
                              PushMouseMotion(pointer_window_id, -1.0F, y),
                        "controls latest-valid hover batch queues");
                    const auto hover = pump_controls(preview);
                    Check(hover.controls_pointer && !hover.controls_pointer->pressed &&
                              hover.controls_pointer->position == PointerPositionQ16{16'384U, 16'384U} &&
                              hover.controls_pointer->width_pixels == static_cast<std::uint32_t>(pixel_width) &&
                              hover.controls_pointer->height_pixels == static_cast<std::uint32_t>(pixel_height),
                        "controls keeps latest valid motion regardless of preview opt-in");
                    Check(!pump_controls(preview).controls_pointer,
                        "controls hover does not persist to an empty pump");
                    Check(PushMouseMotion(pointer_window_id, x / 2.0F, y / 2.0F) &&
                              PushMouseButton(true, pointer_window_id, x, y) &&
                              PushMouseButton(false, pointer_window_id, x, y) &&
                              PushMouseMotion(pointer_window_id, x * 2.0F, y * 2.0F) &&
                              PushMouseButton(true, pointer_window_id, x * 2.0F, y * 2.0F) &&
                              PushMouseButton(false, pointer_window_id),
                        "controls first physical left press batch queues");
                    const auto click = pump_controls(preview);
                    Check(click.controls_command == ControlsCommand::None && click.controls_pointer &&
                              click.controls_pointer->pressed &&
                              click.controls_pointer->position == PointerPositionQ16{16'384U, 16'384U},
                        "first physical left press wins over hover, releases and later presses despite Fire remap");
                    Check(!pump_controls(preview).controls_pointer,
                        "controls press does not persist to an empty pump");
                }
                Check(PushMouseButton(true, pointer_window_id, x, y, SDL_BUTTON_RIGHT) &&
                          PushMouseButton(false, pointer_window_id, x, y, SDL_BUTTON_RIGHT),
                    "remapped Fire button queues in controls");
                Check(!pump_controls().controls_pointer,
                    "right Fire button cannot select a controls row");
                for (const bool click_first : {false, true})
                {
                    const auto press = [&] {
                        return PushMouseButton(true, pointer_window_id, x, y) &&
                               PushMouseButton(false, pointer_window_id);
                    };
                    Check(PushMouseMotion(pointer_window_id, x, y) &&
                              (click_first ? press() : PushKey(true, false, SDL_SCANCODE_DOWN)) &&
                              (click_first ? PushKey(true, false, SDL_SCANCODE_DOWN) : press()) &&
                              PushKey(false, false, SDL_SCANCODE_DOWN) &&
                              PushMouseMotion(pointer_window_id, x * 2.0F, y * 2.0F),
                        "controls key and click arbitration batch queues");
                    const auto elected = pump_controls();
                    Check(click_first
                              ? elected.controls_command == ControlsCommand::None &&
                                    elected.controls_pointer && elected.controls_pointer->pressed
                              : elected.controls_command == ControlsCommand::Next && !elected.controls_pointer,
                        "keyboard command and physical click win in event order while motion cannot block a command");
                }
                for (const float invalid_x : {-1.0F, static_cast<float>(width),
                         std::numeric_limits<float>::quiet_NaN(),
                         std::numeric_limits<float>::infinity()})
                {
                    Check(PushMouseButton(true, pointer_window_id, invalid_x, y) &&
                              PushMouseButton(false, pointer_window_id) &&
                              PushKey(true, false, SDL_SCANCODE_DOWN) &&
                              PushKey(false, false, SDL_SCANCODE_DOWN) &&
                              PushMouseMotion(pointer_window_id, x, y),
                        "invalid controls press precedes later useful input");
                    const auto miss = pump_controls();
                    Check(miss.controls_command == ControlsCommand::None && miss.controls_pointer &&
                              miss.controls_pointer->pressed && miss.controls_pointer->width_pixels == 0U &&
                              miss.controls_pointer->height_pixels == 0U,
                        "invalid first controls press remains a consumed miss instead of activating later input");
                }
                for (const auto terminal : {SDL_EVENT_WINDOW_FOCUS_LOST,
                         SDL_EVENT_QUIT, SDL_EVENT_WINDOW_CLOSE_REQUESTED})
                {
                    SDL_Event event{};
                    event.type = terminal;
                    event.window.windowID = pointer_window_id;
                    Check(PushMouseButton(true, pointer_window_id, x, y) &&
                              PushEvent(event) && PushMouseMotion(pointer_window_id, x, y) &&
                              PushMouseButton(false, pointer_window_id) &&
                              PushMouseButton(true, pointer_window_id, x, y) &&
                              PushMouseButton(false, pointer_window_id),
                        "controls lifecycle event interrupts pointer input");
                    Check(!pump_controls().controls_pointer,
                        "focus loss or quit clears controls pointer and disarms later events in the pump");
                }
                Check(profile_input.SetBindingProfile(DefaultInputBindingProfile()),
                    "controls pointer fixture restores default bindings");
                profile_input.RequestControlReset();
                (void)pump_controls();
                for (const auto mode : {ControlsInputMode::Disabled, ControlsInputMode::Gameplay})
                {
                    Check(PushMouseMotion(pointer_window_id, x, y) &&
                              PushMouseButton(true, pointer_window_id, x, y) &&
                              PushMouseButton(false, pointer_window_id),
                        "non-controls pointer events queue");
                    const auto result = profile_input.PumpEvents(profile_tracker, log, mode, true, true);
                    (void)profile_tracker.EndFrame();
                    Check(!result.controls_pointer,
                        "controls pointer collection stays absent outside Browsing even with other opt-ins");
                }
                profile_input.RequestControlReset();
                (void)pump_controls();
            }
            Check(PushKey(true, true, SDL_SCANCODE_DOWN) &&
                      PushKey(true, false, SDL_SCANCODE_F12), "repeat and screenshot queue in editor");
            const auto screen = profile_input.PumpEvents(profile_tracker, log, ControlsInputMode::Capturing);
            (void)profile_tracker.EndFrame();
            Check(screen.screenshot_requested && screen.controls_command == ControlsCommand::None,
                "F12 stays screenshot-only and repeats cannot capture a key");

            constexpr std::array extra_keys{
                NeutralKeyCode::B, NeutralKeyCode::C, NeutralKeyCode::G, NeutralKeyCode::H,
                NeutralKeyCode::I, NeutralKeyCode::J, NeutralKeyCode::K, NeutralKeyCode::L,
                NeutralKeyCode::M, NeutralKeyCode::N, NeutralKeyCode::O, NeutralKeyCode::P,
                NeutralKeyCode::T, NeutralKeyCode::U, NeutralKeyCode::X, NeutralKeyCode::Y,
                NeutralKeyCode::Z, NeutralKeyCode::Key3, NeutralKeyCode::Key4, NeutralKeyCode::Key5,
                NeutralKeyCode::Key6, NeutralKeyCode::Key7, NeutralKeyCode::Key8, NeutralKeyCode::Key9,
                NeutralKeyCode::LeftCtrl, NeutralKeyCode::Tab,
            };
            for (const auto key : extra_keys)
            {
                const auto code = SdlInputService::KeyboardScancode(key);
                Check(code && PushKey(true, false, static_cast<SDL_Scancode>(*code)),
                    "extended key has an SDL scancode and queues for capture");
                const auto captured = profile_input.PumpEvents(profile_tracker, log, ControlsInputMode::Capturing);
                (void)profile_tracker.EndFrame();
                Check(captured.controls_command == ControlsCommand::Bind &&
                          captured.captured_binding == NeutralControlBinding::Key(key),
                    "extended keys round-trip through physical capture");
            }
            constexpr std::array mouse_buttons{
                std::pair{static_cast<Uint8>(SDL_BUTTON_LEFT), NeutralMouseButton::Left},
                std::pair{static_cast<Uint8>(SDL_BUTTON_RIGHT), NeutralMouseButton::Right},
                std::pair{static_cast<Uint8>(SDL_BUTTON_MIDDLE), NeutralMouseButton::Middle},
                std::pair{static_cast<Uint8>(SDL_BUTTON_X1), NeutralMouseButton::X1},
                std::pair{static_cast<Uint8>(SDL_BUTTON_X2), NeutralMouseButton::X2}};
            for (const auto& [button, neutral_button] : mouse_buttons)
            {
                Check(PushMouseButton(true, pointer_window_id, 20.0F, 20.0F, button),
                    "mouse button queues for capture");
                const auto captured = profile_input.PumpEvents(profile_tracker, log, ControlsInputMode::Capturing);
                (void)profile_tracker.EndFrame();
                Check(captured.controls_command == ControlsCommand::Bind &&
                          captured.captured_binding == NeutralControlBinding::Mouse(neutral_button) &&
                          !captured.controls_pointer && !captured.right_mouse_held,
                    "mouse capture publishes a neutral button without gameplay drag");
            }
            // The remaining virtual pad is primary after the earlier removal.
            // Editor capture publishes neutral controls without running gameplay.
            const auto capture_axis = [&](const SDL_JoystickID id, const SDL_GamepadAxis axis,
                                          const Sint16 value) {
                SDL_Event event{};
                event.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
                event.gaxis.which = id;
                event.gaxis.axis = static_cast<Uint8>(axis);
                event.gaxis.value = value;
                Check(PushEvent(event), "controller capture axis queues");
            };
            const auto capture_pump = [&](const ControlsInputMode mode) {
                const auto result = profile_input.PumpEvents(profile_tracker, log, mode);
                const auto frame = profile_tracker.EndFrame();
                Check(!frame.WasPressed(kPrimaryFireAction) && !frame.IsHeld(kPrimaryFireAction) &&
                          !frame.WasPressed(kConfirmAction) && !frame.IsHeld(kConfirmAction) &&
                          !result.keyboard_or_mouse_pressed,
                    "controller capture never leaks into gameplay or menu acceptance");
                return result;
            };
            const auto editor_button = [&](const SDL_JoystickID id,
                                           const SDL_GamepadButton button, const bool down) {
                SDL_Event event{};
                event.type = down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
                event.gbutton.which = id;
                event.gbutton.button = static_cast<Uint8>(button);
                event.gbutton.down = down;
                Check(PushEvent(event), "controller editor button queues");
            };
            for (const bool click_first : {false, true})
            {
                Check(PushMouseMotion(pointer_window_id, 10.0F, 10.0F),
                    "controls hover precedes controller and click arbitration");
                if (click_first)
                    Check(PushMouseButton(true, pointer_window_id, 20.0F, 20.0F),
                        "physical left press precedes controller command");
                editor_button(secondary_id, SDL_GAMEPAD_BUTTON_DPAD_DOWN, true);
                if (!click_first)
                    Check(PushMouseButton(true, pointer_window_id, 20.0F, 20.0F),
                        "physical left press follows controller command");
                editor_button(secondary_id, SDL_GAMEPAD_BUTTON_DPAD_DOWN, false);
                Check(PushMouseButton(false, pointer_window_id) &&
                          PushMouseMotion(pointer_window_id, 30.0F, 30.0F),
                    "controls arbitration release and later motion queue");
                const auto elected = capture_pump(ControlsInputMode::Browsing);
                Check(click_first
                          ? elected.controls_command == ControlsCommand::None &&
                                elected.controls_pointer && elected.controls_pointer->pressed
                          : elected.controls_command == ControlsCommand::Next && !elected.controls_pointer,
                    "controller command and physical click win in event order while motion cannot block commands");
            }
            const std::array editor_buttons{
                std::pair{SDL_GAMEPAD_BUTTON_DPAD_UP, ControlsCommand::Previous},
                std::pair{SDL_GAMEPAD_BUTTON_DPAD_DOWN, ControlsCommand::Next},
                std::pair{SDL_GAMEPAD_BUTTON_DPAD_LEFT, ControlsCommand::OtherColumn},
                std::pair{SDL_GAMEPAD_BUTTON_DPAD_RIGHT, ControlsCommand::OtherColumn},
                std::pair{SDL_GAMEPAD_BUTTON_NORTH, ControlsCommand::OtherSlot},
                std::pair{SDL_GAMEPAD_BUTTON_SOUTH, ControlsCommand::Capture},
                std::pair{SDL_GAMEPAD_BUTTON_EAST, ControlsCommand::Close},
                std::pair{SDL_GAMEPAD_BUTTON_WEST, ControlsCommand::Clear},
                std::pair{SDL_GAMEPAD_BUTTON_START, ControlsCommand::Save},
                std::pair{SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, ControlsCommand::OtherPage},
            };
            (void)capture_pump(ControlsInputMode::Browsing);
            for (const auto& [button, command] : editor_buttons)
            {
                editor_button(secondary_id, button, true);
                const auto navigation = capture_pump(ControlsInputMode::Browsing);
                Check(navigation.controls_command == command &&
                          !navigation.captured_binding.IsBound() && navigation.move_x == 0.0F &&
                          navigation.move_y == 0.0F,
                    "fresh primary controller button selects its physical editor command");
                Check(capture_pump(ControlsInputMode::Browsing).controls_command == ControlsCommand::None,
                    "holding a controller button across frames does not repeat navigation");
                editor_button(secondary_id, button, true);
                Check(capture_pump(ControlsInputMode::Browsing).controls_command == ControlsCommand::None,
                    "held controller button cannot repeat an editor command");
                editor_button(secondary_id, button, false);
                Check(capture_pump(ControlsInputMode::Browsing).controls_command == ControlsCommand::None,
                    "controller release never selects an editor command");
                editor_button(secondary_id, button, true);
                Check(capture_pump(ControlsInputMode::Browsing).controls_command == command,
                    "release rearms the next controller editor press");
                editor_button(secondary_id, button, false);
                (void)capture_pump(ControlsInputMode::Browsing);
            }
            for (const auto& [button, command] : editor_buttons)
            {
                (void)command;
                editor_button(primary_id, button, true);
                editor_button(primary_id, button, false);
            }
            for (const auto button : {SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_GUIDE,
                     SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK,
                     SDL_GAMEPAD_BUTTON_LEFT_SHOULDER})
            {
                editor_button(secondary_id, button, true);
                editor_button(secondary_id, button, false);
            }
            capture_axis(secondary_id, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 32767);
            capture_axis(secondary_id, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 0);
            Check(capture_pump(ControlsInputMode::Browsing).controls_command == ControlsCommand::None,
                "browser ignores nonprimary buttons, unrelated buttons and trigger motion");

            editor_button(secondary_id, SDL_GAMEPAD_BUTTON_DPAD_DOWN, true);
            editor_button(secondary_id, SDL_GAMEPAD_BUTTON_SOUTH, true);
            Check(capture_pump(ControlsInputMode::Browsing).controls_command == ControlsCommand::Next,
                "first controller command wins a browser event batch");
            editor_button(secondary_id, SDL_GAMEPAD_BUTTON_DPAD_DOWN, false);
            editor_button(secondary_id, SDL_GAMEPAD_BUTTON_SOUTH, false);
            (void)capture_pump(ControlsInputMode::Browsing);
            Check(PushKey(true, false, SDL_SCANCODE_UP), "keyboard-first editor batch queues");
            editor_button(secondary_id, SDL_GAMEPAD_BUTTON_START, true);
            Check(capture_pump(ControlsInputMode::Browsing).controls_command == ControlsCommand::Previous,
                "earlier keyboard command wins over a later controller command");
            editor_button(secondary_id, SDL_GAMEPAD_BUTTON_START, false);
            Check(PushKey(false, false, SDL_SCANCODE_UP), "keyboard-first editor key releases");
            (void)capture_pump(ControlsInputMode::Browsing);
            editor_button(secondary_id, SDL_GAMEPAD_BUTTON_WEST, true);
            Check(PushKey(true, false, SDL_SCANCODE_DOWN), "controller-first editor batch queues");
            Check(capture_pump(ControlsInputMode::Browsing).controls_command == ControlsCommand::Clear,
                "earlier controller command wins over a later keyboard command");
            editor_button(secondary_id, SDL_GAMEPAD_BUTTON_WEST, false);
            Check(PushKey(false, false, SDL_SCANCODE_DOWN), "controller-first editor key releases");
            (void)capture_pump(ControlsInputMode::Browsing);

            editor_button(secondary_id, SDL_GAMEPAD_BUTTON_SOUTH, true);
            Check(capture_pump(ControlsInputMode::Browsing).controls_command == ControlsCommand::Capture,
                "South requests capture while browsing");
            editor_button(secondary_id, SDL_GAMEPAD_BUTTON_SOUTH, true);
            Check(capture_pump(ControlsInputMode::Capturing).controls_command == ControlsCommand::None,
                "holding the capture opener cannot bind it on capture entry");
            editor_button(secondary_id, SDL_GAMEPAD_BUTTON_SOUTH, false);
            Check(capture_pump(ControlsInputMode::Capturing).controls_command == ControlsCommand::None,
                "releasing the capture opener does not bind it");
            const auto after_browser = profile_input.PumpEvents(profile_tracker, log, ControlsInputMode::Gameplay);
            const auto after_browser_frame = profile_tracker.EndFrame();
            Check(after_browser.controls_command == ControlsCommand::None &&
                      !after_browser_frame.IsHeld(kConfirmAction) &&
                      !after_browser_frame.WasPressed(kConfirmAction),
                "controller editor input leaves no delayed gameplay acceptance");
            (void)capture_pump(ControlsInputMode::Browsing);
            Check(PushGamepadButton(primary_id, true), "nonprimary capture button queues");
            capture_axis(primary_id, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
            capture_axis(secondary_id, SDL_GAMEPAD_AXIS_LEFTX, 32767);
            auto pad_capture = capture_pump(ControlsInputMode::Capturing);
            Check(pad_capture.controls_command == ControlsCommand::None &&
                      !pad_capture.captured_binding.IsBound() && pad_capture.move_x == 0.0F,
                "capture ignores a nonprimary controller and stick motion");
            for (const auto& [button, neutral] : std::array{
                     std::pair{SDL_GAMEPAD_BUTTON_SOUTH, NeutralGamepadButton::South},
                     std::pair{SDL_GAMEPAD_BUTTON_WEST, NeutralGamepadButton::West},
                     std::pair{SDL_GAMEPAD_BUTTON_EAST, NeutralGamepadButton::East},
                     std::pair{SDL_GAMEPAD_BUTTON_NORTH, NeutralGamepadButton::North},
                     std::pair{SDL_GAMEPAD_BUTTON_START, NeutralGamepadButton::Start},
                     std::pair{SDL_GAMEPAD_BUTTON_DPAD_UP, NeutralGamepadButton::DpadUp},
                     std::pair{SDL_GAMEPAD_BUTTON_DPAD_DOWN, NeutralGamepadButton::DpadDown},
                     std::pair{SDL_GAMEPAD_BUTTON_DPAD_LEFT, NeutralGamepadButton::DpadLeft},
                     std::pair{SDL_GAMEPAD_BUTTON_DPAD_RIGHT, NeutralGamepadButton::DpadRight}})
            {
                SDL_Event event{};
                event.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
                event.gbutton.which = secondary_id;
                event.gbutton.button = static_cast<Uint8>(button);
                event.gbutton.down = true;
                Check(PushEvent(event), "primary capture button queues");
                pad_capture = capture_pump(ControlsInputMode::Capturing);
                Check(pad_capture.controls_command == ControlsCommand::Bind &&
                          pad_capture.captured_binding == NeutralControlBinding::Gamepad(neutral),
                    "primary controller buttons capture their canonical neutral binding");
                event.type = SDL_EVENT_GAMEPAD_BUTTON_UP;
                event.gbutton.down = false;
                Check(PushEvent(event), "captured controller button releases");
                (void)capture_pump(ControlsInputMode::Browsing);
            }
            for (const auto& [axis, neutral] : std::array{
                     std::pair{SDL_GAMEPAD_AXIS_LEFT_TRIGGER, NeutralGamepadButton::LeftTrigger},
                     std::pair{SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, NeutralGamepadButton::RightTrigger}})
            {
                capture_axis(secondary_id, axis, 0);
                (void)capture_pump(ControlsInputMode::Browsing);
                capture_axis(secondary_id, axis, 18021);
                pad_capture = capture_pump(ControlsInputMode::Capturing);
                Check(pad_capture.controls_command == ControlsCommand::None,
                    "subthreshold trigger motion cannot select a binding");
                capture_axis(secondary_id, axis, 18022);
                pad_capture = capture_pump(ControlsInputMode::Capturing);
                Check(pad_capture.controls_command == ControlsCommand::Bind &&
                          pad_capture.captured_binding == NeutralControlBinding::Gamepad(neutral),
                    "fresh trigger threshold captures the correct canonical side");
                capture_axis(secondary_id, axis, 32767);
                (void)capture_pump(ControlsInputMode::Browsing);
                capture_axis(secondary_id, axis, 32767);
                pad_capture = capture_pump(ControlsInputMode::Capturing);
                Check(pad_capture.controls_command == ControlsCommand::None,
                    "held trigger on capture entry cannot immediately bind");
                capture_axis(secondary_id, axis, 13108);
                pad_capture = capture_pump(ControlsInputMode::Capturing);
                Check(pad_capture.controls_command == ControlsCommand::None,
                    "trigger must reach its release threshold before capture rearms");
                capture_axis(secondary_id, axis, 13107);
                pad_capture = capture_pump(ControlsInputMode::Capturing);
                Check(pad_capture.controls_command == ControlsCommand::None,
                    "release alone does not capture a trigger");
                capture_axis(secondary_id, axis, 18022);
                pad_capture = capture_pump(ControlsInputMode::Capturing);
                Check(pad_capture.controls_command == ControlsCommand::Bind &&
                          pad_capture.captured_binding == NeutralControlBinding::Gamepad(neutral),
                    "released held trigger rearms and captures a subsequent press");
                capture_axis(secondary_id, axis, 0);
                (void)capture_pump(ControlsInputMode::Browsing);
            }

            Check(PushKey(true, false, SDL_SCANCODE_F11), "unsupported key queues");
            Check(profile_input.PumpEvents(profile_tracker, log, ControlsInputMode::Capturing)
                      .controls_command == ControlsCommand::Unsupported,
                "unsupported capture produces explicit feedback");
            (void)profile_tracker.EndFrame();
            Check(PushKey(true, false, SDL_SCANCODE_ESCAPE), "capture cancel queues");
            Check(profile_input.PumpEvents(profile_tracker, log, ControlsInputMode::Capturing)
                      .controls_command == ControlsCommand::Cancel,
                "Escape cancels binding capture");
            (void)profile_tracker.EndFrame();
            SDL_Event lost{};
            lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
            Check(PushKey(true, false, SDL_SCANCODE_B) && PushEvent(lost) &&
                      PushKey(true, false, SDL_SCANCODE_C), "focus loss interrupts a capture batch");
            const auto disarmed = profile_input.PumpEvents(profile_tracker, log, ControlsInputMode::Capturing);
            (void)profile_tracker.EndFrame();
            Check(disarmed.window_focus_lost && disarmed.controls_command == ControlsCommand::Cancel &&
                      !disarmed.captured_binding.IsBound(),
                "focus loss disarms a pending capture and ignores later keys");

            editor_button(secondary_id, SDL_GAMEPAD_BUTTON_START, true);
            Check(PushEvent(lost), "focus loss interrupts controller save");
            editor_button(secondary_id, SDL_GAMEPAD_BUTTON_SOUTH, true);
            const auto interrupted = capture_pump(ControlsInputMode::Browsing);
            Check(interrupted.window_focus_lost &&
                      interrupted.controls_command == ControlsCommand::None,
                "focus loss drops save and suppresses later controller actions in the pump");
            editor_button(secondary_id, SDL_GAMEPAD_BUTTON_SOUTH, true);
            Check(capture_pump(ControlsInputMode::Capturing).controls_command == ControlsCommand::None,
                "the held button after focus loss cannot bind on a repeated down");
            editor_button(secondary_id, SDL_GAMEPAD_BUTTON_START, false);
            editor_button(secondary_id, SDL_GAMEPAD_BUTTON_SOUTH, false);
            editor_button(secondary_id, SDL_GAMEPAD_BUTTON_START, true);
            Check(PushEvent(lost), "focus loss interrupts controller capture");
            const auto interrupted_capture = capture_pump(ControlsInputMode::Capturing);
            Check(interrupted_capture.controls_command == ControlsCommand::Cancel &&
                      !interrupted_capture.captured_binding.IsBound(),
                "a controller binding pending at focus loss is discarded");

            // Simulate removal with Start held. SDL will immediately reopen
            // the still-attached virtual device, just as in the ownership test.
            SDL_Event remove_held{};
            remove_held.type = SDL_EVENT_GAMEPAD_REMOVED;
            remove_held.gdevice.which = secondary_id;
            Check(PushEvent(remove_held), "editor controller removal queues");
            Check(capture_pump(ControlsInputMode::Browsing).controls_command == ControlsCommand::None,
                "controller removal does not activate the editor");
            editor_button(secondary_id, SDL_GAMEPAD_BUTTON_START, true);
            Check(capture_pump(ControlsInputMode::Browsing).controls_command == ControlsCommand::Save,
                "a reopened controller starts without a stale held-button latch");
            editor_button(secondary_id, SDL_GAMEPAD_BUTTON_START, false);
            (void)capture_pump(ControlsInputMode::Browsing);

            for (std::size_t i = 0U; i <= InputTracker::kMaxEventsPerFrameLimit; ++i)
                Check(PushKey((i % 2U) == 0U, false, SDL_SCANCODE_A),
                    "bounded gameplay batch overflow queues alternating edges");
            const auto overflow = profile_input.PumpEvents(profile_tracker, log, ControlsInputMode::Gameplay);
            const auto overflow_frame = profile_tracker.EndFrame();
            Check(overflow.controls_command == ControlsCommand::None &&
                      !overflow_frame.WasPressed(kLeftAction) && !overflow_frame.IsHeld(kLeftAction),
                "overflow drops the complete gameplay batch without partial pressed edges");

            // Every newly exposed gameplay action remaps both to a new key and
            // to a mouse button, and its old default no longer reaches a tracker.
            constexpr std::array actions{
                LogicalInputAction::Jump, LogicalInputAction::Sprint, LogicalInputAction::Crouch,
                LogicalInputAction::Reload, LogicalInputAction::ToggleCover,
                LogicalInputAction::ThrowProjectile, LogicalInputAction::ToggleMouseLook,
                LogicalInputAction::SelectPrimary, LogicalInputAction::SelectSidearm,
            };
            for (const auto action : actions)
            {
                const auto defaults = DefaultInputBindingProfile();
                const auto original = defaults.actions[static_cast<std::size_t>(action)].primary;
                const auto code = SdlInputService::KeyboardScancode(static_cast<NeutralKeyCode>(original.code));
                if (!code)
                {
                    Check(false, "gameplay action default is an SDL keyboard code");
                    continue;
                }
                const std::array action_bindings{InputBinding{.device = InputDevice::Keyboard,
                    .code = *code, .action = 201U}};
                auto action_table = InputBindingTable::FromBindings(action_bindings);
                auto action_tracker = action_table ? InputTracker::Create(std::move(*action_table), 64U)
                    : std::unexpected(std::string("missing action table"));
                Check(action_tracker.has_value(), "gameplay action tracker creates");
                if (!action_tracker)
                    continue;
                for (const auto control : {NeutralControlBinding::Key(NeutralKeyCode::B),
                         NeutralControlBinding::Mouse(NeutralMouseButton::Middle)})
                {
                    auto custom = defaults;
                    Check(RebindAction(custom, action, BindingSlot::Primary, control).has_value() &&
                              profile_input.SetBindingProfile(custom), "new gameplay action rebinds");
                    Check(PushKey(true, false, static_cast<SDL_Scancode>(*code)), "old action key queues");
                    (void)profile_input.PumpEvents(*action_tracker, log);
                    const auto old = action_tracker->EndFrame();
                    Check(!old.WasPressed(201U) && !old.IsHeld(201U), "old gameplay key is suppressed");
                    if (control.device == NeutralControlDevice::Keyboard)
                        Check(PushKey(true, false, SDL_SCANCODE_B), "new gameplay key queues");
                    else
                        Check(PushMouseButton(true, 0U, 0.0F, 0.0F, SDL_BUTTON_MIDDLE),
                            "new gameplay mouse button queues");
                    (void)profile_input.PumpEvents(*action_tracker, log);
                    Check(action_tracker->EndFrame().WasPressed(201U),
                        "new keyboard or mouse binding reaches original gameplay action");
                }
            }
            Check(profile_input.SetBindingProfile(DefaultInputBindingProfile()),
                "default profile restored after modal and action tests");
            (void)profile_input.PumpEvents(profile_tracker, log);
            (void)profile_tracker.EndFrame();

            // Independent profile slots can share one emitted canonical key.
            // Sprint's optional secondary control must not release the primary.
            const std::array sprint_bindings{
                InputBinding{.device = InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_LSHIFT), .action = 301U},
                InputBinding{.device = InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_W), .action = 302U},
            };
            auto sprint_table = InputBindingTable::FromBindings(sprint_bindings);
            auto sprint_tracker = sprint_table ? InputTracker::Create(std::move(*sprint_table), 64U)
                : std::unexpected(std::string("missing sprint table"));
            Check(sprint_tracker.has_value(), "dual-slot Sprint tracker creates");
            if (sprint_tracker)
            {
                for (const bool mouse : {false, true})
                {
                    for (const bool secondary_first : {false, true})
                    {
                        auto dual = DefaultInputBindingProfile();
                        dual.actions[static_cast<std::size_t>(LogicalInputAction::Sprint)].secondary = mouse
                            ? NeutralControlBinding::Mouse(NeutralMouseButton::X1)
                            : NeutralControlBinding::Key(NeutralKeyCode::B);
                        Check(profile_input.SetBindingProfile(dual), "dual-slot Sprint profile applies");
                        (void)profile_input.PumpEvents(*sprint_tracker, log);
                        (void)sprint_tracker->EndFrame();
                        const auto secondary = [&](const bool down) {
                            return mouse ? PushMouseButton(down, 0U, 0.0F, 0.0F, SDL_BUTTON_X1)
                                         : PushKey(down, false, SDL_SCANCODE_B);
                        };
                        Check(PushKey(true, false, SDL_SCANCODE_LSHIFT) && secondary(true),
                            "both Sprint source slots press");
                        (void)profile_input.PumpEvents(*sprint_tracker, log, ControlsInputMode::Gameplay);
                        Check(sprint_tracker->EndFrame().IsHeld(301U), "both source slots hold Sprint");
                        Check(secondary_first ? secondary(false) : PushKey(false, false, SDL_SCANCODE_LSHIFT),
                            "first Sprint source releases");
                        (void)profile_input.PumpEvents(*sprint_tracker, log, ControlsInputMode::Gameplay);
                        const auto one = sprint_tracker->EndFrame();
                        Check(one.IsHeld(301U) && !one.WasReleased(301U),
                            "either Sprint slot alone retains canonical key ownership");
                        Check(secondary_first ? PushKey(false, false, SDL_SCANCODE_LSHIFT) : secondary(false),
                            "last Sprint source releases");
                        (void)profile_input.PumpEvents(*sprint_tracker, log);
                        const auto none = sprint_tracker->EndFrame();
                        Check(!none.IsHeld(301U) && none.WasReleased(301U),
                            "final source release releases Sprint exactly once");
                        Check(PushKey(true, false, SDL_SCANCODE_LSHIFT) && secondary(true) && PushEvent(lost),
                            "focus loss queues with both Sprint sources down");
                        (void)profile_input.PumpEvents(*sprint_tracker, log, ControlsInputMode::Gameplay);
                        Check(!sprint_tracker->EndFrame().IsHeld(301U), "focus loss clears source ownership");
                        Check(secondary(true), "secondary source presses freshly after reset");
                        (void)profile_input.PumpEvents(*sprint_tracker, log);
                        Check(sprint_tracker->EndFrame().WasPressed(301U),
                            "fresh source press after focus reset reaches Sprint");
                        Check(secondary(false), "secondary source releases after reset");
                        (void)profile_input.PumpEvents(*sprint_tracker, log);
                        (void)sprint_tracker->EndFrame();
                    }
                }
                // Removing a pad source mapped to Shift must preserve a real
                // Shift owner and an unrelated movement control.
                auto pad_profile = DefaultInputBindingProfile();
                pad_profile.actions[static_cast<std::size_t>(LogicalInputAction::Sprint)].secondary =
                    NeutralControlBinding::Gamepad(NeutralGamepadButton::LeftShoulder);
                Check(profile_input.SetBindingProfile(pad_profile), "pad Sprint secondary applies");
                (void)profile_input.PumpEvents(*sprint_tracker, log);
                (void)sprint_tracker->EndFrame();
                SDL_Event pad_down{};
                pad_down.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
                pad_down.gbutton.which = secondary_id;
                pad_down.gbutton.button = static_cast<Uint8>(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
                Check(PushEvent(pad_down) && PushKey(true, false, SDL_SCANCODE_W),
                    "pad Sprint and unrelated keyboard movement press");
                (void)profile_input.PumpEvents(*sprint_tracker, log);
                Check(sprint_tracker->EndFrame().IsHeld(301U), "pad and keyboard Sprint both held");
                SDL_Event remove_pad{};
                remove_pad.type = SDL_EVENT_GAMEPAD_REMOVED;
                remove_pad.gdevice.which = secondary_id;
                Check(PushKey(true, false, SDL_SCANCODE_LSHIFT) && PushEvent(remove_pad),
                    "keyboard Sprint presses in the same pump before pad removal");
                (void)profile_input.PumpEvents(*sprint_tracker, log, ControlsInputMode::Gameplay);
                const auto retained_keyboard = sprint_tracker->EndFrame();
                Check(retained_keyboard.IsHeld(301U) && retained_keyboard.IsHeld(302U) &&
                          !retained_keyboard.WasReleased(301U),
                    "pad removal preserves keyboard Sprint and unrelated movement");
                Check(PushKey(false, false, SDL_SCANCODE_LSHIFT), "keyboard Sprint releases after pad removal");
                (void)profile_input.PumpEvents(*sprint_tracker, log);
                Check(!sprint_tracker->EndFrame().IsHeld(301U), "removed pad cannot keep canonical Shift held");
                Check(PushEvent(pad_down), "pad-only Sprint presses after promotion");
                (void)profile_input.PumpEvents(*sprint_tracker, log);
                Check(sprint_tracker->EndFrame().IsHeld(301U), "pad-only source owns canonical Shift");
                Check(PushEvent(remove_pad), "pad-only removal queues");
                (void)profile_input.PumpEvents(*sprint_tracker, log);
                const auto pad_only_removed = sprint_tracker->EndFrame();
                Check(!pad_only_removed.IsHeld(301U) && pad_only_removed.WasReleased(301U) &&
                          pad_only_removed.IsHeld(302U),
                    "pad-only removal releases canonical Shift and keeps unrelated keyboard movement");
                Check(profile_input.SetBindingProfile(DefaultInputBindingProfile()), "restore defaults after ownership tests");
                (void)profile_input.PumpEvents(*sprint_tracker, log);
                (void)sprint_tracker->EndFrame();
            }

            // A full per-frame event budget must not desynchronize custom
            // source-slot ownership from the canonical tracker destination.
            for (const auto delivery_mode : {ControlsInputMode::Disabled, ControlsInputMode::Gameplay})
            {
                constexpr std::array limited_bindings{
                    InputBinding{.device = InputDevice::Keyboard,
                        .code = static_cast<std::uint16_t>(SDL_SCANCODE_LSHIFT), .action = 401U},
                    InputBinding{.device = InputDevice::Keyboard,
                        .code = static_cast<std::uint16_t>(SDL_SCANCODE_W), .action = 402U},
                };
                auto limited_table = InputBindingTable::FromBindings(limited_bindings);
                auto limited_tracker = limited_table ? InputTracker::Create(std::move(*limited_table), 1U)
                    : std::unexpected(std::string("missing limited table"));
                Check(limited_tracker.has_value(), "one-event tracker for mapped delivery creates");
                if (!limited_tracker)
                    continue;
                auto limited_profile = DefaultInputBindingProfile();
                Check(RebindAction(limited_profile, LogicalInputAction::Sprint, BindingSlot::Primary,
                          NeutralControlBinding::Key(NeutralKeyCode::B)).has_value() &&
                          profile_input.SetBindingProfile(limited_profile),
                    "one-event test assigns Sprint to B");
                Check(PushEvent(lost), "reset ownership before one-event test");
                (void)profile_input.PumpEvents(*limited_tracker, log, delivery_mode);
                (void)limited_tracker->EndFrame();
                Check(PushKey(true, false, SDL_SCANCODE_W), "unrelated movement presses");
                (void)profile_input.PumpEvents(*limited_tracker, log, delivery_mode);
                Check(limited_tracker->EndFrame().IsHeld(402U), "unrelated movement remains held across frames");

                // F11 has no profile mapping or tracker action. It still uses
                // the single event budget before the mapped B press arrives.
                Check(PushKey(true, false, SDL_SCANCODE_F11) &&
                          PushKey(true, false, SDL_SCANCODE_B), "queue budget debit then mapped press");
                (void)profile_input.PumpEvents(*limited_tracker, log, delivery_mode);
                const auto refused_press = limited_tracker->EndFrame();
                Check(refused_press.accepted_event_count() == 1U &&
                          refused_press.rejected_event_count() == 1U &&
                          !refused_press.IsHeld(401U) && !refused_press.WasPressed(401U) &&
                          refused_press.IsHeld(402U),
                    "rejected mapped press rolls back source ownership and preserves movement");
                Check(PushKey(true, false, SDL_SCANCODE_B), "retry mapped press in fresh budget");
                (void)profile_input.PumpEvents(*limited_tracker, log, delivery_mode);
                const auto retried = limited_tracker->EndFrame();
                Check(retried.WasPressed(401U) && retried.IsHeld(401U) && retried.IsHeld(402U) &&
                          retried.accepted_event_count() == 1U && retried.rejected_event_count() == 0U,
                    "fresh mapped press succeeds after rejected ownership was rolled back");

                Check(PushKey(false, false, SDL_SCANCODE_F11) &&
                          PushKey(false, false, SDL_SCANCODE_B), "queue budget debit then final mapped release");
                (void)profile_input.PumpEvents(*limited_tracker, log, delivery_mode);
                const auto recovered_release = limited_tracker->EndFrame();
                Check(recovered_release.accepted_event_count() == 1U &&
                          recovered_release.rejected_event_count() == 1U &&
                          recovered_release.WasReleased(401U) && !recovered_release.IsHeld(401U) &&
                          recovered_release.IsHeld(402U) && !recovered_release.WasReleased(402U),
                    "rejected final mapped release recovers only its exact destination");
                Check(PushKey(true, false, SDL_SCANCODE_B), "mapped action presses after release recovery");
                (void)profile_input.PumpEvents(*limited_tracker, log, delivery_mode);
                Check(limited_tracker->EndFrame().WasPressed(401U),
                    "recovered final release allows the next source press");
                Check(PushEvent(lost), "clear one-event tracker sources");
                (void)profile_input.PumpEvents(*limited_tracker, log, delivery_mode);
                (void)limited_tracker->EndFrame();
            }
            Check(profile_input.SetBindingProfile(DefaultInputBindingProfile()),
                "restore default profile after limited delivery tests");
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

    CheckMovieBrowserInput(*platform, log, secondary_id, pointer_window_id);
    CheckCheckpointInput(*platform, log, secondary_id, pointer_window_id);
    CheckExpandedKeysAndInputTuning(*platform, log, secondary_id, pointer_window_id);
    CheckLobbyInput(*platform, log, secondary_id);

    Check(SDL_GetGamepadFromID(secondary_id) == nullptr,
        "the input-service destructor closes its gamepad before platform teardown");
    Check(SDL_DetachVirtualJoystick(secondary_id),
        "the remaining virtual gamepad detaches after service teardown");
    SDL_UpdateJoysticks();
    {
        auto no_controller = SdlInputService::Create(*platform, true);
        Check(no_controller && !no_controller->CheckpointShortcutAvailable(),
            "no attached controller removes checkpoint shortcut hint");
        if (no_controller)
        {
            Check(PushKey(true, false, SDL_SCANCODE_F6),
                "save queues while checkpoint controller is absent");
            const auto absent = no_controller->PumpEvents(
                tracker, log, omega::app::ControlsInputMode::Checkpoint);
            (void)tracker.EndFrame();
            Check(absent.checkpoint_command == omega::app::CheckpointCommand::Cancel,
                "checkpoint prompt with no primary controller cancels before keyboard save");
        }
    }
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
