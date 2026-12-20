#include "omega/runtime/subtitle_queue.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <span>
#include <string>
#include <string_view>

namespace
{
using omega::runtime::SubtitleCue;
using omega::runtime::SubtitlePriority;
using omega::runtime::SubtitleQueue;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

void TestPushSanitizationTruncationValidationAndClamping()
{
    SubtitleQueue queue;
    Check(queue.empty() && queue.size() == 0U && queue.ActiveCue() == nullptr,
        "fresh SubtitleQueue starts empty with null ActiveCue");

    // Reject empty, whitespace-only, control-only, zero-duration, and invalid-priority pushes.
    Check(!queue.Push(SubtitlePriority::Action, "HUD", "", 1000U),
        "Push rejects empty text");
    Check(!queue.Push(SubtitlePriority::Action, "HUD", "    ", 1000U),
        "Push rejects whitespace-only text");
    Check(!queue.Push(SubtitlePriority::Action, "HUD", "\x01\r\n\t\x7F", 1000U),
        "Push rejects control-only text");
    Check(!queue.Push(SubtitlePriority::Action, "HUD", "VALID", 0U),
        "Push rejects zero duration_ms");
    Check(!queue.Push(static_cast<SubtitlePriority>(99U), "HUD", "VALID", 1000U),
        "Push rejects out-of-range SubtitlePriority");
    Check(queue.empty() && queue.size() == 0U,
        "rejected Push calls leave queue empty");

    // Sanitization strips non-printable/non-ASCII bytes, trims outer spaces, preserves inner ASCII.
    const std::string dirty_speaker = "\x01  OP\n1\x7F  ";
    const std::string dirty_text = "\t  CHECKPOINT\x07 SAVED\xC3\xA9  \r\n";
    Check(queue.Push(SubtitlePriority::Objective, dirty_speaker, dirty_text),
        "Push accepts sanitized printable ASCII speaker and text with default duration");
    const SubtitleCue* cue = queue.ActiveCue();
    Check(cue != nullptr && cue->speaker_view() == "OP1" &&
              cue->text_view() == "CHECKPOINT SAVED" &&
              cue->remaining_ms == SubtitleQueue::kDefaultDurationMs,
        "Push sanitizes printable ASCII and applies kDefaultDurationMs");

    // Truncation to 16 speaker chars and 64 text chars + clamping duration to kMaxDurationMs.
    queue.Clear();
    const std::string long_speaker(40U, 'S');
    const std::string long_text(100U, 'T');
    Check(queue.Push(SubtitlePriority::Alert, long_speaker, long_text, 999'999U),
        "Push accepts oversized speaker/text/duration with deterministic truncation and clamping");
    cue = queue.ActiveCue();
    Check(cue != nullptr && cue->speaker_view().size() == 16U &&
              cue->speaker[16] == '\0' && cue->text_view().size() == 64U &&
              cue->text[64] == '\0' && cue->remaining_ms == SubtitleQueue::kMaxDurationMs,
        "Push truncates speaker<=16, text<=64, NUL-terminates, and clamps duration<=15000ms");
}

void TestPriorityOrderingAndRecencyTieBreak()
{
    SubtitleQueue queue;
    Check(queue.Push(SubtitlePriority::Ambient, "ENV", "WIND", 4000U), "push Ambient");
    Check(queue.Push(SubtitlePriority::Action, "WPN", "FIRE", 4000U), "push Action 1");
    Check(queue.Push(SubtitlePriority::Action, "WPN", "RELOAD", 4000U), "push Action 2");
    Check(queue.ActiveCue() != nullptr && queue.ActiveCue()->text_view() == "RELOAD",
        "equal-priority tie-break selects most recent cue");

    Check(queue.Push(SubtitlePriority::Alert, "AI", "HOSTILE ALERT", 1500U), "push Alert");
    Check(queue.ActiveCue() != nullptr && queue.ActiveCue()->text_view() == "HOSTILE ALERT",
        "Alert preempts Action and Ambient");

    Check(queue.Push(SubtitlePriority::Objective, "OBJ", "EXTRACT", 500U), "push Objective");
    Check(queue.ActiveCue() != nullptr && queue.ActiveCue()->text_view() == "EXTRACT",
        "Objective preempts Alert");

    // Expire Objective -> falls back to Alert.
    queue.Advance(500U);
    Check(queue.size() == 4U && queue.ActiveCue() != nullptr &&
              queue.ActiveCue()->text_view() == "HOSTILE ALERT",
        "expiring Objective reveals Alert cue underneath");

    // Expire Alert -> falls back to most recent Action ("RELOAD").
    queue.Advance(1000U);
    Check(queue.size() == 3U && queue.ActiveCue() != nullptr &&
              queue.ActiveCue()->text_view() == "RELOAD",
        "expiring Alert reveals most recent Action cue underneath");
}

void TestCapacityEvictionPolicy()
{
    SubtitleQueue queue;
    // Fill all 6 slots with Alert cues.
    for (std::size_t i = 0U; i < SubtitleQueue::kCapacity; ++i)
    {
        const std::string label = "ALERT_" + std::to_string(i);
        Check(queue.Push(SubtitlePriority::Alert, "AI", label, 3000U),
            "fill queue to kCapacity with Alert cues");
    }
    Check(queue.size() == SubtitleQueue::kCapacity, "queue reaches exact kCapacity (6)");

    // Lower-priority incoming cue is dropped when full of higher-priority cues.
    Check(!queue.Push(SubtitlePriority::Action, "WPN", "DROPPED_ACTION", 3000U),
        "Push drops incoming Action when full of Alert cues");
    Check(!queue.Push(SubtitlePriority::Ambient, "ENV", "DROPPED_AMBIENT", 3000U),
        "Push drops incoming Ambient when full of Alert cues");
    Check(queue.size() == SubtitleQueue::kCapacity && queue.ActiveCue() != nullptr &&
              queue.ActiveCue()->text_view() == "ALERT_5",
        "dropped lower-priority pushes leave queue size and active cue untouched");

    // Equal-priority incoming Alert evicts oldest Alert (ALERT_0) and becomes active.
    Check(queue.Push(SubtitlePriority::Alert, "AI", "ALERT_NEW", 5000U),
        "equal-priority Alert evicts oldest Alert when full");
    Check(queue.size() == SubtitleQueue::kCapacity && queue.ActiveCue() != nullptr &&
              queue.ActiveCue()->text_view() == "ALERT_NEW",
        "newly pushed equal-priority Alert becomes ActiveCue");

    // Higher-priority Objective evicts lowest-priority oldest remaining entry (ALERT_1).
    Check(queue.Push(SubtitlePriority::Objective, "OBJ", "MISSION COMPLETE", 5000U),
        "higher-priority Objective evicts oldest Alert when full");
    Check(queue.size() == SubtitleQueue::kCapacity && queue.ActiveCue() != nullptr &&
              queue.ActiveCue()->text_view() == "MISSION COMPLETE",
        "Objective becomes ActiveCue after eviction");

    // Mixed priorities: pushing Action evicts oldest Ambient, NOT Alert/Objective.
    SubtitleQueue mixed;
    Check(mixed.Push(SubtitlePriority::Ambient, "", "AMB_OLD", 5000U), "push AMB_OLD");
    Check(mixed.Push(SubtitlePriority::Ambient, "", "AMB_NEW", 5000U), "push AMB_NEW");
    Check(mixed.Push(SubtitlePriority::Action, "", "ACT_1", 5000U), "push ACT_1");
    Check(mixed.Push(SubtitlePriority::Alert, "", "ALR_1", 5000U), "push ALR_1");
    Check(mixed.Push(SubtitlePriority::Objective, "", "OBJ_1", 5000U), "push OBJ_1");
    Check(mixed.Push(SubtitlePriority::Alert, "", "ALR_2", 5000U), "push ALR_2");
    Check(mixed.Push(SubtitlePriority::Action, "", "ACT_2", 5000U),
        "Action evicts oldest Ambient in mixed queue");
    // Expire nothing, push another Action -> evicts AMB_NEW; push another -> evicts ACT_1.
    Check(mixed.Push(SubtitlePriority::Action, "", "ACT_3", 5000U),
        "second Action evicts remaining Ambient");
    Check(!mixed.Push(SubtitlePriority::Ambient, "", "AMB_DROPPED", 5000U),
        "Ambient is now dropped once no Ambient remains in full queue");
}

void TestAdvanceSaturationCompactionAndClear()
{
    SubtitleQueue queue;
    Check(queue.Push(SubtitlePriority::Action, "WPN", "SHORT", 100U), "push short cue");
    Check(queue.Push(SubtitlePriority::Action, "WPN", "MEDIUM", 500U), "push medium cue");
    Check(queue.Push(SubtitlePriority::Action, "WPN", "LONG", 1200U), "push long cue");

    queue.Advance(0U);
    Check(queue.size() == 3U, "Advance(0) leaves all cues untouched");

    queue.Advance(100U);
    Check(queue.size() == 2U && queue.ActiveCue() != nullptr &&
              queue.ActiveCue()->text_view() == "LONG" &&
              queue.ActiveCue()->remaining_ms == 1100U,
        "Advance(100) removes expired 100ms cue and compacts remaining cues");

    // Large elapsed_ms saturates without uint32_t underflow.
    queue.Advance(std::numeric_limits<std::uint32_t>::max());
    Check(queue.empty() && queue.size() == 0U && queue.ActiveCue() == nullptr,
        "Advance(UINT32_MAX) saturates cleanly and empties queue");

    Check(queue.Push(SubtitlePriority::Objective, "HUD", "FRESH", 2000U),
        "queue accepts fresh pushes after full expiry");
    queue.Clear();
    Check(queue.empty() && queue.size() == 0U && queue.ActiveCue() == nullptr,
        "Clear empties queue and resets active cue to null");
}

void TestFormatActiveLineBoundsAndEmptySpeaker()
{
    SubtitleQueue queue;
    std::array<char, 96U> buf{};
    buf.fill('X');

    // Empty queue writes NUL and returns 0.
    Check(queue.FormatActiveLine(buf) == 0U && buf[0] == '\0',
        "FormatActiveLine on empty queue writes NUL and returns 0");

    // Empty span returns 0 safely.
    Check(queue.FormatActiveLine(std::span<char>{}) == 0U,
        "FormatActiveLine handles empty output span safely");

    // Non-empty speaker formats "[SPEAKER] TEXT".
    Check(queue.Push(SubtitlePriority::Action, "HUD", "RELOAD", 2000U), "push with speaker");
    const std::size_t len_with_speaker = queue.FormatActiveLine(buf);
    Check(len_with_speaker == 12U && std::string_view(buf.data()) == "[HUD] RELOAD",
        "FormatActiveLine formats '[SPEAKER] TEXT' when speaker is non-empty");

    // 1-byte buffer writes NUL only and returns 0.
    std::array<char, 1U> tiny{'Z'};
    Check(queue.FormatActiveLine(tiny) == 0U && tiny[0] == '\0',
        "FormatActiveLine on 1-byte span writes NUL terminator and returns 0");

    // Tight buffer truncates cleanly with NUL termination.
    std::array<char, 7U> tight{};
    tight.fill('Z');
    const std::size_t tight_len = queue.FormatActiveLine(tight);
    Check(tight_len == 6U && tight[6] == '\0' && std::string_view(tight.data()) == "[HUD] ",
        "FormatActiveLine truncates cleanly to buffer capacity minus 1 with NUL");

    // Empty speaker formats "TEXT" without brackets.
    queue.Clear();
    Check(queue.Push(SubtitlePriority::Objective, "", "MISSION COMPLETE", 2000U),
        "push without speaker");
    const std::size_t len_no_speaker = queue.FormatActiveLine(buf);
    Check(len_no_speaker == 16U && std::string_view(buf.data()) == "MISSION COMPLETE",
        "FormatActiveLine omits brackets when speaker is empty");

    // Max-length speaker (16) + max-length text (64) -> "[16] 64" = 83 chars + NUL = 84 bytes.
    queue.Clear();
    const std::string max_speaker(16U, 'A');
    const std::string max_text(64U, 'B');
    Check(queue.Push(SubtitlePriority::Alert, max_speaker, max_text, 2000U),
        "push max-length speaker and text");
    std::array<char, 84U> exact_fit{};
    exact_fit.fill('Z');
    const std::size_t max_len = queue.FormatActiveLine(exact_fit);
    Check(max_len == 83U && exact_fit[83] == '\0' &&
              std::string_view(exact_fit.data()) == ("[" + max_speaker + "] " + max_text),
        "FormatActiveLine fits exact maximum 83-char '[16] 64' line in 84-byte buffer");
}
} // namespace

int main()
{
    TestPushSanitizationTruncationValidationAndClamping();
    TestPriorityOrderingAndRecencyTieBreak();
    TestCapacityEvictionPolicy();
    TestAdvanceSaturationCompactionAndClear();
    TestFormatActiveLineBoundsAndEmptySpeaker();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " subtitle queue test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_subtitle_queue_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
