#include "omega/runtime/audio_mixer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>

namespace omega::runtime
{
namespace
{
[[nodiscard]] bool ValidateControlFloat(const float value) noexcept
{
    return std::isfinite(value);
}

[[nodiscard]] float ClampGain(const float gain) noexcept
{
    return std::clamp(gain, kAudioMixerMinGain, kAudioMixerMaxGain);
}

[[nodiscard]] float ClampPan(const float pan) noexcept
{
    return std::clamp(pan, kAudioMixerMinPan, kAudioMixerMaxPan);
}

[[nodiscard]] std::uint32_t NextGeneration(const std::uint32_t current, bool& retired) noexcept
{
    if (current == std::numeric_limits<std::uint32_t>::max())
    {
        retired = true;
        return current;
    }
    return current + 1U;
}

[[nodiscard]] std::int16_t SaturatePcm16(const double normalized_sample) noexcept
{
    const double scaled = normalized_sample * 32768.0;
    if (!std::isfinite(scaled))
        return 0;
    if (scaled >= 32767.0)
        return 32767;
    if (scaled <= -32768.0)
        return -32768;
    const long long rounded = std::llround(scaled);
    if (rounded > 32767LL)
        return 32767;
    if (rounded < -32768LL)
        return -32768;
    return static_cast<std::int16_t>(rounded);
}
} // namespace

AudioMixer::AudioMixer(const AudioMixerConfig config)
    : config_(config),
      clips_(config.max_clips),
      voices_(config.max_voices)
{
}

AudioMixer::AudioMixer(AudioMixer&& other) noexcept
    : config_(other.config_),
      clips_(std::move(other.clips_)),
      voices_(std::move(other.voices_)),
      loaded_clip_count_(std::exchange(other.loaded_clip_count_, 0U)),
      total_loaded_samples_(std::exchange(other.total_loaded_samples_, 0U)),
      active_voice_count_(std::exchange(other.active_voice_count_, 0U)),
      master_gain_(std::exchange(other.master_gain_, 1.0F))
{
    other.clips_.clear();
    other.voices_.clear();
}

AudioMixer& AudioMixer::operator=(AudioMixer&& other) noexcept
{
    if (this == &other)
        return *this;
    config_ = other.config_;
    clips_ = std::move(other.clips_);
    voices_ = std::move(other.voices_);
    loaded_clip_count_ = std::exchange(other.loaded_clip_count_, 0U);
    total_loaded_samples_ = std::exchange(other.total_loaded_samples_, 0U);
    active_voice_count_ = std::exchange(other.active_voice_count_, 0U);
    master_gain_ = std::exchange(other.master_gain_, 1.0F);
    other.clips_.clear();
    other.voices_.clear();
    return *this;
}

std::expected<AudioMixer, AudioMixerError> AudioMixer::Create(const AudioMixerConfig config)
{
    if (config.output_sample_rate_hz < kAudioMixerMinSampleRateHz ||
        config.output_sample_rate_hz > kAudioMixerMaxSampleRateHz)
    {
        return std::unexpected(AudioMixerError{
            .code = AudioMixerErrorCode::InvalidConfiguration,
            .message = "output sample rate is outside supported bounds",
        });
    }
    if (config.max_clips == 0U || config.max_clips > kAudioMixerHardMaxClips)
    {
        return std::unexpected(AudioMixerError{
            .code = AudioMixerErrorCode::InvalidConfiguration,
            .message = "max_clips is outside supported bounds",
        });
    }
    if (config.max_voices == 0U || config.max_voices > kAudioMixerHardMaxVoices)
    {
        return std::unexpected(AudioMixerError{
            .code = AudioMixerErrorCode::InvalidConfiguration,
            .message = "max_voices is outside supported bounds",
        });
    }
    if (config.max_total_samples == 0U ||
        config.max_total_samples > kAudioMixerHardMaxTotalSamples)
    {
        return std::unexpected(AudioMixerError{
            .code = AudioMixerErrorCode::InvalidConfiguration,
            .message = "max_total_samples is outside supported bounds",
        });
    }

    return AudioMixer(config);
}

const AudioMixer::ClipSlot* AudioMixer::ResolveClip(const AudioClipHandle handle) const noexcept
{
    if (handle.IsNull() || handle.slot >= clips_.size())
        return nullptr;
    const ClipSlot& slot = clips_[handle.slot];
    if (!slot.occupied || slot.generation != handle.generation)
        return nullptr;
    return &slot;
}

AudioMixer::ClipSlot* AudioMixer::ResolveClip(const AudioClipHandle handle) noexcept
{
    if (handle.IsNull() || handle.slot >= clips_.size())
        return nullptr;
    ClipSlot& slot = clips_[handle.slot];
    if (!slot.occupied || slot.generation != handle.generation)
        return nullptr;
    return &slot;
}

const AudioMixer::VoiceSlot* AudioMixer::ResolveVoice(const AudioVoiceHandle handle) const noexcept
{
    if (handle.IsNull() || handle.slot >= voices_.size())
        return nullptr;
    const VoiceSlot& slot = voices_[handle.slot];
    if (!slot.active || slot.generation != handle.generation)
        return nullptr;
    return &slot;
}

AudioMixer::VoiceSlot* AudioMixer::ResolveVoice(const AudioVoiceHandle handle) noexcept
{
    if (handle.IsNull() || handle.slot >= voices_.size())
        return nullptr;
    VoiceSlot& slot = voices_[handle.slot];
    if (!slot.active || slot.generation != handle.generation)
        return nullptr;
    return &slot;
}

void AudioMixer::DeactivateVoice(VoiceSlot& slot) noexcept
{
    if (!slot.active)
        return;
    slot.active = false;
    slot.clip_handle = AudioClipHandle{};
    slot.source_cursor = 0.0;
    slot.step_per_output_frame = 0.0;
    slot.paused = false;
    slot.looping = false;
    slot.generation = NextGeneration(slot.generation, slot.retired);
    if (active_voice_count_ > 0U)
        --active_voice_count_;
}

std::expected<AudioClipHandle, AudioMixerError> AudioMixer::LoadClip(asset::MonoPcm16IR clip)
{
    if (clip.sample_rate_hz < kAudioMixerMinSampleRateHz ||
        clip.sample_rate_hz > kAudioMixerMaxSampleRateHz || clip.samples.empty())
    {
        return std::unexpected(AudioMixerError{
            .code = AudioMixerErrorCode::InvalidClip,
            .message = "clip sample rate or sample payload is invalid",
        });
    }

    const auto sample_count = static_cast<std::uint64_t>(clip.samples.size());
    if (sample_count > config_.max_total_samples - total_loaded_samples_)
    {
        return std::unexpected(AudioMixerError{
            .code = AudioMixerErrorCode::SampleBudgetExceeded,
            .message = "clip exceeds remaining mixer sample budget",
        });
    }

    for (std::size_t index = 0U; index < clips_.size(); ++index)
    {
        ClipSlot& slot = clips_[index];
        if (slot.occupied || slot.retired)
            continue;

        bool retired = false;
        const std::uint32_t next_gen = NextGeneration(slot.generation, retired);
        if (retired)
        {
            slot.retired = true;
            continue;
        }

        slot.generation = next_gen;
        slot.occupied = true;
        slot.clip = std::move(clip);
        ++loaded_clip_count_;
        total_loaded_samples_ += sample_count;
        return AudioClipHandle{
            .slot = static_cast<std::uint32_t>(index),
            .generation = slot.generation,
        };
    }

    return std::unexpected(AudioMixerError{
        .code = AudioMixerErrorCode::ClipBankFull,
        .message = "clip bank has no available slot",
    });
}

std::expected<void, AudioMixerError> AudioMixer::UnloadClip(
    const AudioClipHandle handle) noexcept
{
    ClipSlot* const slot = ResolveClip(handle);
    if (slot == nullptr)
    {
        return std::unexpected(AudioMixerError{
            .code = AudioMixerErrorCode::InvalidHandle,
            .message = "clip handle is invalid or stale",
        });
    }

    // Stop any active voices referencing this clip before releasing storage.
    for (VoiceSlot& voice : voices_)
    {
        if (voice.active && voice.clip_handle == handle)
            DeactivateVoice(voice);
    }

    const auto sample_count = static_cast<std::uint64_t>(slot->clip.samples.size());
    slot->clip = asset::MonoPcm16IR{};
    slot->occupied = false;
    slot->generation = NextGeneration(slot->generation, slot->retired);
    if (loaded_clip_count_ > 0U)
        --loaded_clip_count_;
    if (total_loaded_samples_ >= sample_count)
        total_loaded_samples_ -= sample_count;
    else
        total_loaded_samples_ = 0U;

    return {};
}

bool AudioMixer::HasClip(const AudioClipHandle handle) const noexcept
{
    return ResolveClip(handle) != nullptr;
}

std::expected<AudioVoiceHandle, AudioMixerError> AudioMixer::Play(
    const AudioClipHandle clip_handle, const AudioPlayParams params) noexcept
{
    if (!ValidateControlFloat(params.gain) || !ValidateControlFloat(params.pan))
    {
        return std::unexpected(AudioMixerError{
            .code = AudioMixerErrorCode::InvalidParameter,
            .message = "play gain and pan must be finite",
        });
    }

    const ClipSlot* const clip_slot = ResolveClip(clip_handle);
    if (clip_slot == nullptr)
    {
        return std::unexpected(AudioMixerError{
            .code = AudioMixerErrorCode::InvalidHandle,
            .message = "clip handle is invalid or stale",
        });
    }

    for (std::size_t index = 0U; index < voices_.size(); ++index)
    {
        VoiceSlot& voice = voices_[index];
        if (voice.active || voice.retired)
            continue;

        bool retired = false;
        const std::uint32_t next_gen = NextGeneration(voice.generation, retired);
        if (retired)
        {
            voice.retired = true;
            continue;
        }

        voice.generation = next_gen;
        voice.active = true;
        voice.clip_handle = clip_handle;
        voice.source_cursor = 0.0;
        voice.step_per_output_frame =
            static_cast<double>(clip_slot->clip.sample_rate_hz) /
            static_cast<double>(config_.output_sample_rate_hz);
        voice.gain = ClampGain(params.gain);
        voice.pan = ClampPan(params.pan);
        voice.looping = params.looping;
        voice.paused = params.paused;
        ++active_voice_count_;

        return AudioVoiceHandle{
            .slot = static_cast<std::uint32_t>(index),
            .generation = voice.generation,
        };
    }

    return std::unexpected(AudioMixerError{
        .code = AudioMixerErrorCode::VoicePoolExhausted,
        .message = "active voice pool is full",
    });
}

std::expected<void, AudioMixerError> AudioMixer::Stop(const AudioVoiceHandle handle) noexcept
{
    VoiceSlot* const voice = ResolveVoice(handle);
    if (voice == nullptr)
    {
        return std::unexpected(AudioMixerError{
            .code = AudioMixerErrorCode::InvalidHandle,
            .message = "voice handle is invalid or stale",
        });
    }
    DeactivateVoice(*voice);
    return {};
}

std::expected<void, AudioMixerError> AudioMixer::SetPaused(
    const AudioVoiceHandle handle, const bool paused) noexcept
{
    VoiceSlot* const voice = ResolveVoice(handle);
    if (voice == nullptr)
    {
        return std::unexpected(AudioMixerError{
            .code = AudioMixerErrorCode::InvalidHandle,
            .message = "voice handle is invalid or stale",
        });
    }
    voice->paused = paused;
    return {};
}

std::expected<void, AudioMixerError> AudioMixer::SetGain(
    const AudioVoiceHandle handle, const float gain) noexcept
{
    if (!ValidateControlFloat(gain))
    {
        return std::unexpected(AudioMixerError{
            .code = AudioMixerErrorCode::InvalidParameter,
            .message = "voice gain must be finite",
        });
    }
    VoiceSlot* const voice = ResolveVoice(handle);
    if (voice == nullptr)
    {
        return std::unexpected(AudioMixerError{
            .code = AudioMixerErrorCode::InvalidHandle,
            .message = "voice handle is invalid or stale",
        });
    }
    voice->gain = ClampGain(gain);
    return {};
}

std::expected<void, AudioMixerError> AudioMixer::SetPan(
    const AudioVoiceHandle handle, const float pan) noexcept
{
    if (!ValidateControlFloat(pan))
    {
        return std::unexpected(AudioMixerError{
            .code = AudioMixerErrorCode::InvalidParameter,
            .message = "voice pan must be finite",
        });
    }
    VoiceSlot* const voice = ResolveVoice(handle);
    if (voice == nullptr)
    {
        return std::unexpected(AudioMixerError{
            .code = AudioMixerErrorCode::InvalidHandle,
            .message = "voice handle is invalid or stale",
        });
    }
    voice->pan = ClampPan(pan);
    return {};
}

std::expected<void, AudioMixerError> AudioMixer::SetLooping(
    const AudioVoiceHandle handle, const bool looping) noexcept
{
    VoiceSlot* const voice = ResolveVoice(handle);
    if (voice == nullptr)
    {
        return std::unexpected(AudioMixerError{
            .code = AudioMixerErrorCode::InvalidHandle,
            .message = "voice handle is invalid or stale",
        });
    }
    voice->looping = looping;
    return {};
}

void AudioMixer::StopAll() noexcept
{
    for (VoiceSlot& voice : voices_)
    {
        if (voice.active)
            DeactivateVoice(voice);
    }
}

bool AudioMixer::IsVoiceActive(const AudioVoiceHandle handle) const noexcept
{
    return ResolveVoice(handle) != nullptr;
}

std::expected<void, AudioMixerError> AudioMixer::SetMasterGain(const float gain) noexcept
{
    if (!ValidateControlFloat(gain))
    {
        return std::unexpected(AudioMixerError{
            .code = AudioMixerErrorCode::InvalidParameter,
            .message = "master gain must be finite",
        });
    }
    master_gain_ = ClampGain(gain);
    return {};
}

void AudioMixer::MixSingleFrame(double& out_left, double& out_right) noexcept
{
    double left_acc = 0.0;
    double right_acc = 0.0;
    const double master = static_cast<double>(master_gain_);

    for (VoiceSlot& voice : voices_)
    {
        if (!voice.active || voice.paused)
            continue;

        const ClipSlot* const clip_slot = ResolveClip(voice.clip_handle);
        if (clip_slot == nullptr || clip_slot->clip.samples.empty())
        {
            DeactivateVoice(voice);
            continue;
        }

        const auto& samples = clip_slot->clip.samples;
        const std::size_t sample_count = samples.size();
        const double sample_count_d = static_cast<double>(sample_count);

        if (!std::isfinite(voice.source_cursor) || voice.source_cursor < 0.0)
        {
            DeactivateVoice(voice);
            continue;
        }

        if (voice.source_cursor >= sample_count_d)
        {
            if (voice.looping)
            {
                voice.source_cursor = std::fmod(voice.source_cursor, sample_count_d);
            }
            else
            {
                DeactivateVoice(voice);
                continue;
            }
        }

        const auto index0 = static_cast<std::size_t>(voice.source_cursor);
        if (index0 >= sample_count)
        {
            DeactivateVoice(voice);
            continue;
        }

        const double frac = voice.source_cursor - static_cast<double>(index0);
        const double s0 = static_cast<double>(samples[index0]) / 32768.0;
        double s1 = 0.0;
        if (index0 + 1U < sample_count)
            s1 = static_cast<double>(samples[index0 + 1U]) / 32768.0;
        else if (voice.looping)
            s1 = static_cast<double>(samples[0]) / 32768.0;

        const double mono = s0 + (s1 - s0) * frac;
        const double pan = static_cast<double>(voice.pan);
        const double left_pan = std::clamp(1.0 - pan, 0.0, 1.0);
        const double right_pan = std::clamp(1.0 + pan, 0.0, 1.0);
        const double gain = static_cast<double>(voice.gain) * master;

        left_acc += mono * left_pan * gain;
        right_acc += mono * right_pan * gain;

        voice.source_cursor += voice.step_per_output_frame;
        if (voice.source_cursor >= sample_count_d)
        {
            if (voice.looping)
            {
                voice.source_cursor = std::fmod(voice.source_cursor, sample_count_d);
                if (voice.source_cursor < 0.0 || !std::isfinite(voice.source_cursor))
                    voice.source_cursor = 0.0;
            }
            else
            {
                DeactivateVoice(voice);
            }
        }
    }

    out_left = left_acc;
    out_right = right_acc;
}

std::size_t AudioMixer::MixStereoFloat(const std::span<float> interleaved_stereo) noexcept
{
    if (interleaved_stereo.empty() || (interleaved_stereo.size() % 2U) != 0U)
        return 0U;

    const std::size_t frame_count = interleaved_stereo.size() / 2U;
    for (std::size_t frame = 0U; frame < frame_count; ++frame)
    {
        double left = 0.0;
        double right = 0.0;
        MixSingleFrame(left, right);
        interleaved_stereo[frame * 2U] = static_cast<float>(std::clamp(left, -1.0, 1.0));
        interleaved_stereo[frame * 2U + 1U] = static_cast<float>(std::clamp(right, -1.0, 1.0));
    }
    return frame_count;
}

std::size_t AudioMixer::MixStereoPcm16(const std::span<std::int16_t> interleaved_stereo) noexcept
{
    if (interleaved_stereo.empty() || (interleaved_stereo.size() % 2U) != 0U)
        return 0U;

    const std::size_t frame_count = interleaved_stereo.size() / 2U;
    for (std::size_t frame = 0U; frame < frame_count; ++frame)
    {
        double left = 0.0;
        double right = 0.0;
        MixSingleFrame(left, right);
        interleaved_stereo[frame * 2U] = SaturatePcm16(left);
        interleaved_stereo[frame * 2U + 1U] = SaturatePcm16(right);
    }
    return frame_count;
}
} // namespace omega::runtime
