#include "omega/runtime/frame_time_tracker.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <string>

namespace omega::runtime
{
namespace
{
constexpr std::uint64_t kMaxAcceptableFrameNanoseconds = 10'000'000'000ULL;
constexpr double kNanosecondsPerMillisecond = 1'000'000.0;

[[nodiscard]] double SanitizeTargetBudgetMilliseconds(const double target_budget_ms) noexcept
{
    if (!std::isfinite(target_budget_ms) || target_budget_ms <= 0.0)
        return kDefaultFrameBudgetMilliseconds;
    if (target_budget_ms > kMaxAcceptableFrameMilliseconds)
        return kMaxAcceptableFrameMilliseconds;
    return target_budget_ms;
}

[[nodiscard]] std::size_t NearestRankIndex(
    const std::size_t sample_count, const std::size_t percentile) noexcept
{
    if (sample_count <= 1U)
        return 0U;
    const std::size_t rank = (sample_count * percentile + 99U) / 100U;
    if (rank <= 1U)
        return 0U;
    if (rank >= sample_count)
        return sample_count - 1U;
    return rank - 1U;
}

void SaturatingIncrement(std::uint64_t& counter) noexcept
{
    if (counter < std::numeric_limits<std::uint64_t>::max())
        ++counter;
}
} // namespace

FrameTimeTracker::FrameTimeTracker(const double target_budget_ms) noexcept
    : target_budget_ms_(SanitizeTargetBudgetMilliseconds(target_budget_ms))
{
}

bool FrameTimeTracker::RecordFrameMilliseconds(const double frame_ms) noexcept
{
    if (!std::isfinite(frame_ms) || frame_ms <= 0.0 ||
        frame_ms > kMaxAcceptableFrameMilliseconds)
    {
        return false;
    }

    samples_[write_index_] = frame_ms;
    write_index_ = (write_index_ + 1U) % kFrameTimeTrackerCapacity;
    if (sample_count_ < kFrameTimeTrackerCapacity)
        ++sample_count_;

    last_ms_ = frame_ms;
    SaturatingIncrement(total_frames_recorded_);
    if (frame_ms > target_budget_ms_)
        SaturatingIncrement(over_budget_frames_);
    return true;
}

bool FrameTimeTracker::RecordFrameNanoseconds(const std::uint64_t frame_ns) noexcept
{
    if (frame_ns == 0U || frame_ns > kMaxAcceptableFrameNanoseconds)
        return false;
    return RecordFrameMilliseconds(static_cast<double>(frame_ns) / kNanosecondsPerMillisecond);
}

void FrameTimeTracker::Reset() noexcept
{
    samples_.fill(0.0);
    write_index_ = 0U;
    sample_count_ = 0U;
    total_frames_recorded_ = 0U;
    over_budget_frames_ = 0U;
    last_ms_ = 0.0;
}

FrameTimeSnapshot FrameTimeTracker::Snapshot() const noexcept
{
    FrameTimeSnapshot snapshot{};
    snapshot.target_budget_ms = target_budget_ms_;
    if (sample_count_ == 0U)
        return snapshot;

    std::array<double, kFrameTimeTrackerCapacity> sorted{};
    std::copy_n(samples_.data(), sample_count_, sorted.data());
    std::sort(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(sample_count_));

    double sum_ms = 0.0;
    for (std::size_t index = 0U; index < sample_count_; ++index)
        sum_ms += sorted[index];

    snapshot.sample_count = sample_count_;
    snapshot.total_frames_recorded = total_frames_recorded_;
    snapshot.over_budget_frames = over_budget_frames_;
    snapshot.last_ms = last_ms_;
    snapshot.min_ms = sorted[0U];
    snapshot.max_ms = sorted[sample_count_ - 1U];
    snapshot.avg_ms = sum_ms / static_cast<double>(sample_count_);
    snapshot.p95_ms = sorted[NearestRankIndex(sample_count_, 95U)];
    snapshot.p99_ms = sorted[NearestRankIndex(sample_count_, 99U)];

    if (snapshot.avg_ms > 0.0)
    {
        const double raw_fps = 1000.0 / snapshot.avg_ms;
        snapshot.fps_avg = std::isfinite(raw_fps) ? raw_fps : 0.0;
    }
    return snapshot;
}

std::string FrameTimeTracker::FormatHudSummary() const
{
    const FrameTimeSnapshot snapshot = Snapshot();
    if (snapshot.sample_count == 0U)
        return "FT --.-MS";

    return std::format("FT {:.1f}MS AVG {:.1f} P99 {:.1f} {:.0f}FPS",
        snapshot.last_ms, snapshot.avg_ms, snapshot.p99_ms, snapshot.fps_avg);
}
} // namespace omega::runtime
