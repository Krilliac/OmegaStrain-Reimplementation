#include "omega/runtime/audio_mix_stream.h"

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
#include <thread>
#include <vector>

namespace
{
std::atomic<bool> g_forbid_allocations{false};
std::atomic<std::uint64_t> g_forbidden_allocations{0U};
} // namespace

void* operator new(const std::size_t size)
{
    if (g_forbid_allocations.load(std::memory_order_relaxed))
    {
        g_forbidden_allocations.fetch_add(1U, std::memory_order_relaxed);
    }
    void* ptr = std::malloc(size == 0U ? 1U : size);
    if (!ptr)
    {
        throw std::bad_alloc();
    }
    return ptr;
}

void operator delete(void* ptr) noexcept
{
    std::free(ptr);
}

void operator delete(void* ptr, std::size_t) noexcept
{
    std::free(ptr);
}

namespace
{
using omega::asset::MonoPcm16IR;
using omega::runtime::AudioClipHandle;
using omega::runtime::AudioMixCommand;
using omega::runtime::AudioMixCommandKind;
using omega::runtime::AudioMixCommandQueue;
using omega::runtime::AudioMixerConfig;
using omega::runtime::AudioMixStream;
using omega::runtime::AudioPlayParams;
using omega::runtime::AudioVoiceHandle;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

MonoPcm16IR MakeConstantClip(const std::uint32_t sample_rate_hz, const std::size_t sample_count,
                             const std::int16_t value)
{
    MonoPcm16IR clip;
    clip.sample_rate_hz = sample_rate_hz;
    clip.samples.assign(sample_count, value);
    return clip;
}

void TestQueueCapacityAndValidation()
{
    AudioMixCommandQueue queue;
    Check(queue.EmptyApprox(), "new queue starts empty");

    // Reject invalid enum, NaN/Inf floats, and null handles.
    AudioMixCommand bad_kind{};
    bad_kind.kind = static_cast<AudioMixCommandKind>(99U);
    Check(!queue.TryPush(bad_kind), "out-of-range AudioMixCommandKind rejected");

    AudioMixCommand bad_nan{};
    bad_nan.kind = AudioMixCommandKind::SetMasterGain;
    bad_nan.scalar_value = std::numeric_limits<float>::quiet_NaN();
    Check(!queue.TryPush(bad_nan), "NaN SetMasterGain rejected");

    AudioMixCommand null_clip{};
    null_clip.kind = AudioMixCommandKind::PlayClip;
    Check(!queue.TryPush(null_clip), "PlayClip with null clip handle rejected");

    AudioMixCommand null_voice{};
    null_voice.kind = AudioMixCommandKind::StopVoice;
    Check(!queue.TryPush(null_voice), "StopVoice with null voice handle rejected");

    // Fill to exact capacity (256), confirm 257th push returns false, then drain FIFO.
    for (std::size_t i = 0U; i < AudioMixCommandQueue::kCapacity; ++i)
    {
        const AudioMixCommand cmd{
            .kind = AudioMixCommandKind::SetMasterGain,
            .scalar_value = static_cast<float>(i) / 256.0F,
        };
        Check(queue.TryPush(cmd), "push within kCapacity succeeds");
    }
    Check(queue.SizeApprox() == AudioMixCommandQueue::kCapacity,
          "queue reports exact kCapacity when full");
    Check(!queue.TryPush(AudioMixCommand{.kind = AudioMixCommandKind::StopAll}),
          "push into full queue returns false");

    for (std::size_t i = 0U; i < AudioMixCommandQueue::kCapacity; ++i)
    {
        AudioMixCommand out{};
        Check(queue.TryPop(out), "FIFO pop succeeds");
        Check(out.kind == AudioMixCommandKind::SetMasterGain &&
                  std::fabs(out.scalar_value - (static_cast<float>(i) / 256.0F)) < 1e-6F,
              "FIFO order preserved");
    }
    AudioMixCommand empty_out{};
    Check(!queue.TryPop(empty_out), "pop from empty queue returns false");
}

void TestStreamCommandsAndZeroAllocationMix()
{
    auto created = AudioMixStream::Create(AudioMixerConfig{
        .output_sample_rate_hz = 48000U,
        .max_clips = 8U,
        .max_voices = 8U,
        .max_total_samples = 100'000U,
    });
    Check(created.has_value(), "AudioMixStream::Create succeeds");
    if (!created)
        return;
    AudioMixStream& stream = **created;

    auto clip = stream.LoadClip(MakeConstantClip(48000U, 4096U, 16000));
    Check(clip.has_value(), "LoadClip succeeds");
    if (!clip)
        return;

    std::array<float, 128> float_buf{};
    std::array<std::int16_t, 128> pcm16_buf{};

    // Trap ALL heap allocations across enqueue + ProcessAndMixStereoFloat + Pcm16.
    g_forbidden_allocations.store(0U, std::memory_order_relaxed);
    g_forbid_allocations.store(true, std::memory_order_relaxed);

    Check(stream.TryEnqueuePlay(*clip, AudioPlayParams{.gain = 1.0F, .pan = 0.0F, .looping = true}),
          "TryEnqueuePlay succeeds");
    const std::size_t f_frames = stream.ProcessAndMixStereoFloat(float_buf);
    Check(f_frames == 64U, "ProcessAndMixStereoFloat renders 64 stereo frames");
    Check(stream.ActiveVoiceCount() == 1U, "voice is active after PlayClip");
    Check(float_buf[0] > 0.2F && float_buf[1] > 0.2F, "center-panned stereo signal is non-zero");

    const AudioVoiceHandle voice = stream.LastPlayedVoice();
    Check(!voice.IsNull(), "LastPlayedVoice records valid handle");

    // Pan hard right + lower gain + master gain adjustment -> render PCM16.
    Check(stream.TryEnqueueSetVoicePan(voice, 1.0F), "TryEnqueueSetVoicePan succeeds");
    Check(stream.TryEnqueueSetVoiceGain(voice, 0.5F), "TryEnqueueSetVoiceGain succeeds");
    Check(stream.TryEnqueueSetMasterGain(0.5F), "TryEnqueueSetMasterGain succeeds");
    const std::size_t p_frames = stream.ProcessAndMixStereoPcm16(pcm16_buf);
    Check(p_frames == 64U, "ProcessAndMixStereoPcm16 renders 64 stereo frames");
    Check(pcm16_buf[0] == 0 && pcm16_buf[1] > 0, "hard-right pan silences left channel");

    // StopVoice -> silence.
    Check(stream.TryEnqueueStopVoice(voice), "TryEnqueueStopVoice succeeds");
    (void)stream.ProcessAndMixStereoFloat(float_buf);
    Check(stream.ActiveVoiceCount() == 0U && float_buf[0] == 0.0F && float_buf[1] == 0.0F,
          "StopVoice silences stream");

    // Play again then StopAll -> silence.
    Check(stream.TryEnqueuePlay(*clip, AudioPlayParams{.looping = true}), "second play queued");
    (void)stream.ProcessAndMixStereoFloat(float_buf);
    Check(stream.ActiveVoiceCount() == 1U, "second voice active");
    Check(stream.TryEnqueueStopAll(), "StopAll queued");
    (void)stream.ProcessAndMixStereoFloat(float_buf);
    Check(stream.ActiveVoiceCount() == 0U, "StopAll clears active voices");

    g_forbid_allocations.store(false, std::memory_order_relaxed);
    Check(g_forbidden_allocations.load(std::memory_order_relaxed) == 0U,
          "ZERO heap allocations during enqueue and ProcessAndMixStereo*");
}

void TestConcurrentProducerConsumerStress()
{
    auto created = AudioMixStream::Create(AudioMixerConfig{
        .output_sample_rate_hz = 48000U,
        .max_clips = 4U,
        .max_voices = 16U,
        .max_total_samples = 64'000U,
    });
    Check(created.has_value(), "create stress stream");
    if (!created)
        return;
    AudioMixStream& stream = **created;

    auto clip = stream.LoadClip(MakeConstantClip(48000U, 256U, 8000));
    Check(clip.has_value(), "load stress clip");
    if (!clip)
        return;

    constexpr std::uint64_t kTotalCommands = 20'000U;
    std::atomic<bool> producer_done{false};
    std::atomic<std::uint64_t> pushed_ok{0U};
    std::atomic<std::uint64_t> non_finite_samples{0U};
    std::atomic<std::uint64_t> size_approx_overflows{0U};

    std::thread consumer([&]() {
        std::array<float, 128> mix_buf{};
        while (!producer_done.load(std::memory_order_acquire) ||
               stream.Stats().queued_commands > 0U)
        {
            const std::size_t approx = stream.Stats().queued_commands;
            if (approx > AudioMixCommandQueue::kCapacity)
            {
                size_approx_overflows.fetch_add(1U, std::memory_order_relaxed);
            }
            const std::size_t frames = stream.ProcessAndMixStereoFloat(mix_buf);
            for (std::size_t i = 0U; i < frames * 2U; ++i)
            {
                if (!std::isfinite(mix_buf[i]))
                {
                    non_finite_samples.fetch_add(1U, std::memory_order_relaxed);
                }
            }
        }
        // Final drain pass after producer finishes.
        (void)stream.ProcessAndMixStereoFloat(mix_buf);
    });

    std::thread producer([&]() {
        for (std::uint64_t i = 0U; i < kTotalCommands; ++i)
        {
            if (stream.Stats().queued_commands > AudioMixCommandQueue::kCapacity)
            {
                size_approx_overflows.fetch_add(1U, std::memory_order_relaxed);
            }
            bool pushed = false;
            if ((i % 16U) == 0U)
            {
                pushed = stream.TryEnqueueStopAll();
            }
            else if ((i % 4U) == 0U)
            {
                pushed = stream.TryEnqueuePlay(
                    *clip, AudioPlayParams{.gain = 0.5F, .pan = 0.0F, .looping = false});
            }
            else
            {
                const float gain = 0.25F + 0.5F * static_cast<float>(i % 3U);
                pushed = stream.TryEnqueueSetMasterGain(gain);
            }
            if (pushed)
            {
                pushed_ok.fetch_add(1U, std::memory_order_relaxed);
            }
        }
        producer_done.store(true, std::memory_order_release);
    });

    producer.join();
    consumer.join();

    const auto stats = stream.Stats();
    Check(size_approx_overflows.load(std::memory_order_relaxed) == 0U,
          "SizeApprox never underflowed above kCapacity under concurrent producer/consumer traffic");
    Check(non_finite_samples.load(std::memory_order_relaxed) == 0U,
          "zero non-finite output samples under concurrent SPSC stress");
    Check(stats.queued_commands == 0U, "consumer drained all queued commands");
    Check(stats.commands_processed + stats.commands_rejected ==
              pushed_ok.load(std::memory_order_relaxed),
          "every accepted SPSC push was accounted for exactly once on consumer");
    Check(pushed_ok.load(std::memory_order_relaxed) + stats.commands_dropped == kTotalCommands,
          "accepted + dropped equals total attempted commands");
}
} // namespace

int main()
{
    TestQueueCapacityAndValidation();
    TestStreamCommandsAndZeroAllocationMix();
    TestConcurrentProducerConsumerStress();
    if (g_failures != 0)
    {
        std::cerr << g_failures << " audio_mix_stream failure(s)\n";
        return 1;
    }
    std::cout << "omega_audio_mix_stream_tests: all checks passed\n";
    return 0;
}
