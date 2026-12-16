#include "omega/gameplay/mission_graph.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace omega::gameplay
{
namespace
{
[[nodiscard]] constexpr MissionGraphError MakeError(const MissionGraphErrorCode code,
                                                    const std::string_view message) noexcept
{
    return MissionGraphError{.code = code, .message = message};
}

[[nodiscard]] constexpr std::uint32_t BitOf(const std::size_t index) noexcept
{
    return static_cast<std::uint32_t>(1U) << static_cast<std::uint32_t>(index);
}

[[nodiscard]] constexpr std::uint32_t ValidMaskForCount(const std::size_t count) noexcept
{
    if (count == 0U)
        return 0U;
    if (count >= kMaxMissionObjectives)
        return 0xFFFFFFFFU;
    return (static_cast<std::uint32_t>(1U) << static_cast<std::uint32_t>(count)) - 1U;
}

void Fnv1aMixU64(std::uint64_t& hash, const std::uint64_t value) noexcept
{
    constexpr std::uint64_t kPrime = 1099511628211ULL;
    for (std::uint32_t shift = 0U; shift < 64U; shift += 8U)
    {
        hash ^= (value >> shift) & 0xFFULL;
        hash *= kPrime;
    }
}

[[nodiscard]] std::uint64_t ComputeTopologyFingerprint(
    const std::span<const MissionObjectiveNode> nodes) noexcept
{
    std::uint64_t hash = 14695981039346656037ULL;
    Fnv1aMixU64(hash, static_cast<std::uint64_t>(nodes.size()));
    for (const MissionObjectiveNode& node : nodes)
    {
        Fnv1aMixU64(hash, static_cast<std::uint64_t>(node.id));
        Fnv1aMixU64(hash, static_cast<std::uint64_t>(node.kind));
        Fnv1aMixU64(hash, static_cast<std::uint64_t>(node.target_id));
        Fnv1aMixU64(hash, static_cast<std::uint64_t>(node.prerequisite_count));
        for (std::uint8_t p = 0U; p < node.prerequisite_count; ++p)
            Fnv1aMixU64(hash, static_cast<std::uint64_t>(node.prerequisite_ids[p]));
        Fnv1aMixU64(hash, node.required ? 1ULL : 0ULL);
        const float canonical_limit = node.time_limit_seconds == 0.0F ? 0.0F : node.time_limit_seconds;
        Fnv1aMixU64(hash, static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(canonical_limit)));
        Fnv1aMixU64(hash, node.checkpoint_bit.has_value()
                              ? (1ULL << 8U) | static_cast<std::uint64_t>(*node.checkpoint_bit)
                              : 0ULL);
    }
    return hash;
}

struct ValidatedTopology final
{
    std::array<std::uint32_t, kMaxMissionObjectives> prereq_masks{};
    std::array<std::uint8_t, kMaxMissionObjectives> topo_depths{};
    std::uint32_t required_mask = 0U;
    std::size_t total_required_count = 0U;
};

[[nodiscard]] std::expected<ValidatedTopology, MissionGraphError> ValidateAndResolveTopology(
    const std::span<const MissionObjectiveNode> nodes) noexcept
{
    if (nodes.empty())
    {
        return std::unexpected(
            MakeError(MissionGraphErrorCode::EmptyGraph, "mission graph contains no objectives"));
    }
    if (nodes.size() > kMaxMissionObjectives)
    {
        return std::unexpected(MakeError(MissionGraphErrorCode::TooManyNodes,
                                         "mission graph exceeds 32-objective ceiling"));
    }

    ValidatedTopology out{};
    const std::size_t n = nodes.size();

    // Pass 1: validate per-node invariants and duplicate IDs.
    for (std::size_t i = 0U; i < n; ++i)
    {
        const MissionObjectiveNode& node = nodes[i];
        if (node.id == 0U)
        {
            return std::unexpected(MakeError(MissionGraphErrorCode::InvalidObjectiveId,
                                             "objective id must be non-zero"));
        }
        for (std::size_t j = 0U; j < i; ++j)
        {
            if (nodes[j].id == node.id)
            {
                return std::unexpected(MakeError(MissionGraphErrorCode::DuplicateObjectiveId,
                                                 "mission graph contains duplicate objective id"));
            }
        }
        if (!IsValidMissionObjectiveKind(node.kind))
        {
            return std::unexpected(MakeError(MissionGraphErrorCode::InvalidObjectiveKind,
                                             "objective kind is invalid"));
        }
        if (node.kind == MissionObjectiveKind::OptionalBonus && node.required)
        {
            return std::unexpected(MakeError(MissionGraphErrorCode::InvalidObjectiveKind,
                                             "optional bonus objective cannot be marked required"));
        }
        if (node.prerequisite_count > kMaxObjectivePrerequisites)
        {
            return std::unexpected(MakeError(MissionGraphErrorCode::TooManyPrerequisites,
                                             "objective prerequisite_count exceeds 4"));
        }
        for (std::size_t p = node.prerequisite_count; p < kMaxObjectivePrerequisites; ++p)
        {
            if (node.prerequisite_ids[p] != 0U)
            {
                return std::unexpected(MakeError(MissionGraphErrorCode::InvalidObjectiveId,
                                                 "unused prerequisite slot must be zero"));
            }
        }
        if (!std::isfinite(node.time_limit_seconds) || node.time_limit_seconds < 0.0F)
        {
            return std::unexpected(MakeError(MissionGraphErrorCode::InvalidTimer,
                                             "objective timer must be finite and non-negative"));
        }
        if (node.kind == MissionObjectiveKind::SurviveTimer && !(node.time_limit_seconds > 0.0F))
        {
            return std::unexpected(MakeError(MissionGraphErrorCode::InvalidTimer,
                                             "survive-timer objective requires positive duration"));
        }
        if (node.checkpoint_bit.has_value() && *node.checkpoint_bit >= kMaxMissionObjectives)
        {
            return std::unexpected(MakeError(MissionGraphErrorCode::InvalidCheckpointBit,
                                             "checkpoint_bit must be in [0, 31]"));
        }
        if (node.required)
        {
            out.required_mask |= BitOf(i);
            ++out.total_required_count;
        }
    }

    if (out.total_required_count == 0U)
    {
        return std::unexpected(MakeError(MissionGraphErrorCode::NoRequiredObjective,
                                         "mission graph must contain at least one required objective"));
    }

    // Pass 2: resolve prerequisites to bitmasks and build in-degrees for iterative Kahn's sort.
    std::array<std::uint8_t, kMaxMissionObjectives> in_degree{};
    std::array<std::uint32_t, kMaxMissionObjectives> dependents_mask{};

    for (std::size_t i = 0U; i < n; ++i)
    {
        const MissionObjectiveNode& node = nodes[i];
        std::uint32_t mask = 0U;
        for (std::uint8_t p = 0U; p < node.prerequisite_count; ++p)
        {
            const std::uint32_t prereq_id = node.prerequisite_ids[p];
            if (prereq_id == 0U)
            {
                return std::unexpected(MakeError(MissionGraphErrorCode::MissingPrerequisite,
                                                 "prerequisite id cannot be zero"));
            }
            if (prereq_id == node.id)
            {
                return std::unexpected(MakeError(MissionGraphErrorCode::CycleDetected,
                                                 "objective cannot depend on itself"));
            }

            std::size_t prereq_idx = n;
            for (std::size_t k = 0U; k < n; ++k)
            {
                if (nodes[k].id == prereq_id)
                {
                    prereq_idx = k;
                    break;
                }
            }
            if (prereq_idx == n)
            {
                return std::unexpected(MakeError(MissionGraphErrorCode::MissingPrerequisite,
                                                 "objective prerequisite references unknown id"));
            }
            if (node.required && !nodes[prereq_idx].required)
            {
                return std::unexpected(
                    MakeError(MissionGraphErrorCode::InvalidObjectiveKind,
                              "required objective cannot depend on an optional prerequisite"));
            }
            const std::uint32_t bit = BitOf(prereq_idx);
            if ((mask & bit) != 0U)
            {
                return std::unexpected(MakeError(MissionGraphErrorCode::DuplicatePrerequisite,
                                                 "objective lists duplicate prerequisite id"));
            }
            mask |= bit;
            dependents_mask[prereq_idx] |= BitOf(i);
            ++in_degree[i];
        }
        out.prereq_masks[i] = mask;
    }

    // Pass 3: iterative Kahn's topological sort (zero heap allocation, fixed 32-slot queue).
    std::array<std::size_t, kMaxMissionObjectives> queue{};
    std::size_t head = 0U;
    std::size_t tail = 0U;
    for (std::size_t i = 0U; i < n; ++i)
    {
        if (in_degree[i] == 0U)
        {
            out.topo_depths[i] = 0U;
            queue[tail++] = i;
        }
    }

    std::size_t visited = 0U;
    while (head < tail)
    {
        const std::size_t current = queue[head++];
        ++visited;
        const std::uint32_t deps = dependents_mask[current];
        for (std::size_t next = 0U; next < n; ++next)
        {
            if ((deps & BitOf(next)) == 0U)
                continue;
            const std::uint8_t candidate_depth =
                static_cast<std::uint8_t>(out.topo_depths[current] + 1U);
            if (candidate_depth > out.topo_depths[next])
                out.topo_depths[next] = candidate_depth;
            --in_degree[next];
            if (in_degree[next] == 0U)
                queue[tail++] = next;
        }
    }

    if (visited != n)
    {
        return std::unexpected(MakeError(MissionGraphErrorCode::CycleDetected,
                                         "mission objective graph contains a dependency cycle"));
    }

    return out;
}
} // namespace

