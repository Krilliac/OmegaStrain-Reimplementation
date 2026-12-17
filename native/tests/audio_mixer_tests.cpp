#include "omega/runtime/audio_mixer.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <string_view>
#include <vector>

namespace mixer_alloc_guard
{
std::atomic<bool> forbid_allocations{false};
std::atomic<std::uint64_t> forbidden_hits{0U};
} // namespace mixer_alloc_guard

void* operator new(const std::size_t size)
{
    if (mixer_alloc_guard::forbid_allocations.load(std::memory_order_relaxed))
        mixer_alloc_guard::forbidden_hits.fetch_add(1U, std::memory_order_relaxed);
    if (void* const memory = std::malloc(size == 0U ? 1U : size))
        return memory;
    throw std::bad_alloc{};
}

void operator delete(void* const memory) noexcept
{
    std::free(memory);
}

void operator delete(void* const memory, const std::size_t) noexcept
{
    std::free(memory);
}

namespace
{
using namespace omega::runtime;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

omega::asset::MonoPcm16IR MakeConstantClip(const std::uint32_t sample_rate_hz,
                                           const std::size_t sample_count,
                                           const std::int16_t value)
{
    omega::asset::MonoPcm16IR clip;
    clip.sample_rate_hz = sample_rate_hz;
    clip.samples.assign(sample_count, value);
    return clip;
}

omega::asset::MonoPcm16IR MakeRampClip(const std::uint32_t sample_rate_hz,
                                       const std::size_t sample_count)
{
    omega::asset::MonoPcm16IR clip;
    clip.sample_rate_hz = sample_rate_hz;
    clip.samples.resize(sample_count);
    for (std::size_t i = 0U; i < sample_count; ++i)
    {
        clip.samples[i] = static_cast<std::int16_t>(
            (static_cast<std::int64_t>(i) * 16384LL) /
            static_cast<std::int64_t>(sample_count > 1U ? sample_count - 1U : 1U));
    }
    return clip;
}

void TestConfigValidation()
{
    {
        AudioMixerConfig bad{};
        bad.output_sample_rate_hz = 100U;
        const auto res = AudioMixer::Create(bad);
        Check(!res && res.error().code == AudioMixerErrorCode::InvalidConfiguration,
              "rejects below-min sample rate");
    }
    {
        AudioMixerConfig bad{};
        bad.output_sample_rate_hz = kAudioMixerMaxSampleRateHz + 1U;
        const auto res = AudioMixer::Create(bad);
        Check(!res && res.error().code == AudioMixerErrorCode::InvalidConfiguration,
              "rejects above-max sample rate");
    }
    {
        AudioMixerConfig bad{};
        bad.max_clips = 0U;
        Check(!AudioMixer::Create(bad), "rejects zero max_clips");
        bad.max_clips = kAudioMixerHardMaxClips + 1U;
        Check(!AudioMixer::Create(bad), "rejects widened max_clips");
    }
    {
        AudioMixerConfig bad{};
        bad.max_voices = 0U;
        Check(!AudioMixer::Create(bad), "rejects zero max_voices");
        bad.max_voices = kAudioMixerHardMaxVoices + 1U;
        Check(!AudioMixer::Create(bad), "rejects widened max_voices");
    }
    {
        AudioMixerConfig bad{};
        bad.max_total_samples = 0U;
        Check(!AudioMixer::Create(bad), "rejects zero max_total_samples");
        bad.max_total_samples = kAudioMixerHardMaxTotalSamples + 1U;
        Check(!AudioMixer::Create(bad), "rejects widened max_total_samples");
    }
}

void TestClipBankBudgetsAndStaleHandles()
{
    AudioMixerConfig cfg{};
    cfg.max_clips = 2U;
    cfg.max_voices = 4U;
    cfg.max_total_samples = 100U;

    auto mixer_res = AudioMixer::Create(cfg);
    Check(mixer_res.has_value(), "creates bounded AudioMixer");
    if (!mixer_res)
        return;
    AudioMixer& mixer = *mixer_res;

    // Invalid clip rejected.
    Check(!mixer.LoadClip(MakeConstantClip(0U, 10U, 1000)), "rejects zero sample rate clip");
    Check(!mixer.LoadClip(MakeConstantClip(22050U, 0U, 1000)), "rejects empty clip");

    // Sample budget enforced.
    const auto too_big = mixer.LoadClip(MakeConstantClip(22050U, 101U, 1000));
    Check(!too_big && too_big.error().code == AudioMixerErrorCode::SampleBudgetExceeded,
          "rejects clip exceeding total sample budget");

    const auto c1 = mixer.LoadClip(MakeConstantClip(22050U, 60U, 8000));
    Check(c1.has_value() && mixer.HasClip(*c1) && mixer.LoadedClipCount() == 1U &&
              mixer.TotalLoadedSamples() == 60U,
          "loads first clip and accounts samples");

    const auto over_rem = mixer.LoadClip(MakeConstantClip(22050U, 41U, 8000));
    Check(!over_rem && over_rem.error().code == AudioMixerErrorCode::SampleBudgetExceeded,
          "enforces cumulative sample budget");

    const auto c2 = mixer.LoadClip(MakeConstantClip(22050U, 40U, 4000));
    Check(c2.has_value() && mixer.LoadedClipCount() == 2U && mixer.TotalLoadedSamples() == 100U,
          "loads second clip up to exact budget");

    // Bank full (even with 1-sample clip after unloading? Wait: test bank full first).
    // Reload with smaller sample counts so bank full is hit before sample budget.
    Check(mixer.UnloadClip(*c2).has_value(), "unloads c2");
    const auto c2_small = mixer.LoadClip(MakeConstantClip(22050U, 10U, 4000));
    Check(c2_small.has_value(), "reuses freed clip slot with new generation");
    Check(!mixer.HasClip(*c2), "stale c2 handle is rejected after slot reuse");
    Check(*c2_small != *c2, "reused clip handle has distinct generation");

    const auto c3 = mixer.LoadClip(MakeConstantClip(22050U, 5U, 1000));
    Check(!c3 && c3.error().code == AudioMixerErrorCode::ClipBankFull,
          "rejects clip when clip bank slots are exhausted");

    // Unloading a clip automatically stops active voices referencing it.
    const auto v1 = mixer.Play(*c1);
    Check(v1.has_value() && mixer.IsVoiceActive(*v1) && mixer.ActiveVoiceCount() == 1U,
          "plays c1 on active voice");
    Check(mixer.UnloadClip(*c1).has_value(), "unloads active clip cleanly");
    Check(!mixer.HasClip(*c1) && !mixer.IsVoiceActive(*v1) && mixer.ActiveVoiceCount() == 0U,
          "unloading clip stops active voices and invalidates both handles");
    Check(!mixer.Play(*c1), "playing stale unloaded clip fails closed");
    Check(!mixer.Stop(*v1), "stopping stale voice fails closed");
}

void TestVoiceControlsNanRejectionAndPoolExhaustion()
{
    AudioMixerConfig cfg{};
    cfg.max_clips = 4U;
    cfg.max_voices = 2U;
    auto mixer = *AudioMixer::Create(cfg);
    const auto clip = *mixer.LoadClip(MakeConstantClip(48000U, 1000U, 16384));

    const float nan_val = std::numeric_limits<float>::quiet_NaN();
    const float inf_val = std::numeric_limits<float>::infinity();

    Check(!mixer.Play(clip, AudioPlayParams{.gain = nan_val}), "Play rejects NaN gain");
    Check(!mixer.Play(clip, AudioPlayParams{.pan = inf_val}), "Play rejects Inf pan");
    Check(!mixer.SetMasterGain(nan_val), "SetMasterGain rejects NaN");
    Check(!mixer.SetMasterGain(-inf_val), "SetMasterGain rejects -Inf");

    const auto v1 = mixer.Play(clip, AudioPlayParams{.gain = 5.0F, .pan = -3.0F});
    const auto v2 = mixer.Play(clip, AudioPlayParams{.gain = -2.0F, .pan = 4.0F});
    Check(v1.has_value() && v2.has_value() && mixer.ActiveVoiceCount() == 2U,
          "activates up to max_voices");

    const auto v3 = mixer.Play(clip);
    Check(!v3 && v3.error().code == AudioMixerErrorCode::VoicePoolExhausted,
          "voice pool fails closed when exhausted");

    Check(!mixer.SetGain(*v1, nan_val), "SetGain rejects NaN");
    Check(!mixer.SetPan(*v1, inf_val), "SetPan rejects Inf");
    Check(mixer.SetPaused(*v1, true).has_value(), "SetPaused accepts live handle");
    Check(mixer.SetLooping(*v1, true).has_value(), "SetLooping accepts live handle");
    Check(mixer.SetGain(*v1, 0.5F).has_value(), "SetGain accepts finite value");
    Check(mixer.SetPan(*v1, 0.25F).has_value(), "SetPan accepts finite value");

    mixer.StopAll();
    Check(mixer.ActiveVoiceCount() == 0U && !mixer.IsVoiceActive(*v1) && !mixer.IsVoiceActive(*v2),
          "StopAll deactivates all voices and expires handles");
}

void TestResamplingPanSaturationAndZeroAllocationMix()
{
    AudioMixerConfig cfg{};
    cfg.output_sample_rate_hz = 48000U;
    cfg.max_clips = 8U;
    cfg.max_voices = 8U;
    auto mixer = *AudioMixer::Create(cfg);

    // 1. Pan isolation at native 48 kHz (constant 16384 = +0.5 normalized).
    const auto const_clip = *mixer.LoadClip(MakeConstantClip(48000U, 16U, 16384));
    const auto left_voice = *mixer.Play(const_clip, AudioPlayParams{.gain = 1.0F, .pan = -1.0F});
    std::array<float, 8U> float_buf{};
    Check(mixer.MixStereoFloat(float_buf) == 4U, "MixStereoFloat renders exact frame count");
    Check(std::fabs(float_buf[0] - 0.5F) < 1e-4F && std::fabs(float_buf[1]) < 1e-6F,
          "hard-left pan puts signal exclusively on left channel");
    Check(mixer.Stop(left_voice).has_value(), "stops left voice");

    const auto right_voice = *mixer.Play(const_clip, AudioPlayParams{.gain = 1.0F, .pan = 1.0F});
    Check(mixer.MixStereoFloat(float_buf) == 4U, "MixStereoFloat right pan");
    Check(std::fabs(float_buf[0]) < 1e-6F && std::fabs(float_buf[1] - 0.5F) < 1e-4F,
          "hard-right pan puts signal exclusively on right channel");
    Check(mixer.Stop(right_voice).has_value(), "stops right voice");

    // 2. Linear resampling: 22,050 Hz -> 48,000 Hz ramp + looping + zero-allocation proof!
    const auto ramp_clip = *mixer.LoadClip(MakeRampClip(22050U, 22U));
    const auto loop_voice =
        *mixer.Play(ramp_clip, AudioPlayParams{.gain = 1.0F, .pan = 0.0F, .looping = true});
    const auto oneshot_voice =
        *mixer.Play(const_clip, AudioPlayParams{.gain = 0.5F, .pan = 0.0F, .looping = false});
    Check(mixer.ActiveVoiceCount() == 2U, "two voices active before allocation-guarded mix");

    std::array<float, 128U> resampled_float{};
    std::array<std::int16_t, 128U> resampled_pcm16{};

    mixer_alloc_guard::forbidden_hits.store(0U, std::memory_order_relaxed);
    mixer_alloc_guard::forbid_allocations.store(true, std::memory_order_relaxed);
    const std::size_t f_frames = mixer.MixStereoFloat(resampled_float);
    const std::size_t i_frames = mixer.MixStereoPcm16(resampled_pcm16);
    mixer_alloc_guard::forbid_allocations.store(false, std::memory_order_relaxed);

    Check(mixer_alloc_guard::forbidden_hits.load(std::memory_order_relaxed) == 0U,
          "ZERO heap allocations occur inside MixStereoFloat and MixStereoPcm16");
    Check(f_frames == 64U && i_frames == 64U, "both mix paths render exact 64 stereo frames");
    Check(!mixer.IsVoiceActive(oneshot_voice), "non-looping 16-sample clip expires cleanly");
    Check(mixer.IsVoiceActive(loop_voice) && mixer.ActiveVoiceCount() == 1U,
          "looping voice remains active across wraparound");
    Check(resampled_float[2] > resampled_float[0] || resampled_float[4] > resampled_float[0],
          "resampled 22050->48000 ramp produces interpolated progression");
    mixer.StopAll();

    // 3. Hard saturation proof (two voices at +32767 * gain 2.0 -> saturated to +32767, never wraps).
    const auto loud_pos = *mixer.LoadClip(MakeConstantClip(48000U, 8U, 32767));
    const auto loud_neg = *mixer.LoadClip(MakeConstantClip(48000U, 8U, -32768));
    Check(mixer.Play(loud_pos, AudioPlayParams{.gain = 2.0F, .pan = -1.0F}).has_value(),
          "plays loud positive on left");
    Check(mixer.Play(loud_neg, AudioPlayParams{.gain = 2.0F, .pan = 1.0F}).has_value(),
          "plays loud negative on right");
    std::array<std::int16_t, 8U> sat_pcm{};
    Check(mixer.MixStereoPcm16(sat_pcm) == 4U, "renders saturated PCM16 frames");
    Check(sat_pcm[0] == 32767 && sat_pcm[1] == -32768,
          "MixStereoPcm16 hard-saturates to [-32768, 32767] without overflow wrap");

    // 4. Odd-sized and empty buffers return 0 frames safely.
    std::array<float, 3U> odd_float{9.0F, 9.0F, 9.0F};
    std::array<std::int16_t, 3U> odd_pcm{9, 9, 9};
    Check(mixer.MixStereoFloat(odd_float) == 0U && odd_float[0] == 9.0F,
          "odd float buffer is rejected without writing");
    Check(mixer.MixStereoPcm16(odd_pcm) == 0U && odd_pcm[0] == 9,
          "odd pcm16 buffer is rejected without writing");
    Check(mixer.MixStereoFloat({}) == 0U && mixer.MixStereoPcm16({}) == 0U,
          "empty output buffers return 0 safely");
}

void TestMoveSemantics()
{
    AudioMixerConfig cfg{};
    cfg.max_clips = 4U;
    cfg.max_voices = 4U;
    cfg.max_total_samples = 1000U;

    AudioMixer src = *AudioMixer::Create(cfg);
    const auto clip = *src.LoadClip(MakeConstantClip(48000U, 64U, 16384));
    const auto voice = *src.Play(clip, AudioPlayParams{.gain = 0.75F, .pan = 0.0F, .looping = true});
    Check(src.SetMasterGain(0.5F).has_value(), "sets source master gain");

    // Move-construct
    AudioMixer moved_ctor(std::move(src));
    Check(src.LoadedClipCount() == 0U && src.TotalLoadedSamples() == 0U &&
              src.ActiveVoiceCount() == 0U && !src.HasClip(clip) && !src.IsVoiceActive(voice),
          "moved-from AudioMixer after move-construction resets all counters and invalidates handles");
    Check(moved_ctor.LoadedClipCount() == 1U && moved_ctor.TotalLoadedSamples() == 64U &&
              moved_ctor.ActiveVoiceCount() == 1U && moved_ctor.HasClip(clip) &&
              moved_ctor.IsVoiceActive(voice) && std::fabs(moved_ctor.MasterGain() - 0.5F) < 1e-6F,
          "move-constructed AudioMixer preserves clips, voices, handles, and master gain");

    // Move-assign
    AudioMixer moved_assign = *AudioMixer::Create(cfg);
    moved_assign = std::move(moved_ctor);
    Check(moved_ctor.LoadedClipCount() == 0U && moved_ctor.TotalLoadedSamples() == 0U &&
              moved_ctor.ActiveVoiceCount() == 0U && !moved_ctor.HasClip(clip) &&
              !moved_ctor.IsVoiceActive(voice),
          "moved-from AudioMixer after move-assignment resets all counters");
    Check(moved_assign.LoadedClipCount() == 1U && moved_assign.TotalLoadedSamples() == 64U &&
              moved_assign.ActiveVoiceCount() == 1U && moved_assign.HasClip(clip) &&
              moved_assign.IsVoiceActive(voice),
          "move-assigned AudioMixer preserves active state");

    std::array<float, 8U> out{};
    Check(moved_assign.MixStereoFloat(out) == 4U && std::fabs(out[0]) > 0.1F,
          "moved AudioMixer continues mixing live voices");
}
} // namespace

int main()
{
    TestConfigValidation();
    TestClipBankBudgetsAndStaleHandles();
    TestVoiceControlsNanRejectionAndPoolExhaustion();
    TestResamplingPanSaturationAndZeroAllocationMix();
    TestMoveSemantics();

    if (g_failures == 0)
    {
        std::cout << "omega_audio_mixer_tests: all checks passed\n";
        return 0;
    }
    std::cerr << "omega_audio_mixer_tests: " << g_failures << " failure(s)\n";
    return 1;
}
