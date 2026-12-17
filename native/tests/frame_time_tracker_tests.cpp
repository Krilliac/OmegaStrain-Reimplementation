#include "omega/runtime/frame_time_tracker.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace
{
using omega::runtime::FrameTimeSnapshot;
using omega::runtime::FrameTimeTracker;
using omega::runtime::kDefaultFrameBudgetMilliseconds;
using omega::runtime::kFrameTimeTrackerCapacity;
using omega::runtime::kMaxAcceptableFrameMilliseconds;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] bool NearlyEqual(
    const double left, const double right, const double tolerance = 1e-9) noexcept
{
    return std::abs(left - right) <= tolerance;
}

void TestEmptyAndConstructorBounds()
{
    static_assert(kFrameTimeTrackerCapacity == 120U);
    static_assert(std::is_trivially_copyable_v<FrameTimeSnapshot>);
    static_assert(std::is_standard_layout_v<FrameTimeSnapshot>);
    static_assert(std::is_trivially_copyable_v<FrameTimeTracker>);
    static_assert(noexcept(std::declval<FrameTimeTracker&>().RecordFrameMilliseconds(16.0)));
    static_assert(noexcept(std::declval<FrameTimeTracker&>().RecordFrameNanoseconds(16'000'000ULL)));
    static_assert(noexcept(std::declval<FrameTimeTracker&>().Reset()));
    static_assert(noexcept(std::declval<const FrameTimeTracker&>().Snapshot()));

    const FrameTimeTracker empty;
    const FrameTimeSnapshot snap = empty.Snapshot();
    Check(snap.sample_count == 0U && snap.total_frames_recorded == 0U &&
              snap.over_budget_frames == 0U &&
              NearlyEqual(snap.target_budget_ms, kDefaultFrameBudgetMilliseconds) &&
              snap.last_ms == 0.0 && snap.min_ms == 0.0 && snap.avg_ms == 0.0 &&
              snap.p95_ms == 0.0 && snap.p99_ms == 0.0 && snap.max_ms == 0.0 &&
              snap.fps_avg == 0.0,
        "empty tracker snapshot has zeroed metrics and default 60 Hz budget");
    Check(empty.FormatHudSummary() == "FT --.-MS",
        "empty tracker formats placeholder HUD summary");

    // Non-finite or non-positive budgets fall back to default; oversized budgets clamp.
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    Check(NearlyEqual(FrameTimeTracker(0.0).Snapshot().target_budget_ms,
              kDefaultFrameBudgetMilliseconds),
        "zero target budget defaults to 60 Hz budget");
    Check(NearlyEqual(FrameTimeTracker(-16.0).Snapshot().target_budget_ms,
              kDefaultFrameBudgetMilliseconds),
        "negative target budget defaults to 60 Hz budget");
    Check(NearlyEqual(FrameTimeTracker(nan).Snapshot().target_budget_ms,
              kDefaultFrameBudgetMilliseconds),
        "NaN target budget defaults to 60 Hz budget");
    Check(NearlyEqual(FrameTimeTracker(inf).Snapshot().target_budget_ms,
              kDefaultFrameBudgetMilliseconds),
        "+Inf target budget defaults to 60 Hz budget");
    Check(NearlyEqual(FrameTimeTracker(-inf).Snapshot().target_budget_ms,
              kDefaultFrameBudgetMilliseconds),
        "-Inf target budget defaults to 60 Hz budget");
    Check(NearlyEqual(FrameTimeTracker(kMaxAcceptableFrameMilliseconds + 500.0)
                          .Snapshot()
                          .target_budget_ms,
              kMaxAcceptableFrameMilliseconds),
        "oversized target budget clamps to kMaxAcceptableFrameMilliseconds");
    Check(NearlyEqual(FrameTimeTracker(8.0).Snapshot().target_budget_ms, 8.0),
        "valid custom target budget is preserved");
}

