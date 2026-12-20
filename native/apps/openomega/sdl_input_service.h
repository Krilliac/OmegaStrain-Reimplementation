#pragma once

#include "omega/runtime/input_bindings.h"
#include "omega/runtime/input_tracker.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>

namespace omega::runtime
{
class InputTracker;
class LogService;
}

namespace omega::app
{
class SdlPlatformService;

// Main-thread modal policy and value-only editor command results. They own no
// resources and remain valid after the event queue has been drained.
enum class ControlsInputMode
{
    Disabled, Gameplay, Browsing, Capturing, Checkpoint, MovieBrowser, TitleBrowsing,
    LobbyMenu, LobbyTextEdit, AgentNameEdit,
};

// Value-only main-thread modal result; freely copyable/movable, owns no resources.
enum class CheckpointCommand { None, Open, Save, Load, Cancel };
enum class ControlsCommand
{
    None, Open, Close, Previous, Next, OtherColumn, OtherSlot, Capture, Clear, Save, Defaults,
    Cancel, Bind, Unsupported, Movies, MoviePagePrevious, MoviePageNext, OtherPage,
};
enum class LobbyCommand : std::uint8_t
{
    None = 0U,
    TogglePanel,
    Previous,
    Next,
    Primary,
    Cancel,
    Backspace,
    ReadyToggle,
    StartMatch,
    Leave,
};

// Value-owned, freely copyable/movable sample; no resource or thread affinity.
// Zero dimensions identify an invalid press that the preview consumes as a miss.
struct PreviewPointerSample
{
    runtime::PointerPositionQ16 position{};
    std::uint32_t width_pixels = 0U;
    std::uint32_t height_pixels = 0U;
    bool pressed = false;
};

enum class NameAction : std::uint8_t
{
    Type, Erase, Left, Right, Up, Down, Insert, Confirm, Cancel
};

// One pump may contain several printable key presses followed by Enter.
struct AgentNameInput
{
    struct Event { NameAction action{}; char character{}; };
    std::array<Event, 64U> events{};
    std::size_t count = 0U;

    void Push(const NameAction action, const char character = 0) noexcept
    {
        if (count < events.size())
            events[count++] = {action, character};
    }
};

struct InputPumpResult
{
    // Opt-in, current-pump only: latest motion or the first profile Fire press.
    std::optional<PreviewPointerSample> preview_pointer;
    // Browsing, TitleBrowsing and MovieBrowser only. Latest motion or first physical press.
    // A press
    // shares first-command-wins ordering with keyboard/controller commands;
    // zero dimensions preserve an invalid press as a consumed miss.
    std::optional<PreviewPointerSample> controls_pointer;
    // Fresh non-repeat F1 only while Gameplay inspection panel collection is armed.
    // Pair with logical Confirm to distinguish the browser Back key from Enter.
    bool level_browser_back_key = false;
    // Fresh non-repeat physical F1 key-down in Gameplay mode with no
    // Ctrl/Alt/Shift/Gui modifiers. Distinct from logical Confirm (Enter/South)
    // so non-sandbox gameplay can toggle LevelDetailsView without Enter/South conflicts.
    bool level_details_toggle_pressed = false;
    // Fresh physical primary-pad West, only while Gameplay inspection panel collection
    // is armed. Consumes that press independently of the active binding profile.
    bool level_browser_view_pressed = false;
    // Fresh primary-pad West on an interactive preview, only if unbound.
    bool preview_west_pressed = false;
    ControlsCommand controls_command = ControlsCommand::None;
    CheckpointCommand checkpoint_command = CheckpointCommand::None;
    AgentNameInput agent_name{};
    LobbyCommand lobby_command = LobbyCommand::None;
    char lobby_text_char = '\0';
    runtime::NeutralControlBinding captured_binding{};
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
    // Primary controller sticks after radial dead-zone normalization. Y is up-positive.
    // Available only in Gameplay mode, independent of render-frame duration.
    float move_x = 0.0F;
    float move_y = 0.0F;
    float look_x = 0.0F;
    float look_y = 0.0F;
};

// Non-hot-reloadable main-thread SDL event owner with opt-in primary-gamepad
// support. This leaf borrows the process-global platform lifetime, which must
// outlive it.
class SdlInputService final
{
public:
    // Canonical axis-trigger controls are disjoint from SDL gamepad button ordinals.
    static constexpr std::uint16_t kLeftTriggerCode = 0x100U;
    static constexpr std::uint16_t kRightTriggerCode = 0x101U;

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

    // [main thread] Validates and activates analog stick / mouse tuning settings
    // (deadzone, sensitivity, Y-invert, stick swap). Fails closed without mutating
    // live tuning if any range is out of bounds or this service was moved from.
    [[nodiscard]] bool SetInputTuning(
        const runtime::InputTuningProfile& tuning) noexcept;

    // [main thread] Returns the currently active validated input tuning settings.
    [[nodiscard]] const runtime::InputTuningProfile& InputTuning() const noexcept;

    // [main thread] Drain held inputs at the next pump before dispatching
    // fresh events, so camera controls cannot leak into resumed play.
    void RequestControlReset() noexcept;

    // [main thread] True when controller discovery was requested at startup.
    [[nodiscard]] bool GamepadEnabled() const noexcept;

    // [main thread] Allocation-free lookup of the open primary pad and active
    // profile. RightStick must be unassigned in both slots of every action.
    [[nodiscard]] bool CheckpointShortcutAvailable() const noexcept;

    // [main thread] Returns the currently active validated input binding profile
    // (initialized to DefaultInputBindingProfile()).
    [[nodiscard]] const runtime::InputBindingProfile& BindingProfile() const noexcept;

    // [any thread; reentrant] Pure lookup with no allocation or SDL calls.
    [[nodiscard]] static std::optional<std::uint16_t> KeyboardScancode(
        runtime::NeutralKeyCode key) noexcept;

    // [main thread] Owns the SDL event queue, translating neutral controls into the borrowed
    // tracker. OmegaApp owns frame closure and quit-action policy. Preview collection
    // is allocation-free and never reuses tracker state. The preview opt-in applies
    // only in Disabled mode; the separate browser opt-in applies only in Gameplay.
    // Callers enable collection only for the offline level browser or details page.
    // Checkpoint opening is opt-in Gameplay only. Checkpoint mode suppresses
    // gameplay for the entire pump and resolves conflicting commands to Cancel.
    // Returned checkpoint values own no resources; modal filtering allocates nothing.
    // Only TitleBrowsing accepts the movie shortcut. MovieBrowser uses
    // Browsing pointer ordering and suppresses gameplay,
    // checkpoint and binding commands. Movie keyboard holds span mode changes.
    [[nodiscard]] InputPumpResult PumpEvents(
        runtime::InputTracker& input, runtime::LogService& log,
        ControlsInputMode mode = ControlsInputMode::Disabled,
        bool collect_preview_pointer = false,
        bool collect_level_browser_pointer = false,
        bool allow_checkpoint_prompt = false);

private:
    struct Impl;
    explicit SdlInputService(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};
} // namespace omega::app