std::expected<void, MissionGraphError> MissionGraphDefinition::AddNode(
    const MissionObjectiveNode& node) noexcept
{
    if (node_count >= kMaxMissionObjectives)
    {
        return std::unexpected(MakeError(MissionGraphErrorCode::TooManyNodes,
                                         "mission graph exceeds 32-objective ceiling"));
    }
    nodes[node_count++] = node;
    return {};
}

std::expected<void, MissionGraphError> ValidateMissionGraphDefinition(
    const std::span<const MissionObjectiveNode> nodes) noexcept
{
    const auto resolved = ValidateAndResolveTopology(nodes);
    if (!resolved.has_value())
        return std::unexpected(resolved.error());
    return {};
}

std::expected<MissionGraphRuntime, MissionGraphError> MissionGraphRuntime::Create(
    const MissionGraphDefinition& definition) noexcept
{
    return Create(definition.Nodes());
}

std::expected<MissionGraphRuntime, MissionGraphError> MissionGraphRuntime::Create(
    const std::span<const MissionObjectiveNode> nodes) noexcept
{
    const auto resolved = ValidateAndResolveTopology(nodes);
    if (!resolved.has_value())
        return std::unexpected(resolved.error());

    MissionGraphRuntime runtime{};
    runtime.node_count_ = nodes.size();
    for (std::size_t i = 0U; i < nodes.size(); ++i)
        runtime.nodes_[i] = nodes[i];
    runtime.prereq_masks_ = resolved->prereq_masks;
    runtime.topo_depths_ = resolved->topo_depths;
    runtime.required_mask_ = resolved->required_mask;
    runtime.total_required_count_ = resolved->total_required_count;
    runtime.topology_fingerprint_ = ComputeTopologyFingerprint(nodes);
    runtime.Reset();
    return runtime;
}

