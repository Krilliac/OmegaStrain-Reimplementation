#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>

namespace omega::runtime
{
// Project-owned fixed-capacity, zero-allocation timed subtitle/caption queue
// for accessibility HUD rendering. Strictly platform-neutral, stdlib-only,
// deterministic, and contains zero retail text or UI parity claims.

enum class SubtitlePriority : std::uint8_t
{
    Ambient = 0U,
    Action = 1U,
    Alert = 2U,
    Objective = 3U,
};

[[nodiscard]] constexpr bool IsValidSubtitlePriority(const SubtitlePriority priority) noexcept
{
    switch (priority)
    {
    case SubtitlePriority::Ambient:
    case SubtitlePriority::Action:
    case SubtitlePriority::Alert:
    case SubtitlePriority::Objective:
        return true;
    }
    return false;
}

struct SubtitleCue
{
    SubtitlePriority priority = SubtitlePriority::Action;
    std::uint32_t remaining_ms = 0U;
    std::uint32_t sequence = 0U;
    std::array<char, 17U> speaker{}; // NUL-terminated, <= 16 printable ASCII chars
    std::array<char, 65U> text{};    // NUL-terminated, <= 64 printable ASCII chars

    [[nodiscard]] std::string_view speaker_view() const noexcept
    {
        return BoundedCStringView(speaker);
    }

    [[nodiscard]] std::string_view text_view() const noexcept
    {
        return BoundedCStringView(text);
    }

    [[nodiscard]] bool operator==(const SubtitleCue&) const = default;

private:
    template <std::size_t N>
    [[nodiscard]] static std::string_view BoundedCStringView(
        const std::array<char, N>& buffer) noexcept
    {
        std::size_t length = 0U;
        while (length + 1U < N && buffer[length] != '\0')
            ++length;
        return std::string_view(buffer.data(), length);
    }
};

// Externally serialized on the owning game/UI thread. Fixed-capacity storage
// with zero dynamic allocation on every operation.
class SubtitleQueue final
{
public:
    static constexpr std::size_t kCapacity = 6U;
    static constexpr std::uint32_t kDefaultDurationMs = 2000U;
    static constexpr std::uint32_t kMaxDurationMs = 15000U;

    bool Push(
        const SubtitlePriority priority,
        const std::string_view speaker,
        const std::string_view text,
        const std::uint32_t duration_ms = kDefaultDurationMs) noexcept
    {
        if (!IsValidSubtitlePriority(priority) || duration_ms == 0U)
            return false;

        SubtitleCue cue{};
        cue.priority = priority;
        cue.remaining_ms = std::min(duration_ms, kMaxDurationMs);

        static_cast<void>(SanitizePrintableAscii(speaker, cue.speaker));
        const std::size_t text_len = SanitizePrintableAscii(text, cue.text);
        if (text_len == 0U)
            return false;

        std::size_t target_slot = count_;
        if (count_ >= kCapacity)
        {
            const std::size_t victim = FindEvictionVictim();
            if (static_cast<std::uint8_t>(priority) <
                static_cast<std::uint8_t>(entries_[victim].priority))
            {
                return false;
            }
            target_slot = victim;
        }

        if (next_sequence_ == std::numeric_limits<std::uint32_t>::max())
            RenormalizeSequences();

        cue.sequence = next_sequence_++;
        entries_[target_slot] = cue;
        if (target_slot == count_)
            ++count_;
        return true;
    }

    void Advance(const std::uint32_t elapsed_ms) noexcept
    {
        if (elapsed_ms == 0U || count_ == 0U)
            return;

        std::size_t write_index = 0U;
        for (std::size_t i = 0U; i < count_; ++i)
        {
            if (entries_[i].remaining_ms <= elapsed_ms)
                continue;

            SubtitleCue updated = entries_[i];
            updated.remaining_ms -= elapsed_ms;
            entries_[write_index++] = updated;
        }

        for (std::size_t i = write_index; i < count_; ++i)
            entries_[i] = {};
        count_ = write_index;
    }

    void Clear() noexcept
    {
        for (SubtitleCue& entry : entries_)
            entry = {};
        count_ = 0U;
        next_sequence_ = 1U;
    }

    [[nodiscard]] bool empty() const noexcept { return count_ == 0U; }

    [[nodiscard]] std::size_t size() const noexcept { return count_; }

