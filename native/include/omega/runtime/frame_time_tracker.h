#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace omega::runtime
{
// Fixed-capacity rolling window for host frame-time telemetry. These capacities and ceilings are
// project-owned native runtime engineering choices, not claims about the retail title's timing.
inline constexpr std::size_t kFrameTimeTrackerCapacity = 120U;
inline constexpr double kDefaultFrameBudgetMilliseconds = 1000.0 / 60.0;
inline constexpr double kMaxAcceptableFrameMilliseconds = 10000.0;

// Owned point-in-time summary of the rolling frame-time window. Trivially copyable and
// standard-layout; carries no borrowed storage or clock handles.
struct FrameTimeSnapshot final
{
    std::size_t sample_count = 0U;
    std::uint64_t total_frames_recorded = 0U;
    std::uint64_t over_budget_frames = 0U;
    double target_budget_ms = kDefaultFrameBudgetMilliseconds;
    double last_ms = 0.0;
    double min_ms = 0.0;
    double avg_ms = 0.0;
    double p95_ms = 0.0;
    double p99_ms = 0.0;
    double max_ms = 0.0;
    double fps_avg = 0.0;
};

// Allocation-free rolling frame-time telemetry tracker for the host game loop. Owns a fixed
// inline ring buffer of up to `kFrameTimeTrackerCapacity` frame durations (in milliseconds) and
// computes exact min, average, nearest-rank p95/p99, max, and average FPS without heap
// allocations during sample recording or snapshot capture.
//
// Thread affinity: single-threaded by contract ([game thread] owner, no internal synchronization).
// Ownership & value semantics: trivially copyable and movable value type owning only inline state.
class FrameTimeTracker final
{
public:
    // [any thread] Constructs an empty tracker with the requested frame budget in milliseconds.
    // Non-finite or non-positive budgets default to `kDefaultFrameBudgetMilliseconds`; budgets
    // above `kMaxAcceptableFrameMilliseconds` clamp to `kMaxAcceptableFrameMilliseconds`.
    explicit FrameTimeTracker(double target_budget_ms = kDefaultFrameBudgetMilliseconds) noexcept;

    // [game thread] Records one frame duration in milliseconds without heap allocations.
    // Rejects non-finite, zero, negative, or `> kMaxAcceptableFrameMilliseconds` samples by
    // returning `false` without mutating tracker state.
    bool RecordFrameMilliseconds(double frame_ms) noexcept;

    // [game thread] Records one frame duration in nanoseconds without heap allocations.
    // Rejects zero or durations exceeding `kMaxAcceptableFrameMilliseconds` (10,000,000,000 ns)
    // by returning `false` without mutating tracker state.
    bool RecordFrameNanoseconds(std::uint64_t frame_ns) noexcept;

    // [game thread] Clears all recorded samples and counters while preserving `target_budget_ms`.
    void Reset() noexcept;

    // [game thread] Computes an owned summary over the currently retained rolling window without
    // heap allocations. Percentiles use exact nearest-rank indexing over sorted active samples.
    [[nodiscard]] FrameTimeSnapshot Snapshot() const noexcept;

    // [game thread] Formats an identity-free compact uppercase ASCII summary suitable for the
    // debug HUD overlay (e.g. "FT 16.7MS AVG 16.5 P99 18.2 60FPS", or "FT --.-MS" when empty).
    [[nodiscard]] std::string FormatHudSummary() const;

private:
    std::array<double, kFrameTimeTrackerCapacity> samples_{};
    std::size_t write_index_ = 0U;
    std::size_t sample_count_ = 0U;
    std::uint64_t total_frames_recorded_ = 0U;
    std::uint64_t over_budget_frames_ = 0U;
    double target_budget_ms_ = kDefaultFrameBudgetMilliseconds;
    double last_ms_ = 0.0;
};
} // namespace omega::runtime
