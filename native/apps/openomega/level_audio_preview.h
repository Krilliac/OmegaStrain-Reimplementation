#pragma once

#include "omega/runtime/audio_mix_stream.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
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

enum class LevelAudioStatus { Ready, Queued, Busy, Unavailable, TooLong, BadClip, NoRoom };

// Game thread only. The preview lists clips by ordinal in a directory-only
// index (owned by the scene) and keeps at most ONE decoded clip, the scratch
// clip, loaded in the scene's stream. Nothing is decoded until Play, and the
// scratch clip is replaced by the next different selection. Never touch the
// callback's mixer from here: the loader owns any detach/reattach protocol.
struct LevelAudioPreview
{
    // Matches content::kHardMaximumLevelAudioClips (asserted where both are visible).
    static constexpr std::size_t kCapacity = 512U;
    static constexpr std::size_t kNone = static_cast<std::size_t>(-1);

    // Decodes one ordinal into the stream. `prior` is the previous scratch handle
    // (possibly null or stale): on success the loader must have released it, on
    // failure it may have released it or left it untouched. The loader reports
    // why it could not provide a clip; it never plays anything.
    using LoadResult = std::expected<runtime::AudioClipHandle, LevelAudioStatus>;

    std::size_t count = 0U;
    std::size_t selected = 0U;
    LevelAudioStatus status = LevelAudioStatus::Ready;
    bool dirty = false;
    std::size_t scratch_ordinal = kNone;
    runtime::AudioClipHandle scratch{};

    // Replaces the list. The scratch clip belongs to the old list, so forget it
    // (the stream is released with the scene that owns it).
    void SetCount(const std::size_t clips) noexcept
    {
        count = clips < kCapacity ? clips : kCapacity;
        selected = 0U;
        status = LevelAudioStatus::Ready;
        dirty = false;
        scratch_ordinal = kNone;
        scratch = {};
    }

    // True only for a successfully queued play. A busy stream keeps its
    // existing voices and is never touched, so a preview never interrupts a
    // gameplay cue. The loader runs only for an idle stream and a changed or
    // lost selection.
    template <class Loader>
    [[nodiscard]] bool Handle(
        const LevelAudioAction action, runtime::AudioMixStream* const stream, Loader&& load)
    {
        if (count > kCapacity || selected >= count || (action != LevelAudioAction::Previous &&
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
        if (stats.queued_commands != 0U || stats.active_voices != 0U)
        {
            status = LevelAudioStatus::Busy;
            return false;
        }
        if (scratch_ordinal != selected || !stream->HasClip(scratch))
        {
            const auto loaded = load(selected, scratch);
            if (!loaded)
            {
                status = loaded.error();
                return false;
            }
            scratch = *loaded;
            scratch_ordinal = selected;
        }
        if (!stream->TryEnqueuePlay(scratch, {.gain = 0.5F}))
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
