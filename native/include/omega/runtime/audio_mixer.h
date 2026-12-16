#pragma once

#include "omega/asset/audio_ir.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <vector>

namespace omega::runtime
{
// Project-owned bounded native audio mixer and MonoPcm16IR clip bank.
// This is a clean-room native runtime service only; it claims NO retail
// soundbank, PS2 SPU2 mixing, DSP, voice-stealing, envelope, or timing parity.

inline constexpr std::uint32_t kAudioMixerMinSampleRateHz = 4000U;
inline constexpr std::uint32_t kAudioMixerMaxSampleRateHz = 192000U;
inline constexpr std::uint32_t kAudioMixerDefaultSampleRateHz = 48000U;

inline constexpr std::uint32_t kAudioMixerHardMaxClips = 1024U;
inline constexpr std::uint32_t kAudioMixerHardMaxVoices = 128U;
inline constexpr std::uint64_t kAudioMixerHardMaxTotalSamples = 64'000'000ULL;

inline constexpr float kAudioMixerMinGain = 0.0F;
inline constexpr float kAudioMixerMaxGain = 2.0F;
inline constexpr float kAudioMixerMinPan = -1.0F;
inline constexpr float kAudioMixerMaxPan = 1.0F;

struct AudioMixerConfig final
{
    std::uint32_t output_sample_rate_hz = kAudioMixerDefaultSampleRateHz;
    std::uint32_t max_clips = 256U;
    std::uint32_t max_voices = 32U;
    std::uint64_t max_total_samples = 16'000'000ULL;

    [[nodiscard]] constexpr bool operator==(const AudioMixerConfig&) const noexcept = default;
};

enum class AudioMixerErrorCode : std::uint8_t
{
    InvalidConfiguration = 0U,
    InvalidClip,
    ClipBankFull,
    SampleBudgetExceeded,
    InvalidHandle,
    VoicePoolExhausted,
    InvalidParameter,
};

[[nodiscard]] constexpr std::string_view AudioMixerErrorCodeName(
    const AudioMixerErrorCode code) noexcept
{
    switch (code)
    {
    case AudioMixerErrorCode::InvalidConfiguration:
        return "invalid_configuration";
    case AudioMixerErrorCode::InvalidClip:
        return "invalid_clip";
    case AudioMixerErrorCode::ClipBankFull:
        return "clip_bank_full";
    case AudioMixerErrorCode::SampleBudgetExceeded:
        return "sample_budget_exceeded";
    case AudioMixerErrorCode::InvalidHandle:
        return "invalid_handle";
    case AudioMixerErrorCode::VoicePoolExhausted:
        return "voice_pool_exhausted";
    case AudioMixerErrorCode::InvalidParameter:
        return "invalid_parameter";
    }
    return "invalid_parameter";
}

struct AudioMixerError final
{
    AudioMixerErrorCode code = AudioMixerErrorCode::InvalidConfiguration;
    std::string_view message;
};

struct AudioClipHandle final
{
    std::uint32_t slot = 0U;
    std::uint32_t generation = 0U;

    [[nodiscard]] constexpr bool IsNull() const noexcept { return generation == 0U; }
    [[nodiscard]] constexpr bool operator==(const AudioClipHandle&) const noexcept = default;
};

struct AudioVoiceHandle final
{
    std::uint32_t slot = 0U;
    std::uint32_t generation = 0U;

    [[nodiscard]] constexpr bool IsNull() const noexcept { return generation == 0U; }
    [[nodiscard]] constexpr bool operator==(const AudioVoiceHandle&) const noexcept = default;
};

struct AudioPlayParams final
{
    float gain = 1.0F;
    float pan = 0.0F;
    bool looping = false;
    bool paused = false;
};

class AudioMixer final
{
public:
    // [game/control thread] Preallocates clip and voice slot storage once.
    [[nodiscard]] static std::expected<AudioMixer, AudioMixerError> Create(
        AudioMixerConfig config = {});

    AudioMixer(AudioMixer&&) noexcept = default;
    AudioMixer& operator=(AudioMixer&&) noexcept = default;
    AudioMixer(const AudioMixer&) = delete;
    AudioMixer& operator=(const AudioMixer&) = delete;
    ~AudioMixer() = default;