void MissionGraphRuntime::Reset() noexcept
{
    active_mask_ = 0U;
    completed_mask_ = 0U;
    failed_mask_ = 0U;
    checkpoint_mask_ = 0U;
    active_phase_ = 0U;
    outcome_ = MissionOutcome::InProgress;
    failure_reason_ = MissionFailureReason::None;
    mission_elapsed_seconds_ = 0.0;
    node_elapsed_seconds_.fill(0.0);

    ActivateReadyNodes();
    RefreshOutcomeAndPhase();
}

MissionOutcome MissionGraphRuntime::Step(const float dt) noexcept
{
    if (outcome_ != MissionOutcome::InProgress || !std::isfinite(dt) || !(dt > 0.0F))
        return outcome_;

    const double dt_d = static_cast<double>(dt);
    const double next_mission_elapsed = mission_elapsed_seconds_ + dt_d;
    if (!std::isfinite(next_mission_elapsed))
        return outcome_;
    mission_elapsed_seconds_ = next_mission_elapsed;

    // Snapshot currently active nodes so newly unlocked downstream nodes do not
    // consume dt from the same tick that unlocked them.
    const std::uint32_t active_snapshot = active_mask_;
    bool required_timer_expired = false;

    for (std::size_t i = 0U; i < node_count_; ++i)
    {
        const std::uint32_t bit = BitOf(i);
        if ((active_snapshot & bit) == 0U)
            continue;

        const double next_elapsed = std::min(node_elapsed_seconds_[i] + dt_d, mission_elapsed_seconds_);
        if (!std::isfinite(next_elapsed))
            continue;
        node_elapsed_seconds_[i] = next_elapsed;

        const MissionObjectiveNode& node = nodes_[i];
        if (!(node.time_limit_seconds > 0.0F))
            continue;

        const double limit = static_cast<double>(node.time_limit_seconds);
        if (next_elapsed >= limit)
        {
            if (node.kind == MissionObjectiveKind::SurviveTimer)
            {
                node_elapsed_seconds_[i] = limit;
                CompleteNodeByIndex(i);
            }
            else
            {
                active_mask_ &= ~bit;
                failed_mask_ |= bit;
                if (node.required)
                    required_timer_expired = true;
            }
        }
    }

    if (required_timer_expired)
    {
        FailMission(MissionFailureReason::ObjectiveTimerExpired);
        return outcome_;
    }

    ActivateReadyNodes();
    RefreshOutcomeAndPhase();
    return outcome_;
}

