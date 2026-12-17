#include "omega/runtime/audio_mix_stream.h"

#include <algorithm>
#include <cmath>
#include <new>
#include <utility>

namespace omega::runtime
{
namespace
{
[[nodiscard]] constexpr std::uint64_t PackVoiceHandle(const AudioVoiceHandle handle) noexcept
{
    return (static_cast<std::uint64_t>(handle.generation) << 32U) |
           static_cast<std::uint64_t>(handle.slot);
}

[[nodiscard]] constexpr AudioVoiceHandle UnpackVoiceHandle(const std::uint64_t packed) noexcept
{
    return AudioVoiceHandle{
        .slot = static_cast<std::uint32_t>(packed & 0xFFFF'FFFFULL),
        .generation = static_cast<std::uint32_t>(packed >> 32U),
    };
}
} // namespace

bool IsAudioMixCommandValid(const AudioMixCommand& command) noexcept
{
    if (!IsValidAudioMixCommandKind(command.kind))
    {
        return false;
    }

    switch (command.kind)
    {
    case AudioMixCommandKind::PlayClip:
        return !command.clip.IsNull() && std::isfinite(command.play_params.gain) &&
               std::isfinite(command.play_params.pan);
    case AudioMixCommandKind::StopVoice:
        return !command.voice.IsNull();
    case AudioMixCommandKind::SetVoiceGain:
    case AudioMixCommandKind::SetVoicePan:
        return !command.voice.IsNull() && std::isfinite(command.scalar_value);
    case AudioMixCommandKind::SetMasterGain:
        return std::isfinite(command.scalar_value);
    case AudioMixCommandKind::StopAll:
        return true;
    }
    return false;
}

bool AudioMixCommandQueue::TryPush(const AudioMixCommand& command) noexcept
{
    if (!IsAudioMixCommandValid(command))
    {
        return false;
    }

    const std::size_t write = write_index_.load(std::memory_order_relaxed);
    const std::size_t read = read_index_.load(std::memory_order_acquire);
    if ((write - read) >= kCapacity)
    {
        return false;
    }

    slots_[write & kMask] = command;
    write_index_.store(write + 1U, std::memory_order_release);
    return true;
}

bool AudioMixCommandQueue::TryPop(AudioMixCommand& out) noexcept
{
    const std::size_t read = read_index_.load(std::memory_order_relaxed);
    const std::size_t write = write_index_.load(std::memory_order_acquire);
    if (write == read)
    {
        return false;
    }

    out = slots_[read & kMask];
    read_index_.store(read + 1U, std::memory_order_release);
    return true;
}

std::size_t AudioMixCommandQueue::SizeApprox() const noexcept
{
    const std::size_t write = write_index_.load(std::memory_order_acquire);
    const std::size_t read = read_index_.load(std::memory_order_acquire);
    const std::size_t diff = write - read;
    return diff > kCapacity ? 0U : diff;
}

std::expected<std::unique_ptr<AudioMixStream>, AudioMixerError> AudioMixStream::Create(
    const AudioMixerConfig config) noexcept
{
    try
    {
        auto mixer = AudioMixer::Create(config);
        if (!mixer)
        {
            return std::unexpected(mixer.error());
        }
        return std::unique_ptr<AudioMixStream>(new AudioMixStream(std::move(*mixer)));
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(AudioMixerError{
            .code = AudioMixerErrorCode::InvalidConfiguration,
            .message = "audio mix stream allocation failed",
        });
    }
}

AudioMixStream::AudioMixStream(AudioMixer mixer) noexcept : mixer_(std::move(mixer)) {}

std::expected<AudioClipHandle, AudioMixerError> AudioMixStream::LoadClip(asset::MonoPcm16IR clip)
{
    return mixer_.LoadClip(std::move(clip));
}

std::expected<void, AudioMixerError> AudioMixStream::UnloadClip(
    const AudioClipHandle handle) noexcept
{
    auto res = mixer_.UnloadClip(handle);
    active_voices_.store(mixer_.ActiveVoiceCount(), std::memory_order_release);
    return res;
}

bool AudioMixStream::HasClip(const AudioClipHandle handle) const noexcept
{
    return mixer_.HasClip(handle);
}

std::uint32_t AudioMixStream::LoadedClipCount() const noexcept
{
    return mixer_.LoadedClipCount();
}

std::uint64_t AudioMixStream::TotalLoadedSamples() const noexcept
{
    return mixer_.TotalLoadedSamples();
}

bool AudioMixStream::TryEnqueue(const AudioMixCommand& command) noexcept
{
    if (!queue_.TryPush(command))
    {
        commands_dropped_.fetch_add(1U, std::memory_order_relaxed);
        return false;
    }
    return true;
}

bool AudioMixStream::TryEnqueuePlay(
    const AudioClipHandle clip, const AudioPlayParams params) noexcept
{
    return TryEnqueue(AudioMixCommand{
        .kind = AudioMixCommandKind::PlayClip,
        .clip = clip,
        .play_params = params,
    });
}

bool AudioMixStream::TryEnqueueStopVoice(const AudioVoiceHandle voice) noexcept
{
    return TryEnqueue(AudioMixCommand{
        .kind = AudioMixCommandKind::StopVoice,
        .voice = voice,
    });
}

bool AudioMixStream::TryEnqueueSetVoiceGain(
    const AudioVoiceHandle voice, const float gain) noexcept
{
    return TryEnqueue(AudioMixCommand{
        .kind = AudioMixCommandKind::SetVoiceGain,
        .voice = voice,
        .scalar_value = gain,
    });
}

bool AudioMixStream::TryEnqueueSetVoicePan(
    const AudioVoiceHandle voice, const float pan) noexcept
{
    return TryEnqueue(AudioMixCommand{
        .kind = AudioMixCommandKind::SetVoicePan,
        .voice = voice,
        .scalar_value = pan,
    });
}

bool AudioMixStream::TryEnqueueSetMasterGain(const float gain) noexcept
{
    return TryEnqueue(AudioMixCommand{
        .kind = AudioMixCommandKind::SetMasterGain,
        .scalar_value = gain,
    });
}

bool AudioMixStream::TryEnqueueStopAll() noexcept
{
    return TryEnqueue(AudioMixCommand{
        .kind = AudioMixCommandKind::StopAll,
    });
}

void AudioMixStream::ApplyCommand(const AudioMixCommand& command) noexcept
{
    bool ok = false;
    switch (command.kind)
    {
    case AudioMixCommandKind::PlayClip:
    {
        auto played = mixer_.Play(command.clip, command.play_params);
        if (played)
        {
            last_played_voice_packed_.store(
                PackVoiceHandle(*played), std::memory_order_release);
            ok = true;
        }
        break;
    }
    case AudioMixCommandKind::StopVoice:
        ok = mixer_.Stop(command.voice).has_value();
        break;
    case AudioMixCommandKind::SetVoiceGain:
        ok = mixer_.SetGain(command.voice, command.scalar_value).has_value();
        break;
    case AudioMixCommandKind::SetVoicePan:
        ok = mixer_.SetPan(command.voice, command.scalar_value).has_value();
        break;
    case AudioMixCommandKind::SetMasterGain:
        ok = mixer_.SetMasterGain(command.scalar_value).has_value();
        break;
    case AudioMixCommandKind::StopAll:
        mixer_.StopAll();
        ok = true;
        break;
    }

    if (ok)
    {
        commands_processed_.fetch_add(1U, std::memory_order_relaxed);
    }
    else
    {
        commands_rejected_.fetch_add(1U, std::memory_order_relaxed);
    }
}

std::size_t AudioMixStream::DrainCommands(const std::size_t max_commands) noexcept
{
    const std::size_t budget = std::min(max_commands, AudioMixCommandQueue::kCapacity);
    std::size_t drained = 0U;
    AudioMixCommand command{};
    while (drained < budget && queue_.TryPop(command))
    {
        ApplyCommand(command);
        ++drained;
    }
    active_voices_.store(mixer_.ActiveVoiceCount(), std::memory_order_release);
    return drained;
}

std::size_t AudioMixStream::ProcessAndMixStereoFloat(
    const std::span<float> interleaved_stereo) noexcept
{
    (void)DrainCommands();
    const std::size_t frames = mixer_.MixStereoFloat(interleaved_stereo);
    active_voices_.store(mixer_.ActiveVoiceCount(), std::memory_order_release);
    return frames;
}

std::size_t AudioMixStream::ProcessAndMixStereoPcm16(
    const std::span<std::int16_t> interleaved_stereo) noexcept
{
    (void)DrainCommands();
    const std::size_t frames = mixer_.MixStereoPcm16(interleaved_stereo);
    active_voices_.store(mixer_.ActiveVoiceCount(), std::memory_order_release);
    return frames;
}

AudioVoiceHandle AudioMixStream::LastPlayedVoice() const noexcept
{
    return UnpackVoiceHandle(last_played_voice_packed_.load(std::memory_order_acquire));
}

std::uint32_t AudioMixStream::ActiveVoiceCount() const noexcept
{
    return active_voices_.load(std::memory_order_acquire);
}

AudioMixStreamStats AudioMixStream::Stats() const noexcept
{
    return AudioMixStreamStats{
        .queued_commands = queue_.SizeApprox(),
        .commands_processed = commands_processed_.load(std::memory_order_relaxed),
        .commands_rejected = commands_rejected_.load(std::memory_order_relaxed),
        .commands_dropped = commands_dropped_.load(std::memory_order_relaxed),
        .active_voices = active_voices_.load(std::memory_order_acquire),
    };
}
} // namespace omega::runtime
