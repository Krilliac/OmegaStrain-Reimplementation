#pragma once

#include "omega/runtime/audio_mix_stream.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace omega::app
{
enum class LevelAudioAction { None, Previous, Play, Next };

// Native 640 x 448 panel coordinates, shared by rasterization and hit testing.
struct LevelAudioButton
{
    std::size_t x, width;
    LevelAudioAction action;
    std::string_view label;
};
inline constexpr std::size_t kAudioButtonTop = 307U;
inline constexpr std::size_t kAudioButtonHeight = 34U;
inline constexpr std::array<LevelAudioButton, 3U> kLevelAudioButtons{{
    {38U, 54U, LevelAudioAction::Previous, "PREV"},
    {98U, 138U, LevelAudioAction::Play, "F5 PLAY"},
    {242U, 54U, LevelAudioAction::Next, "NEXT"},
}};

[[nodiscard]] constexpr LevelAudioAction LevelAudioHit(double x, double y) noexcept
{
    if (y >= static_cast<double>(kAudioButtonTop) &&
        y < static_cast<double>(kAudioButtonTop + kAudioButtonHeight))
        for (const auto& button : kLevelAudioButtons)
            if (x >= static_cast<double>(button.x) && x < static_cast<double>(button.x + button.width))
                return button.action;
    return LevelAudioAction::None;
}

enum class LevelAudioStatus { Ready, Queued, Busy, Unavailable };

// Game thread only. The scene's stream owns the PCM. Keep just handles
// from this load, in discovery order. Never touch the callback's mixer.
struct LevelAudioPreview
{
    static constexpr std::size_t kCapacity = 32U;
    std::array<runtime::AudioClipHandle, kCapacity> clips{};
    std::size_t count = 0U;
    std::size_t selected = 0U;
    LevelAudioStatus status = LevelAudioStatus::Ready;
    bool dirty = false;

    void Add(const runtime::AudioClipHandle clip) noexcept
    {
        if (!clip.IsNull() && count < clips.size())
            clips[count++] = clip;
    }

    // True only for a successfully queued play. A busy stream keeps its
    // existing voices. Preview commands never interrupt a gameplay cue.
    [[nodiscard]] bool Handle(LevelAudioAction action, runtime::AudioMixStream* stream) noexcept
    {
        if (count > clips.size() || selected >= count || (action != LevelAudioAction::Previous &&
                action != LevelAudioAction::Next && action != LevelAudioAction::Play))
            return false;
        dirty = true;
        if (action == LevelAudioAction::Previous || action == LevelAudioAction::Next)
        {
            selected = (selected + (action == LevelAudioAction::Next ? 1U : count - 1U)) % count;
            status = LevelAudioStatus::Ready;
            return false;
        }
        if (!stream)
        {
            status = LevelAudioStatus::Unavailable;
            return false;
        }
        const auto stats = stream->Stats();
        if (stats.queued_commands != 0U || stats.active_voices != 0U ||
            !stream->TryEnqueuePlay(clips[selected], {.gain = 0.5F}))
        {
            status = LevelAudioStatus::Busy;
            return false;
        }
        status = LevelAudioStatus::Queued;
        return true;
    }

    void ResetSelection() noexcept
    {
        selected = 0U;
        status = LevelAudioStatus::Ready;
        dirty = false;
    }
};
} // namespace omega::app