std::size_t MissionGraphRuntime::NotifyZoneReached(const std::uint32_t zone_id) noexcept
{
    return NotifyMatchingActive(MissionObjectiveKind::ReachZone, zone_id);
}

std::size_t MissionGraphRuntime::NotifyGroupEliminated(const std::uint32_t group_id) noexcept
{
    return NotifyMatchingActive(MissionObjectiveKind::EliminateGroup, group_id);
}

std::size_t MissionGraphRuntime::NotifyInteracted(const std::uint32_t target_id) noexcept
{
    return NotifyMatchingActive(MissionObjectiveKind::Interact, target_id);
}

std::size_t MissionGraphRuntime::NotifyOptionalBonusCompleted(
    const std::uint32_t bonus_id) noexcept
{
    return NotifyMatchingActive(MissionObjectiveKind::OptionalBonus, bonus_id);
}

void MissionGraphRuntime::NotifyPlayerDefeated() noexcept
{
    if (outcome_ != MissionOutcome::InProgress)
        return;
    FailMission(MissionFailureReason::PlayerDefeated);
}

void MissionGraphRuntime::NotifyFailConditionTriggered() noexcept
{
    if (outcome_ != MissionOutcome::InProgress)
        return;
    FailMission(MissionFailureReason::FailConditionTriggered);
}

MissionCheckpointSnapshot MissionGraphRuntime::CaptureCheckpoint() const noexcept
{
    return MissionCheckpointSnapshot{
        .schema_version = kMissionCheckpointSchemaVersion,
        .node_count = static_cast<std::uint32_t>(node_count_),
        .topology_fingerprint = topology_fingerprint_,
        .active_mask = active_mask_,
        .completed_mask = completed_mask_,
        .failed_mask = failed_mask_,
        .checkpoint_mask = checkpoint_mask_,
        .active_phase = active_phase_,
        .outcome = outcome_,
        .failure_reason = failure_reason_,
        .mission_elapsed_seconds = mission_elapsed_seconds_,
        .node_elapsed_seconds = node_elapsed_seconds_,
    };
}

