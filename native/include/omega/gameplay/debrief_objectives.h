#pragma once

#include "omega/gameplay/mission_data.h"
#include "omega/gameplay/mission_graph.h"
#include "omega/gameplay/objective_tracker.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace omega::gameplay
{
// Pure clean-room debrief tab state and objective partition helpers.
// Zero heap allocation, zero checkpoint/world mutation.

enum class DebriefTab : std::uint8_t
{
    Completed = 0U, // "01" tab
    Failed = 1U,    // "02" tab
};

[[nodiscard]] constexpr bool DebriefTabShowsFailed(const DebriefTab tab) noexcept
{
    return tab == DebriefTab::Failed;
}

[[nodiscard]] constexpr DebriefTab SelectDebriefTab(const bool show_failed_tab) noexcept
{
    return show_failed_tab ? DebriefTab::Failed : DebriefTab::Completed;
}

[[nodiscard]] constexpr DebriefTab ToggleDebriefTab(const DebriefTab tab) noexcept
{
    return (tab == DebriefTab::Completed) ? DebriefTab::Failed : DebriefTab::Completed;
}

// Steps Left/Right between Completed (01) and Failed (02).
// When `wrap` is true, any nonzero delta toggles; when false, negative selects
// Completed and positive selects Failed.
[[nodiscard]] constexpr DebriefTab StepDebriefTab(
    const DebriefTab tab, const int delta, const bool wrap = true) noexcept
{
    if (delta == 0)
        return tab;
    if (wrap)
        return ToggleDebriefTab(tab);
    return (delta < 0) ? DebriefTab::Completed : DebriefTab::Failed;
}

struct DebriefObjectivePartition final
{
    std::array<std::uint32_t, kMaxMissionObjectives> completed_ids{};
    std::size_t completed_count = 0U;
    std::array<std::uint32_t, kMaxMissionObjectives> failed_or_pending_ids{};
    std::size_t failed_or_pending_count = 0U;
    std::size_t failed_count = 0U;
    std::size_t pending_count = 0U;
    std::size_t required_completed_count = 0U;
    std::size_t required_total_count = 0U;
    std::size_t bonus_completed_count = 0U;
    std::size_t bonus_total_count = 0U;

    [[nodiscard]] std::span<const std::uint32_t> VisibleIdsForTab(
        const DebriefTab tab) const noexcept
    {
        if (tab == DebriefTab::Failed)
        {
            return std::span<const std::uint32_t>(
                failed_or_pending_ids.data(), failed_or_pending_count);
        }
        return std::span<const std::uint32_t>(completed_ids.data(), completed_count);
    }

    [[nodiscard]] friend constexpr bool operator==(
        const DebriefObjectivePartition&, const DebriefObjectivePartition&) noexcept = default;
};

// [any thread; reentrant; zero-alloc] Partitions MissionGraphRuntime objectives
// into Completed vs Failed/Pending buckets without mutating graph or
// checkpoint state.
[[nodiscard]] inline DebriefObjectivePartition PartitionMissionGraphObjectives(
    const MissionGraphRuntime& graph) noexcept
{
    DebriefObjectivePartition out{};
    const std::span<const MissionObjectiveNode> nodes = graph.Nodes();
    const std::size_t count = std::min(nodes.size(), kMaxMissionObjectives);
    const std::uint32_t completed_mask = graph.CompletedMask();
    const std::uint32_t failed_mask = graph.FailedMask();

    for (std::size_t i = 0U; i < count; ++i)
    {
        const MissionObjectiveNode& node = nodes[i];
        const std::uint32_t bit = std::uint32_t{1U} << static_cast<std::uint32_t>(i);
        const bool is_completed = (completed_mask & bit) != 0U;
        const bool is_failed = (failed_mask & bit) != 0U;

        if (node.required)
            ++out.required_total_count;
        else
            ++out.bonus_total_count;

        if (is_completed)
        {
            out.completed_ids[out.completed_count++] = node.id;
            if (node.required)
                ++out.required_completed_count;
            else
                ++out.bonus_completed_count;
        }
        else
        {
            out.failed_or_pending_ids[out.failed_or_pending_count++] = node.id;
            if (is_failed)
                ++out.failed_count;
            else
                ++out.pending_count;
        }
    }
    return out;
}

// [any thread; reentrant; zero-alloc] Partitions ObjectiveState entries against
// `mission` into Completed vs Failed/Pending buckets. Fails soft (returns empty)
// if mission is invalid or state.count mismatches.
[[nodiscard]] inline DebriefObjectivePartition PartitionObjectiveTracker(
    const MissionData& mission, const ObjectiveState& state) noexcept
{
    DebriefObjectivePartition out{};
    if (!IsMissionDataValid(mission) ||
        static_cast<std::size_t>(state.count) != mission.objectives.size())
    {
        return out;
    }

    const std::size_t count = std::min(mission.objectives.size(), kMaxMissionObjectives);
    for (std::size_t i = 0U; i < count; ++i)
    {
        const ObjectiveDef& def = mission.objectives[i];
        const ObjectiveStatus st = state.status[i];
        if (def.kind == ObjectiveKind::Primary)
            ++out.required_total_count;
        else
            ++out.bonus_total_count;

        if (st == ObjectiveStatus::Complete)
        {
            out.completed_ids[out.completed_count++] = static_cast<std::uint32_t>(def.id);
            if (def.kind == ObjectiveKind::Primary)
                ++out.required_completed_count;
            else
                ++out.bonus_completed_count;
        }
        else
        {
            out.failed_or_pending_ids[out.failed_or_pending_count++] =
                static_cast<std::uint32_t>(def.id);
            if (st == ObjectiveStatus::Failed)
                ++out.failed_count;
            else
                ++out.pending_count;
        }
    }
    return out;
}
} // namespace omega::gameplay