void TestInvalidInputsRejectedWithoutMutation()
{
    FrameTimeTracker tracker(16.0);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();

    Check(!tracker.RecordFrameMilliseconds(0.0), "zero ms sample is rejected");
    Check(!tracker.RecordFrameMilliseconds(-0.0), "negative zero ms sample is rejected");
    Check(!tracker.RecordFrameMilliseconds(-1.5), "negative ms sample is rejected");
    Check(!tracker.RecordFrameMilliseconds(nan), "NaN ms sample is rejected");
    Check(!tracker.RecordFrameMilliseconds(inf), "+Inf ms sample is rejected");
    Check(!tracker.RecordFrameMilliseconds(-inf), "-Inf ms sample is rejected");
    Check(!tracker.RecordFrameMilliseconds(kMaxAcceptableFrameMilliseconds + 0.001),
        "ms sample above 10s ceiling is rejected");
    Check(!tracker.RecordFrameNanoseconds(0ULL), "zero ns sample is rejected");
    Check(!tracker.RecordFrameNanoseconds(10'000'000'001ULL),
        "ns sample 1 ns above 10s ceiling is rejected");
    Check(!tracker.RecordFrameNanoseconds(std::numeric_limits<std::uint64_t>::max()),
        "UINT64_MAX ns sample is rejected");

    const FrameTimeSnapshot still_empty = tracker.Snapshot();
    Check(still_empty.sample_count == 0U && still_empty.total_frames_recorded == 0U &&
              still_empty.over_budget_frames == 0U && still_empty.last_ms == 0.0,
        "rejected samples do not mutate an empty tracker");

    // Record one valid sample via nanoseconds, then verify rejected samples preserve it.
    Check(tracker.RecordFrameNanoseconds(16'000'000ULL),
        "valid 16 ms nanosecond sample is accepted");
    Check(!tracker.RecordFrameMilliseconds(0.0), "zero rejected after valid sample");
    Check(!tracker.RecordFrameMilliseconds(-10.0), "negative rejected after valid sample");
    Check(!tracker.RecordFrameMilliseconds(nan), "NaN rejected after valid sample");
    Check(!tracker.RecordFrameMilliseconds(kMaxAcceptableFrameMilliseconds + 1.0),
        "above-ceiling rejected after valid sample");

    const FrameTimeSnapshot single = tracker.Snapshot();
    Check(single.sample_count == 1U && single.total_frames_recorded == 1U &&
              single.over_budget_frames == 0U && NearlyEqual(single.last_ms, 16.0) &&
              NearlyEqual(single.min_ms, 16.0) && NearlyEqual(single.avg_ms, 16.0) &&
              NearlyEqual(single.p95_ms, 16.0) && NearlyEqual(single.p99_ms, 16.0) &&
              NearlyEqual(single.max_ms, 16.0) && NearlyEqual(single.fps_avg, 62.5),
        "single-sample snapshot is exact and untouched by later rejected inputs");

    // Exact upper boundary (10000 ms / 10,000,000,000 ns) is accepted.
    Check(tracker.RecordFrameMilliseconds(kMaxAcceptableFrameMilliseconds),
        "exact 10s ms ceiling is accepted");
    Check(tracker.RecordFrameNanoseconds(10'000'000'000ULL),
        "exact 10s ns ceiling is accepted");
    Check(tracker.Snapshot().total_frames_recorded == 3U &&
              tracker.Snapshot().over_budget_frames == 2U,
        "boundary samples increment recorded and over-budget counters");
}

void TestExactMetricsAndPercentiles()
{
    FrameTimeTracker tracker(50.0);

    // Insert 1.0 .. 100.0 in scrambled order (evens ascending, then odds descending) so sorting
    // and last_ms tracking are genuinely exercised.
    for (int value = 2; value <= 100; value += 2)
    {
        Check(tracker.RecordFrameMilliseconds(static_cast<double>(value)),
            "even sample recorded");
    }
    for (int value = 99; value >= 1; value -= 2)
    {
        Check(tracker.RecordFrameMilliseconds(static_cast<double>(value)),
            "odd sample recorded");
    }

    const FrameTimeSnapshot snap = tracker.Snapshot();
    Check(snap.sample_count == 100U, "100 samples fit inside 120-sample capacity");
    Check(snap.total_frames_recorded == 100U, "total_frames_recorded tracks all 100 samples");
    Check(snap.over_budget_frames == 50U,
        "exact budget value (50.0) is not over budget; 51..100 are over budget");
    Check(NearlyEqual(snap.last_ms, 1.0), "last_ms reflects most recent sample");
    Check(NearlyEqual(snap.min_ms, 1.0), "min_ms is exact");
    Check(NearlyEqual(snap.avg_ms, 50.5), "avg_ms is exact");
    Check(NearlyEqual(snap.p95_ms, 95.0), "nearest-rank p95 over 1..100 is 95.0");
    Check(NearlyEqual(snap.p99_ms, 99.0), "nearest-rank p99 over 1..100 is 99.0");
    Check(NearlyEqual(snap.max_ms, 100.0), "max_ms is exact");
    Check(NearlyEqual(snap.fps_avg, 1000.0 / 50.5), "fps_avg equals 1000 / avg_ms");
}

void TestRingWraparoundAndReset()
{
    FrameTimeTracker tracker(100.0);

    // Record 250 samples: 1.0 .. 250.0 ms. Only the latest 120 samples (131.0 .. 250.0) remain
    // in the rolling window while cumulative counters track all 250 frames.
    for (std::size_t frame = 1U; frame <= 250U; ++frame)
    {
        Check(tracker.RecordFrameMilliseconds(static_cast<double>(frame)),
            "wraparound sample recorded");
    }

    const FrameTimeSnapshot wrapped = tracker.Snapshot();
    Check(wrapped.sample_count == kFrameTimeTrackerCapacity,
        "sample_count caps at kFrameTimeTrackerCapacity (120)");
    Check(wrapped.total_frames_recorded == 250U,
        "total_frames_recorded accumulates past ring capacity");
    Check(wrapped.over_budget_frames == 150U,
        "over_budget_frames counts samples 101..250 strictly above 100.0 ms");
    Check(NearlyEqual(wrapped.last_ms, 250.0), "wrapped last_ms is 250.0");
    Check(NearlyEqual(wrapped.min_ms, 131.0), "wrapped min_ms drops evicted samples 1..130");
    Check(NearlyEqual(wrapped.max_ms, 250.0), "wrapped max_ms is 250.0");
    Check(NearlyEqual(wrapped.avg_ms, 190.5), "wrapped avg_ms is mean of 131..250");
    // Nearest-rank over 120 samples: p95 -> rank 114 (index 113 -> 244.0),
    // p99 -> rank ceil(118.8) = 119 (index 118 -> 249.0).
    Check(NearlyEqual(wrapped.p95_ms, 244.0), "wrapped p95 is exact nearest-rank (244.0)");
    Check(NearlyEqual(wrapped.p99_ms, 249.0), "wrapped p99 is exact nearest-rank (249.0)");
    Check(NearlyEqual(wrapped.fps_avg, 1000.0 / 190.5), "wrapped fps_avg is exact");

    // Reset clears samples and counters while keeping the configured budget.
    tracker.Reset();
    const FrameTimeSnapshot after_reset = tracker.Snapshot();
    Check(after_reset.sample_count == 0U && after_reset.total_frames_recorded == 0U &&
              after_reset.over_budget_frames == 0U &&
              NearlyEqual(after_reset.target_budget_ms, 100.0) &&
              after_reset.last_ms == 0.0 && after_reset.min_ms == 0.0 &&
              after_reset.avg_ms == 0.0 && after_reset.p95_ms == 0.0 &&
              after_reset.p99_ms == 0.0 && after_reset.max_ms == 0.0 &&
              after_reset.fps_avg == 0.0,
        "Reset clears all samples and counters while preserving target_budget_ms");
    Check(tracker.FormatHudSummary() == "FT --.-MS",
        "FormatHudSummary returns placeholder after Reset");

    Check(tracker.RecordFrameMilliseconds(25.0), "recording works cleanly after Reset");
    const FrameTimeSnapshot post_reset = tracker.Snapshot();
    Check(post_reset.sample_count == 1U && post_reset.total_frames_recorded == 1U &&
              post_reset.over_budget_frames == 0U && NearlyEqual(post_reset.avg_ms, 25.0) &&
              NearlyEqual(post_reset.fps_avg, 40.0),
        "post-Reset window starts fresh");
}

void TestHudSummaryFormatting()
{
    FrameTimeTracker tracker;
    // 97 samples of 16.5 ms + 2 samples of 18.2 ms + final sample 16.7 ms:
    // last = 16.7, avg = 16.536 -> 16.5, p99 (index 98 of 100) = 18.2, fps = 60.47 -> 60.
    for (int i = 0; i < 97; ++i)
        Check(tracker.RecordFrameMilliseconds(16.5), "steady HUD sample recorded");
    Check(tracker.RecordFrameMilliseconds(18.2), "spike HUD sample 1 recorded");
    Check(tracker.RecordFrameMilliseconds(18.2), "spike HUD sample 2 recorded");
    Check(tracker.RecordFrameMilliseconds(16.7), "final HUD sample recorded");

    const std::string hud = tracker.FormatHudSummary();
    Check(hud == "FT 16.7MS AVG 16.5 P99 18.2 60FPS",
        "HUD summary matches exact compact uppercase ASCII contract");
    for (const char ch : hud)
    {
        const auto byte = static_cast<unsigned char>(ch);
        const bool allowed = (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') ||
                             byte == ' ' || byte == '.' || byte == '-';
        Check(allowed, "HUD summary uses strictly uppercase ASCII telemetry characters");
    }
}
} // namespace

int main()
{
    TestEmptyAndConstructorBounds();
    TestInvalidInputsRejectedWithoutMutation();
    TestExactMetricsAndPercentiles();
    TestRingWraparoundAndReset();
    TestHudSummaryFormatting();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " frame time tracker test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_frame_time_tracker_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