std::expected<void, MissionGraphError> MissionGraphRuntime::RestoreCheckpoint(
    const MissionCheckpointSnapshot& snapshot) noexcept
{
    if (snapshot.schema_version != kMissionCheckpointSchemaVersion ||
        snapshot.node_count != static_cast<std::uint32_t>(node_count_) ||
        snapshot.topology_fingerprint != topology_fingerprint_ ||
        !IsValidMissionOutcome(snapshot.outcome) ||
        !IsValidMissionFailureReason(snapshot.failure_reason) ||
        !std::isfinite(snapshot.mission_elapsed_seconds) ||
        snapshot.mission_elapsed_seconds < 0.0)
    {
        return std::unexpected(MakeError(MissionGraphErrorCode::InvalidCheckpointSnapshot,
                                         "checkpoint snapshot header or metadata is invalid"));
    }

    const std::uint32_t valid_mask = ValidMaskForCount(node_count_);
    if ((snapshot.active_mask & ~valid_mask) != 0U ||
        (snapshot.completed_mask & ~valid_mask) != 0U ||
        (snapshot.failed_mask & ~valid_mask) != 0U)
    {
        return std::unexpected(MakeError(MissionGraphErrorCode::InvalidCheckpointSnapshot,
                                         "checkpoint snapshot mask references out-of-range node"));
    }

    // State bitmasks must be pairwise disjoint.
    if ((snapshot.active_mask & snapshot.completed_mask) != 0U ||
        (snapshot.active_mask & snapshot.failed_mask) != 0U ||
        (snapshot.completed_mask & snapshot.failed_mask) != 0U)
    {
        return std::unexpected(MakeError(MissionGraphErrorCode::InvalidCheckpointSnapshot,
                                         "checkpoint snapshot has overlapping node state masks"));
    }

    for (std::size_t i = node_count_; i < kMaxMissionObjectives; ++i)
    {
        if (snapshot.node_elapsed_seconds[i] != 0.0)
        {
            return std::unexpected(MakeError(MissionGraphErrorCode::InvalidCheckpointSnapshot,
                                             "checkpoint snapshot has non-zero unused node timer"));
        }
    }

    std::uint32_t expected_checkpoint_mask = 0U;
    std::uint32_t expected_phase = 0U;
    for (std::size_t i = 0U; i < node_count_; ++i)
    {
        const double elapsed = snapshot.node_elapsed_seconds[i];
        if (!std::isfinite(elapsed) || elapsed < 0.0 ||
            elapsed > snapshot.mission_elapsed_seconds)
        {
            return std::unexpected(MakeError(MissionGraphErrorCode::InvalidCheckpointSnapshot,
                                             "checkpoint snapshot node timer is invalid"));
        }

        const std::uint32_t bit = BitOf(i);
        const bool is_active = (snapshot.active_mask & bit) != 0U;
        const bool is_completed = (snapshot.completed_mask & bit) != 0U;
        const bool is_failed = (snapshot.failed_mask & bit) != 0U;
        const bool is_locked = !is_active && !is_completed && !is_failed;
        const bool prereqs_met = (snapshot.completed_mask & prereq_masks_[i]) == prereq_masks_[i];

        if ((is_active || is_completed || is_failed) && !prereqs_met)
        {
            return std::unexpected(MakeError(MissionGraphErrorCode::InvalidCheckpointSnapshot,
                                             "checkpoint snapshot violates prerequisite ordering"));
        }
        if (is_locked && elapsed != 0.0)
        {
            return std::unexpected(MakeError(MissionGraphErrorCode::InvalidCheckpointSnapshot,
                                             "checkpoint snapshot locked node has non-zero timer"));
        }

        if (is_active && nodes_[i].time_limit_seconds > 0.0F &&
            elapsed >= static_cast<double>(nodes_[i].time_limit_seconds))
        {
            return std::unexpected(MakeError(MissionGraphErrorCode::InvalidCheckpointSnapshot,
                                             "checkpoint snapshot active node exceeded time limit"));
        }

        if (snapshot.outcome == MissionOutcome::InProgress && !is_completed && !is_failed &&
            prereqs_met && !is_active)
        {
            return std::unexpected(MakeError(MissionGraphErrorCode::InvalidCheckpointSnapshot,
                                             "checkpoint snapshot leaves a ready objective locked"));
        }

        if (is_completed)
        {
            if (nodes_[i].checkpoint_bit.has_value())
                expected_checkpoint_mask |= BitOf(*nodes_[i].checkpoint_bit);
            expected_phase =
                std::max<std::uint32_t>(expected_phase, static_cast<std::uint32_t>(topo_depths_[i]) + 1U);
        }
    }

    if (snapshot.checkpoint_mask != expected_checkpoint_mask ||
        snapshot.active_phase != expected_phase)
    {
        return std::unexpected(MakeError(MissionGraphErrorCode::InvalidCheckpointSnapshot,
                                         "checkpoint snapshot mask or phase does not match state"));
    }

    const bool all_required_completed =
        (snapshot.completed_mask & required_mask_) == required_mask_;
    const bool any_required_failed = (snapshot.failed_mask & required_mask_) != 0U;

    if (snapshot.outcome == MissionOutcome::InProgress)
    {
        if (snapshot.failure_reason != MissionFailureReason::None || all_required_completed ||
            any_required_failed)
        {
            return std::unexpected(MakeError(MissionGraphErrorCode::InvalidCheckpointSnapshot,
                                             "in-progress snapshot inconsistent with node states"));
        }
    }
    else if (snapshot.outcome == MissionOutcome::Succeeded)
    {
        if (snapshot.failure_reason != MissionFailureReason::None || !all_required_completed ||
            any_required_failed)
        {
            return std::unexpected(MakeError(MissionGraphErrorCode::InvalidCheckpointSnapshot,
                                             "succeeded snapshot inconsistent with required nodes"));
        }
    }
    else // MissionOutcome::Failed
    {
        if (snapshot.failure_reason == MissionFailureReason::None || snapshot.active_mask != 0U ||
            all_required_completed)
        {
            return std::unexpected(
                MakeError(MissionGraphErrorCode::InvalidCheckpointSnapshot,
                          "failed snapshot inconsistent with outcome or node states"));
        }
    }

    // All checks passed: commit transactionally.
    active_mask_ = snapshot.active_mask;
    completed_mask_ = snapshot.completed_mask;
    failed_mask_ = snapshot.failed_mask;
    checkpoint_mask_ = snapshot.checkpoint_mask;
    active_phase_ = snapshot.active_phase;
    outcome_ = snapshot.outcome;
    failure_reason_ = snapshot.failure_reason;
    mission_elapsed_seconds_ = snapshot.mission_elapsed_seconds;
    node_elapsed_seconds_ = snapshot.node_elapsed_seconds;
    return {};
}

