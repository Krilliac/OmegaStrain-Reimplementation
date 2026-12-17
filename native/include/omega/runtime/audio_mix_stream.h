#pragma once

#include "omega/runtime/audio_mixer.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string_view>
#include <type_traits>

namespace omega::runtime
{
// Project-owned lock-free single-producer / single-consumer (SPSC) audio
// command ring and stream wrapper over AudioMixer.
//
// Thread affinity:
// - Clip loading/unloading (LoadClip / UnloadClip): control thread ONLY while
//   the audio callback thread is not executing ProcessAndMix*.
// - Enqueue APIs (TryEnqueue*): single producer (game thread); lock-free,
//   allocation-free, noexcept.
// - Drain / ProcessAndMix* APIs: single consumer (audio callback thread);
//   lock-free, allocation-free, I/O-free, noexcept.
//
// Clean-room native runtime infrastructure only; asserts no retail SPU2,
// soundbank, DSP, or timing parity.

inline constexpr std::size_t kAudioMixCommandQueueCapacity = 256U;
static_assert((kAudioMixCommandQueueCapacity & (kAudioMixCommandQueueCapacity - 1U)) == 0U &&
                  kAudioMixCommandQueueCapacity >= 2U,
              "AudioMixCommandQueue capacity must be a power of two >= 2");

enum class AudioMixCommandKind : std::uint8_t
{
    PlayClip = 0U,
    StopVoice = 1U,
    SetVoiceGain = 2U,
    SetVoicePan = 3U,
    SetMasterGain = 4U,
    StopAll = 5U,
};

[[nodiscard]] constexpr bool IsValidAudioMixCommandKind(const AudioMixCommandKind kind) noexcept
{
    switch (kind)
    {
    case AudioMixCommandKind::PlayClip:
    case AudioMixCommandKind::StopVoice:
    case AudioMixCommandKind::SetVoiceGain:
    case AudioMixCommandKind::SetVoicePan:
    case AudioMixCommandKind::SetMasterGain:
    case AudioMixCommandKind::StopAll:
        return true;
    }
    return false;
}

[[nodiscard]] constexpr std::string_view AudioMixCommandKindName(
    const AudioMixCommandKind kind) noexcept
{
    switch (kind)
    {
    case AudioMixCommandKind::PlayClip:
        return "play_clip";
    case AudioMixCommandKind::StopVoice:
        return "stop_voice";
    case AudioMixCommandKind::SetVoiceGain:
        return "set_voice_gain";
    case AudioMixCommandKind::SetVoicePan:
        return "set_voice_pan";
    case AudioMixCommandKind::SetMasterGain:
        return "set_master_gain";
    case AudioMixCommandKind::StopAll:
        return "stop_all";
    }
    return "unknown";
}

struct AudioMixCommand final
{
    AudioMixCommandKind kind = AudioMixCommandKind::StopAll;
    AudioClipHandle clip{};
    AudioVoiceHandle voice{};
    AudioPlayParams play_params{};
    float scalar_value = 0.0F;
};

static_assert(std::is_trivially_copyable_v<AudioMixCommand>,
              "AudioMixCommand must be trivially copyable for lock-free SPSC transfer");

// [any thread; reentrant] Validates command kind, handles, and finite floats.
[[nodiscard]] bool IsAudioMixCommandValid(const AudioMixCommand& command) noexcept;

// Fixed-capacity power-of-2 lock-free SPSC command ring using acquire/release
// atomics and cache-line-separated cursors. Zero mutexes, zero allocations.
class AudioMixCommandQueue final
{
public:
    static constexpr std::size_t kCapacity = kAudioMixCommandQueueCapacity;

    AudioMixCommandQueue() noexcept = default;
    AudioMixCommandQueue(const AudioMixCommandQueue&) = delete;
    AudioMixCommandQueue& operator=(const AudioMixCommandQueue&) = delete;
    AudioMixCommandQueue(AudioMixCommandQueue&&) = delete;
    AudioMixCommandQueue& operator=(AudioMixCommandQueue&&) = delete;
    ~AudioMixCommandQueue() = default;

    // [producer thread; lock-free, allocation-free]
    // Returns false if the command is invalid or the ring is full.
    [[nodiscard]] bool TryPush(const AudioMixCommand& command) noexcept;

    // [consumer thread; lock-free, allocation-free]
    // Returns false if the ring is empty.
    [[nodiscard]] bool TryPop(AudioMixCommand& out) noexcept;