    [[nodiscard]] const SubtitleCue* ActiveCue() const noexcept
    {
        if (count_ == 0U)
            return nullptr;

        std::size_t best_index = 0U;
        for (std::size_t i = 1U; i < count_; ++i)
        {
            const SubtitleCue& candidate = entries_[i];
            const SubtitleCue& best = entries_[best_index];
            const auto candidate_prio = static_cast<std::uint8_t>(candidate.priority);
            const auto best_prio = static_cast<std::uint8_t>(best.priority);
            if (candidate_prio > best_prio ||
                (candidate_prio == best_prio && candidate.sequence > best.sequence))
            {
                best_index = i;
            }
        }
        return &entries_[best_index];
    }

    // Formats "[SPEAKER] TEXT" when speaker is non-empty, else "TEXT". Always
    // NUL-terminates when !out.empty() and returns written bytes excluding NUL.
    [[nodiscard]] std::size_t FormatActiveLine(const std::span<char> out) const noexcept
    {
        if (out.empty())
            return 0U;

        out[0] = '\0';
        const SubtitleCue* const active = ActiveCue();
        if (active == nullptr)
            return 0U;

        const std::size_t max_chars = out.size() - 1U;
        std::size_t written = 0U;
        auto append = [&](const std::string_view piece) noexcept
        {
            const std::size_t remaining = max_chars - written;
            const std::size_t count = std::min(piece.size(), remaining);
            for (std::size_t i = 0U; i < count; ++i)
                out[written + i] = piece[i];
            written += count;
        };

        const std::string_view speaker = active->speaker_view();
        const std::string_view text = active->text_view();
        if (!speaker.empty())
        {
            append("[");
            append(speaker);
            append("] ");
        }
        append(text);
        out[written] = '\0';
        return written;
    }

private:
    template <std::size_t N>
    [[nodiscard]] static std::size_t SanitizePrintableAscii(
        const std::string_view input,
        std::array<char, N>& out) noexcept
    {
        out.fill('\0');
        static_assert(N > 1U, "Subtitle buffer must leave space for NUL terminator");

        constexpr std::size_t kMaxChars = N - 1U;
        std::size_t length = 0U;
        bool seen_non_space = false;

        for (const char ch : input)
        {
            const auto byte = static_cast<unsigned char>(ch);
            if (byte < 0x20U || byte > 0x7EU)
                continue;
            if (!seen_non_space && byte == 0x20U)
                continue;
            seen_non_space = true;
            if (length < kMaxChars)
                out[length++] = static_cast<char>(byte);
        }

        while (length > 0U && out[length - 1U] == ' ')
            out[--length] = '\0';

        out[length] = '\0';
        return length;
    }

    [[nodiscard]] std::size_t FindEvictionVictim() const noexcept
    {
        std::size_t victim = 0U;
        for (std::size_t i = 1U; i < count_; ++i)
        {
            const SubtitleCue& candidate = entries_[i];
            const SubtitleCue& current = entries_[victim];
            const auto candidate_prio = static_cast<std::uint8_t>(candidate.priority);
            const auto current_prio = static_cast<std::uint8_t>(current.priority);
            if (candidate_prio < current_prio ||
                (candidate_prio == current_prio && candidate.sequence < current.sequence))
            {
                victim = i;
            }
        }
        return victim;
    }

    void RenormalizeSequences() noexcept
    {
        // Preserves relative insertion ordering among the <= kCapacity live cues.
        std::array<std::size_t, kCapacity> order{};
        for (std::size_t i = 0U; i < count_; ++i)
            order[i] = i;

        for (std::size_t i = 1U; i < count_; ++i)
        {
            const std::size_t key = order[i];
            std::size_t j = i;
            while (j > 0U && entries_[order[j - 1U]].sequence > entries_[key].sequence)
            {
                order[j] = order[j - 1U];
                --j;
            }
            order[j] = key;
        }

        std::uint32_t seq = 1U;
        for (std::size_t i = 0U; i < count_; ++i)
            entries_[order[i]].sequence = seq++;
        next_sequence_ = seq;
    }

    std::array<SubtitleCue, kCapacity> entries_{};
    std::size_t count_ = 0U;
    std::uint32_t next_sequence_ = 1U;
};
} // namespace omega::runtime