std::optional<MissionObjectiveState> MissionGraphRuntime::StateOf(
    const std::uint32_t objective_id) const noexcept
{
    const auto idx = FindNodeIndex(objective_id);
    if (!idx.has_value())
        return std::nullopt;
    const std::uint32_t bit = BitOf(*idx);
    if ((completed_mask_ & bit) != 0U)
        return MissionObjectiveState::Completed;
    if ((failed_mask_ & bit) != 0U)
        return MissionObjectiveState::Failed;
    if ((active_mask_ & bit) != 0U)
        return MissionObjectiveState::Active;
    return MissionObjectiveState::Locked;
}

std::optional<double> MissionGraphRuntime::ElapsedSecondsOf(
    const std::uint32_t objective_id) const noexcept
{
    const auto idx = FindNodeIndex(objective_id);
    if (!idx.has_value())
        return std::nullopt;
    return node_elapsed_seconds_[*idx];
}

std::size_t MissionGraphRuntime::ActiveCount() const noexcept
{
    return static_cast<std::size_t>(std::popcount(active_mask_));
}

std::size_t MissionGraphRuntime::CompletedRequiredCount() const noexcept
{
    return static_cast<std::size_t>(std::popcount(completed_mask_ & required_mask_));
}

std::size_t MissionGraphRuntime::NotifyMatchingActive(
    const MissionObjectiveKind kind, const std::uint32_t target_id) noexcept
{
    if (outcome_ != MissionOutcome::InProgress)
        return 0U;

    const std::uint32_t active_snapshot = active_mask_;
    std::size_t completed_now = 0U;
    for (std::size_t i = 0U; i < node_count_; ++i)
    {
        if ((active_snapshot & BitOf(i)) == 0U)
            continue;
        if (nodes_[i].kind == kind && nodes_[i].target_id == target_id)
        {
            CompleteNodeByIndex(i);
            ++completed_now;
        }
    }

    if (completed_now > 0U)
    {
        ActivateReadyNodes();
        RefreshOutcomeAndPhase();
    }
    return completed_now;
}

