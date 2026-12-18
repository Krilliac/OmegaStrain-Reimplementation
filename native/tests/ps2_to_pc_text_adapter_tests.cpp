#include "omega/frontend_presentation/ps2_to_pc_text_adapter.h"

#include <iostream>
#include <string>
#include <string_view>

namespace
{
using namespace omega::frontend::presentation;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

void TestStorageAndPlatformTerms()
{
    Check(AdaptPs2TextForPc("MEMORY CARD slot 1") == "PC SAVE slot 1",
          "ALL-CAPS MEMORY CARD maps to ALL-CAPS PC SAVE");
    Check(AdaptPs2TextForPc("Memory Card (PS2) in slot 1") == "PC Save in slot 1",
          "Title-case Memory Card (PS2) maps to PC Save");
    Check(AdaptPs2TextForPc("MEMORY CARD (8MB) (for PlayStation 2)") == "PC SAVE",
          "compound MEMORY CARD (8MB) (for PlayStation 2) maps cleanly");
    Check(AdaptPs2TextForPc("Insert a memory card to continue.") ==
              "Insert a pc save to continue.",
          "lowercase memory card maps to lowercase pc save");
    Check(AdaptPs2TextForPc("PlayStation 2 system ready (PS2).") == "PC system ready (PC).",
          "PlayStation 2 and PS2 map to PC");
    Check(AdaptPs2TextForPc("Connect analog controller (DUALSHOCK 2) or DUALSHOCK 2.") ==
              "Connect controller or CONTROLLER.",
          "DUALSHOCK 2 phrases map to Controller with matched case");
}

void TestControllerPromptTermsAndCustomOptions()
{
    Check(AdaptPs2TextForPc("Press START button or SELECT button.") ==
              "Press ESC or TAB.",
          "START and SELECT buttons map to default PC bindings");
    Check(AdaptPs2TextForPc("Use Left Analog Stick, Right Analog Stick, and Directional buttons.") ==
              "Use WASD / Left Stick, Mouse / Right Stick, and Arrow Keys / D-Pad.",
          "analog sticks and directional buttons map cleanly");
    Check(AdaptPs2TextForPc("Cross button / X button / Triangle button / Square button / Circle button") ==
              "ENTER / ENTER / ESC / E / CTRL",
          "face button phrases map to default PC labels");

    PcTextAdaptationOptions custom{};
    custom.pause_label = "P";
    custom.map_label = "M";
    custom.accept_label = "SPACE";
    custom.back_label = "BACKSPACE";
    custom.action_label = "F";
    custom.crouch_label = "C";
    Check(AdaptPs2TextForPc("Press Cross button to confirm, Triangle button to cancel, Square button to act, Circle button to crouch, START button, SELECT button.",
                            custom) ==
              "Press SPACE to confirm, BACKSPACE to cancel, F to act, C to crouch, P, M.",
          "custom PcTextAdaptationOptions override button labels");
}

void TestBoundariesIdempotencyAndBounds()
{
    Check(AdaptPs2TextForPc("FPS20 OPS2 BOX button") == "FPS20 OPS2 BOX button",
          "word boundaries prevent partial-token false matches");
    Check(AdaptPs2TextForPc("").empty(), "empty string returns empty string");

    const std::string once =
        AdaptPs2TextForPc("MEMORY CARD (PS2) + D-Pad + Left Analog Stick + START button");
    const std::string twice = AdaptPs2TextForPc(once);
    Check(once == twice, "AdaptPs2TextForPc is idempotent on repeated application");

    const std::string huge(kMaxPs2ToPcTextBytes + 512U, 'A');
    const std::string bounded = AdaptPs2TextForPc(huge);
    Check(bounded.size() == kMaxPs2ToPcTextBytes,
          "oversized input is strictly bounded to kMaxPs2ToPcTextBytes");

    // Expansion near output cap must never exceed kMaxPs2ToPcTextBytes.
    std::string expanding;
    while (expanding.size() < kMaxPs2ToPcTextBytes)
        expanding += "D-Pad ";
    const std::string bounded_expand = AdaptPs2TextForPc(expanding);
    Check(bounded_expand.size() <= kMaxPs2ToPcTextBytes,
          "expanding replacements stay bounded within kMaxPs2ToPcTextBytes");
}

void TestStandalonePcKeyLegendHints()
{
    Check(AdaptPs2TextForPc("Navigate") == "Nav (Keys)",
          "standalone Navigate maps compactly to Nav (Keys)");
    Check(AdaptPs2TextForPc("Accept") == "OK (ENTER)",
          "standalone Accept maps compactly with default accept_label");
    Check(AdaptPs2TextForPc("Select") == "Use (ENTER)",
          "standalone Select maps compactly with default accept_label");
    Check(AdaptPs2TextForPc("Previous") == "Back (ESC)",
          "standalone Previous maps compactly with default back_label");
    Check(AdaptPs2TextForPc("Save") == "Save (E)",
          "standalone Save maps compactly with default action_label");
    Check(AdaptPs2TextForPc("Modify") == "Edit (Q/E)",
          "standalone Modify maps compactly to Edit (Q/E)");
    Check(AdaptPs2TextForPc("Rotate") == "Turn (A/D)",
          "standalone Rotate maps compactly to Turn (A/D)");

    // Multi-word UI labels must NOT be altered.
    Check(AdaptPs2TextForPc("SAVE GAME") == "SAVE GAME" &&
              AdaptPs2TextForPc("SELECT AGENT") == "SELECT AGENT" &&
              AdaptPs2TextForPc("NEW AGENT") == "NEW AGENT",
          "multi-word captions like SAVE GAME / SELECT AGENT / NEW AGENT stay untouched");

    // Idempotency: calling twice never double-appends parenthetical hints.
    for (const std::string_view label :
         {"Navigate", "Accept", "Select", "Previous", "Save", "Modify", "Rotate"})
    {
        const std::string first = AdaptPs2TextForPc(label);
        const std::string second = AdaptPs2TextForPc(first);
        Check(first == second, "standalone legend hint is strictly idempotent");
    }

    // Custom options override accept/back/action hints.
    PcTextAdaptationOptions custom{};
    custom.accept_label = "Enter";
    custom.back_label = "Esc";
    custom.action_label = "F";
    Check(AdaptPs2TextForPc("Accept", custom) == "OK (Enter)" &&
              AdaptPs2TextForPc("Select", custom) == "Use (Enter)" &&
              AdaptPs2TextForPc("Previous", custom) == "Back (Esc)" &&
              AdaptPs2TextForPc("Save", custom) == "Save (F)",
          "standalone legend hints honor custom PcTextAdaptationOptions");
}
} // namespace

int main()
{
    TestStorageAndPlatformTerms();
    TestControllerPromptTermsAndCustomOptions();
    TestBoundariesIdempotencyAndBounds();
    TestStandalonePcKeyLegendHints();

    if (g_failures == 0)
    {
        std::cout << "omega_ps2_to_pc_text_adapter_tests: all checks passed\n";
        return 0;
    }
    std::cerr << "omega_ps2_to_pc_text_adapter_tests: " << g_failures << " failure(s)\n";
    return 1;
}