    [[nodiscard]] std::uint32_t output_sample_rate_hz() const noexcept
    {
        return config_.output_sample_rate_hz;
    }
    [[nodiscard]] const AudioMixerConfig& config() const noexcept { return config_; }

    // Clip bank management (control thread; externally synchronized with Mix*).
    [[nodiscard]] std::expected<AudioClipHandle, AudioMixerError> LoadClip(
        asset::MonoPcm16IR clip);
    [[nodiscard]] std::expected<void, AudioMixerError> UnloadClip(AudioClipHandle handle) noexcept;
    [[nodiscard]] bool HasClip(AudioClipHandle handle) const noexcept;
    [[nodiscard]] std::uint32_t LoadedClipCount() const noexcept { return loaded_clip_count_; }
    [[nodiscard]] std::uint64_t TotalLoadedSamples() const noexcept
    {
        return total_loaded_samples_;
    }

    // Voice lifecycle & control (control thread; externally synchronized with Mix*).
    [[nodiscard]] std::expected<AudioVoiceHandle, AudioMixerError> Play(
        AudioClipHandle clip, AudioPlayParams params = {}) noexcept;
    [[nodiscard]] std::expected<void, AudioMixerError> Stop(AudioVoiceHandle voice) noexcept;
    [[nodiscard]] std::expected<void, AudioMixerError> SetPaused(
        AudioVoiceHandle voice, bool paused) noexcept;
    [[nodiscard]] std::expected<void, AudioMixerError> SetGain(
        AudioVoiceHandle voice, float gain) noexcept;
    [[nodiscard]] std::expected<void, AudioMixerError> SetPan(
        AudioVoiceHandle voice, float pan) noexcept;
    [[nodiscard]] std::expected<void, AudioMixerError> SetLooping(
        AudioVoiceHandle voice, bool looping) noexcept;
    void StopAll() noexcept;

    [[nodiscard]] bool IsVoiceActive(AudioVoiceHandle voice) const noexcept;
    [[nodiscard]] std::uint32_t ActiveVoiceCount() const noexcept { return active_voice_count_; }

    [[nodiscard]] float MasterGain() const noexcept { return master_gain_; }
    [[nodiscard]] std::expected<void, AudioMixerError> SetMasterGain(float gain) noexcept;

    // [audio/mix thread; allocation-free, I/O-free, noexcept]
    // Renders interleaved stereo frames into caller buffer. Returns the number
    // of stereo frames written (0 if output size is empty or odd).
    std::size_t MixStereoFloat(std::span<float> interleaved_stereo) noexcept;
    std::size_t MixStereoPcm16(std::span<std::int16_t> interleaved_stereo) noexcept;

private:
    struct ClipSlot final
    {
        std::uint32_t generation = 0U;
        bool occupied = false;
        bool retired = false;
        asset::MonoPcm16IR clip;
    };

    struct VoiceSlot final
    {
        std::uint32_t generation = 0U;
        bool active = false;
        bool retired = false;
        AudioClipHandle clip_handle{};
        double source_cursor = 0.0;
        double step_per_output_frame = 0.0;
        float gain = 1.0F;
        float pan = 0.0F;
        bool looping = false;
        bool paused = false;
    };

    explicit AudioMixer(AudioMixerConfig config);

    [[nodiscard]] const ClipSlot* ResolveClip(AudioClipHandle handle) const noexcept;
    [[nodiscard]] ClipSlot* ResolveClip(AudioClipHandle handle) noexcept;
    [[nodiscard]] const VoiceSlot* ResolveVoice(AudioVoiceHandle handle) const noexcept;
    [[nodiscard]] VoiceSlot* ResolveVoice(AudioVoiceHandle handle) noexcept;
    void DeactivateVoice(VoiceSlot& slot) noexcept;
    void MixSingleFrame(double& out_left, double& out_right) noexcept;

    AudioMixerConfig config_{};
    std::vector<ClipSlot> clips_;
    std::vector<VoiceSlot> voices_;
    std::uint32_t loaded_clip_count_ = 0U;
    std::uint64_t total_loaded_samples_ = 0U;
    std::uint32_t active_voice_count_ = 0U;
    float master_gain_ = 1.0F;
};
} // namespace omega::runtime
