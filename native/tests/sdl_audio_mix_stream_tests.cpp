#include "omega/asset/audio_ir.h"
#include "omega/runtime/audio_mix_stream.h"
#include "sdl_audio_service.h"
#include "sdl_platform_service.h"

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <numbers>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace
{
int failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

[[nodiscard]] omega::asset::MonoPcm16IR MakeSineClip(
    const std::uint32_t sample_rate_hz,
    const double frequency_hz,
    const std::size_t sample_count)
{
    omega::asset::MonoPcm16IR clip{};
    clip.sample_rate_hz = sample_rate_hz;
    clip.samples.resize(sample_count);
    for (std::size_t i = 0U; i < sample_count; ++i)
    {
        const double t = static_cast<double>(i) / static_cast<double>(sample_rate_hz);
        const double value = std::sin(2.0 * std::numbers::pi * frequency_hz * t);
        clip.samples[i] = static_cast<std::int16_t>(value * 24'000.0);
    }
    return clip;
}

template <typename Predicate>
omega::app::AudioServiceSnapshot WaitForCondition(
    omega::app::SdlAudioService& audio,
    Predicate predicate)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{3};
    omega::app::AudioServiceSnapshot snapshot{};
    do
    {
        snapshot = audio.Snapshot();
        if (predicate(snapshot))
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    } while (std::chrono::steady_clock::now() < deadline);
    return snapshot;
}
} // namespace