    // [any thread; lock-free approximate snapshot]
    [[nodiscard]] std::size_t SizeApprox() const noexcept;
    [[nodiscard]] bool EmptyApprox() const noexcept { return SizeApprox() == 0U; }

private:
    static constexpr std::size_t kMask = kCapacity - 1U;
    static constexpr std::size_t kCacheLineSeparationBytes =
        sizeof(std::atomic<std::size_t>) < 64U ? (64U - sizeof(std::atomic<std::size_t>)) : 1U;

    std::atomic<std::size_t> write_index_{0U};
    std::array<std::byte, kCacheLineSeparationBytes> producer_consumer_pad_{};
    std::atomic<std::size_t> read_index_{0U};
    std::array<std::byte, kCacheLineSeparationBytes> consumer_slots_pad_{};
    std::array<AudioMixCommand, kCapacity> slots_{};
};

struct AudioMixStreamStats final
{
    std::size_t queued_commands = 0U;
    std::uint64_t commands_processed = 0U;
    std::uint64_t commands_rejected = 0U;
    std::uint64_t commands_dropped = 0U;
    std::uint32_t active_voices = 0U;
};

// Lock-free command-driven real-time audio stream combining AudioMixer and
// AudioMixCommandQueue. Non-copyable and non-movable due to embedded atomics;
// allocated once via Create().
class AudioMixStream final
{
public:
    // [control thread] Preallocates mixer banks and command ring once.
    [[nodiscard]] static std::expected<std::unique_ptr<AudioMixStream>, AudioMixerError> Create(
        AudioMixerConfig config = {}) noexcept;

    AudioMixStream(const AudioMixStream&) = delete;
    AudioMixStream& operator=(const AudioMixStream&) = delete;
    AudioMixStream(AudioMixStream&&) = delete;
    AudioMixStream& operator=(AudioMixStream&&) = delete;
    ~AudioMixStream() = default;

    // [control thread, while audio callback is stopped]
    [[nodiscard]] std::expected<AudioClipHandle, AudioMixerError> LoadClip(
        asset::MonoPcm16IR clip);
    [[nodiscard]] std::expected<void, AudioMixerError> UnloadClip(
        AudioClipHandle handle) noexcept;
    [[nodiscard]] bool HasClip(AudioClipHandle handle) const noexcept;
    [[nodiscard]] std::uint32_t LoadedClipCount() const noexcept;
    [[nodiscard]] std::uint64_t TotalLoadedSamples() const noexcept;
    [[nodiscard]] const AudioMixerConfig& config() const noexcept { return mixer_.config(); }
    [[nodiscard]] std::uint32_t output_sample_rate_hz() const noexcept
    {
        return mixer_.output_sample_rate_hz();
    }

    // [producer / game thread; lock-free, allocation-free, noexcept]
    [[nodiscard]] bool TryEnqueue(const AudioMixCommand& command) noexcept;
    [[nodiscard]] bool TryEnqueuePlay(
        AudioClipHandle clip, AudioPlayParams params = {}) noexcept;
    [[nodiscard]] bool TryEnqueueStopVoice(AudioVoiceHandle voice) noexcept;
    [[nodiscard]] bool TryEnqueueSetVoiceGain(AudioVoiceHandle voice, float gain) noexcept;
    [[nodiscard]] bool TryEnqueueSetVoicePan(AudioVoiceHandle voice, float pan) noexcept;
    [[nodiscard]] bool TryEnqueueSetMasterGain(float gain) noexcept;
    [[nodiscard]] bool TryEnqueueStopAll() noexcept;

    // [consumer / audio callback thread; lock-free, allocation-free, noexcept]
    // Drains at most max_commands (clamped to kCapacity) into the mixer.
    std::size_t DrainCommands(std::size_t max_commands = AudioMixCommandQueue::kCapacity) noexcept;
    std::size_t ProcessAndMixStereoFloat(std::span<float> interleaved_stereo) noexcept;
    std::size_t ProcessAndMixStereoPcm16(std::span<std::int16_t> interleaved_stereo) noexcept;

    // [any thread; lock-free snapshots]
    [[nodiscard]] AudioVoiceHandle LastPlayedVoice() const noexcept;
    [[nodiscard]] std::uint32_t ActiveVoiceCount() const noexcept;
    [[nodiscard]] AudioMixStreamStats Stats() const noexcept;

private:
    explicit AudioMixStream(AudioMixer mixer) noexcept;

    void ApplyCommand(const AudioMixCommand& command) noexcept;

    AudioMixer mixer_;
    AudioMixCommandQueue queue_;
    std::atomic<std::uint64_t> commands_processed_{0U};
    std::atomic<std::uint64_t> commands_rejected_{0U};
    std::atomic<std::uint64_t> commands_dropped_{0U};
    std::atomic<std::uint32_t> active_voices_{0U};
    std::atomic<std::uint64_t> last_played_voice_packed_{0U};
};
} // namespace omega::runtime