void MissionGraphRuntime::CompleteNodeByIndex(const std::size_t index) noexcept
{
    const std::uint32_t bit = BitOf(index);
    active_mask_ &= ~bit;
    completed_mask_ |= bit;
    if (nodes_[index].checkpoint_bit.has_value())
        checkpoint_mask_ |= BitOf(*nodes_[index].checkpoint_bit);
    active_phase_ = std::max<std::uint32_t>(
        active_phase_, static_cast<std::uint32_t>(topo_depths_[index]) + 1U);
}

void MissionGraphRuntime::FailMission(const MissionFailureReason reason) noexcept
{
    outcome_ = MissionOutcome::Failed;
    failure_reason_ = reason;
    // Mark remaining active nodes failed so state queries reflect mission halt.
    failed_mask_ |= active_mask_;
    active_mask_ = 0U;
}

void MissionGraphRuntime::ActivateReadyNodes() noexcept
{
    if (outcome_ != MissionOutcome::InProgress)
        return;
    for (std::size_t i = 0U; i < node_count_; ++i)
    {
        const std::uint32_t bit = BitOf(i);
        if ((active_mask_ & bit) != 0U || (completed_mask_ & bit) != 0U ||
            (failed_mask_ & bit) != 0U)
        {
            continue;
        }
        if ((completed_mask_ & prereq_masks_[i]) == prereq_masks_[i])
        {
            active_mask_ |= bit;
            node_elapsed_seconds_[i] = 0.0;
        }
    }
}

void MissionGraphRuntime::RefreshOutcomeAndPhase() noexcept
{
    std::uint32_t phase = 0U;
    for (std::size_t i = 0U; i < node_count_; ++i)
    {
        if ((completed_mask_ & BitOf(i)) != 0U)
        {
            phase = std::max<std::uint32_t>(
                phase, static_cast<std::uint32_t>(topo_depths_[i]) + 1U);
        }
    }
    active_phase_ = phase;

    if (outcome_ == MissionOutcome::InProgress &&
        (completed_mask_ & required_mask_) == required_mask_)
    {
        outcome_ = MissionOutcome::Succeeded;
        failure_reason_ = MissionFailureReason::None;
    }
}

std::optional<std::size_t> MissionGraphRuntime::FindNodeIndex(
    const std::uint32_t objective_id) const noexcept
{
    if (objective_id == 0U)
        return std::nullopt;
    for (std::size_t i = 0U; i < node_count_; ++i)
    {
        if (nodes_[i].id == objective_id)
            return i;
    }
    return std::nullopt;
}
} // namespace omega::gameplay