int main()
{
    auto platform = omega::app::SdlPlatformService::Create();
    Check(platform.has_value(), "SDL platform service initializes");
    if (!platform)
    {
        std::cerr << platform.error() << '\n';
        return 1;
    }

    auto created_audio = omega::app::SdlAudioService::Create(*platform);
    Check(created_audio.has_value(), "SdlAudioService opens with dummy audio driver");
    if (!created_audio)
    {
        std::cerr << created_audio.error() << '\n';
        return 1;
    }

    omega::app::SdlAudioService audio = std::move(*created_audio);
    Check(audio.driver_name() == "dummy", "CTest runs under SDL dummy audio driver");

    // 1. Initial idle state: detached, zero callbacks, zero frames pulled.
    {
        const auto snap = audio.Snapshot();
        Check(!snap.realtime_mix_attached &&
                  snap.callback_count == 0U &&
                  snap.realtime_mix_frames_pulled == 0U &&
                  snap.realtime_mix_non_silent_callbacks == 0U &&
                  snap.callback_failures == 0U,
              "audio service starts paused with no attached realtime mix stream");
    }

    // 2. Reject null stream and mismatched sample rate.
    Check(!audio.AttachRealtimeMixStream(nullptr),
          "AttachRealtimeMixStream rejects null pointer");

    auto wrong_rate = omega::runtime::AudioMixStream::Create(
        omega::runtime::AudioMixerConfig{.output_sample_rate_hz = 22'050U});
    Check(wrong_rate.has_value(), "22050 Hz AudioMixStream creates cleanly");
    if (wrong_rate)
    {
        Check(!audio.AttachRealtimeMixStream(wrong_rate->get()),
              "AttachRealtimeMixStream rejects sample rate mismatch (!= 48000 Hz)");
        Check(!audio.Snapshot().realtime_mix_attached,
              "rejected attach leaves realtime_mix_attached false");
    }

    // 3. Create 48 kHz AudioMixStream and load a synthetic 440 Hz tone clip.
    auto mix_stream_res = omega::runtime::AudioMixStream::Create(
        omega::runtime::AudioMixerConfig{
            .output_sample_rate_hz =
                static_cast<std::uint32_t>(omega::app::SdlAudioService::kSampleRate),
        });
    Check(mix_stream_res.has_value(), "48 kHz AudioMixStream creates cleanly");
    if (!mix_stream_res)
        return 1;
    auto mix_stream = std::move(*mix_stream_res);

    auto clip_res = mix_stream->LoadClip(MakeSineClip(48'000U, 440.0, 24'000U));
    Check(clip_res.has_value(), "synthetic 440 Hz mono PCM16 clip loads cleanly");
    if (!clip_res)
        return 1;

    // 4. Wrong thread cannot attach or detach.
    {
        bool wrong_attach = true;
        bool wrong_detach = true;
        std::thread worker([&]()
        {
            wrong_attach = audio.AttachRealtimeMixStream(mix_stream.get());
            wrong_detach = audio.DetachRealtimeMixStream();
        });
        worker.join();
        Check(!wrong_attach && !wrong_detach,
              "AttachRealtimeMixStream and DetachRealtimeMixStream reject wrong thread");
    }

    // 5. Attach stream, enqueue clip play, and verify real SDL callback drains
    //    commands and mixes bounded non-silent stereo float samples.
    Check(audio.AttachRealtimeMixStream(mix_stream.get()),
          "AttachRealtimeMixStream succeeds for 48 kHz stream");
    Check(audio.Snapshot().realtime_mix_attached,
          "Snapshot reports realtime_mix_attached == true");

    Check(mix_stream->TryEnqueuePlay(
              *clip_res,
              omega::runtime::AudioPlayParams{.gain = 0.75F, .pan = 0.0F, .looping = true}),
          "TryEnqueuePlay enqueues clip lock-free");

    const auto live_snap = WaitForCondition(
        audio,
        [&mix_stream](const omega::app::AudioServiceSnapshot& s)
        {
            return s.realtime_mix_non_silent_callbacks >= 2U &&
                   s.realtime_mix_frames_pulled >= 1'024U &&
                   mix_stream->Stats().commands_processed >= 1U;
        });
    const auto stream_stats = mix_stream->Stats();
    Check(stream_stats.commands_processed >= 1U && stream_stats.commands_rejected == 0U,
          "SDL audio callback drained SPSC PlayClip command cleanly");
    Check(live_snap.realtime_mix_frames_pulled >= 1'024U &&
              live_snap.realtime_mix_non_silent_callbacks >= 2U &&
              live_snap.realtime_mix_non_silent_callbacks <= live_snap.callback_count,
          "SDL audio callback pulled non-silent mixed stereo frames counted once per callback");
    Check(live_snap.realtime_mix_last_peak_abs > 0.1F &&
              live_snap.realtime_mix_last_peak_abs <= 1.0F,
          "mixed audio peak amplitude is non-silent and strictly bounded in (0.1, 1.0]");
    Check(live_snap.callback_failures == 0U &&
              live_snap.opening_movie_underrun_frames == 0U &&
              live_snap.opening_movie_timeline_frames == 0U,
          "realtime mix stream causes zero callback failures and zero opening-movie pollution");

    // 6. Enqueue StopAll live and confirm callback drains it to 0 active voices.
    Check(mix_stream->TryEnqueueStopAll(), "TryEnqueueStopAll enqueues lock-free");
    (void)WaitForCondition(
        audio,
        [&mix_stream](const omega::app::AudioServiceSnapshot&)
        {
            return mix_stream->Stats().commands_processed >= 2U &&
                   mix_stream->ActiveVoiceCount() == 0U;
        });
    Check(mix_stream->Stats().commands_processed >= 2U &&
              mix_stream->ActiveVoiceCount() == 0U,
          "StopAll command drained by callback and silenced active voice");

    // 6b. Coexistence with opening-movie PCM queue + synchronized discard keeps
    //     realtime mix stream attached and running with zero failures.
    {
        std::vector<std::int16_t> movie_pcm(512U, std::int16_t{12'000});
        Check(audio.QueueOpeningMoviePcm16(movie_pcm, true),
              "opening-movie PCM queues cleanly alongside attached realtime mix stream");
        const auto coexist_snap = WaitForCondition(
            audio,
            [](const omega::app::AudioServiceSnapshot& s)
            { return s.opening_movie_frames_consumed >= 256U; });
        Check(coexist_snap.opening_movie_frames_consumed >= 256U &&
                  coexist_snap.realtime_mix_attached &&
                  coexist_snap.callback_failures == 0U,
              "opening-movie audio drains cleanly alongside realtime mix stream");
        Check(audio.DiscardOpeningMovieAudio(),
              "DiscardOpeningMovieAudio succeeds while realtime mix stream is attached");
        Check(audio.Snapshot().realtime_mix_attached,
              "DiscardOpeningMovieAudio preserves attached realtime mix stream");
    }

    // 7. Detach cleanly, destroy AudioMixStream immediately, and verify zero
    //    dangling pointer access and zero further frames pulled.
    Check(audio.DetachRealtimeMixStream(), "DetachRealtimeMixStream succeeds");
    Check(!audio.Snapshot().realtime_mix_attached,
          "Snapshot reports realtime_mix_attached == false after detach");
    const std::uint64_t frames_after_detach = audio.Snapshot().realtime_mix_frames_pulled;
    const std::uint64_t callbacks_after_detach = audio.Snapshot().callback_count;
    mix_stream.reset();

    std::this_thread::sleep_for(std::chrono::milliseconds{40});
    const auto post_detach = audio.Snapshot();
    Check(post_detach.realtime_mix_frames_pulled == frames_after_detach &&
              post_detach.callback_count == callbacks_after_detach &&
              post_detach.callback_failures == 0U,
          "pause-before-clear detach stops callbacks immediately with zero dangling access");

    // 8. Idempotent detach + live swap between two streams + moved-from rejection.
    Check(audio.DetachRealtimeMixStream(), "repeated DetachRealtimeMixStream is idempotent");

    auto stream2_res = omega::runtime::AudioMixStream::Create(
        omega::runtime::AudioMixerConfig{.output_sample_rate_hz = 48'000U});
    auto stream3_res = omega::runtime::AudioMixStream::Create(
        omega::runtime::AudioMixerConfig{.output_sample_rate_hz = 48'000U});
    Check(stream2_res.has_value() && stream3_res.has_value(),
          "replacement AudioMixStream instances create cleanly");
    if (stream2_res && stream3_res)
    {
        Check(audio.AttachRealtimeMixStream(stream2_res->get()),
              "re-attaching a fresh AudioMixStream succeeds");
        Check(audio.AttachRealtimeMixStream(stream3_res->get()),
              "swapping to a third AudioMixStream atomically succeeds");
        stream2_res->reset();
        std::this_thread::sleep_for(std::chrono::milliseconds{20});
        Check(audio.Snapshot().callback_failures == 0U &&
                  audio.Snapshot().realtime_mix_attached,
              "destroying replaced stream immediately after atomic swap is safe");
        Check(audio.DetachRealtimeMixStream(),
              "detaching third AudioMixStream succeeds");
    }

    omega::app::SdlAudioService moved = std::move(audio);
    Check(!audio.AttachRealtimeMixStream(stream3_res ? stream3_res->get() : nullptr) &&
              !audio.DetachRealtimeMixStream(),
          "moved-from SdlAudioService rejects attach and detach");

    if (failures == 0)
        std::cout << "omega_sdl_audio_mix_stream_tests: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
