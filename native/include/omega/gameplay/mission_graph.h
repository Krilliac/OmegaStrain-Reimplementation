#pragma once

#include "omega/gameplay/objective_tracker.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>

namespace omega::gameplay
{
// M5/SDK-6 Project-Owned Data-Driven Mission Objective DAG & Checkpoint Runtime.
//
// Provides a fixed-capacity, zero-heap-on-step deterministic mission state
// machine supporting linear, parallel, and diamond objective dependency graphs,
// timed survival and deadline objectives, optional bonus objectives, fail
// conditions, and fail-closed transactional checkpoint save/restore aligned
// with `CampaignProgressStore`'s `uint32_t checkpoint_mask`.
// Strictly clean-room, stdlib-only, and asserts no retail mission/script parity.

inline constexpr std::size_t kMaxObjectivePrerequisites = 4U;
inline constexpr std::uint32_t kMissionCheckpointSchemaVersion = 1U;

enum class MissionObjectiveKind : std::uint8_t
{
    ReachZone = 0U,
    EliminateGroup,
    Interact,
    SurviveTimer,
    OptionalBonus,
};

[[nodiscard]] constexpr bool IsValidMissionObjectiveKind(
    const MissionObjectiveKind kind) noexcept
{
    switch (kind)
    {
    case MissionObjectiveKind::ReachZone:
    case MissionObjectiveKind::EliminateGroup:
    case MissionObjectiveKind::Interact:
    case MissionObjectiveKind::SurviveTimer:
    case MissionObjectiveKind::OptionalBonus:
        return true;
    }
    return false;
}

enum class MissionObjectiveState : std::uint8_t
{
    Locked = 0U,
    Active,
    Completed,
    Failed,
};

[[nodiscard]] constexpr bool IsValidMissionOutcome(const MissionOutcome outcome) noexcept
{
    switch (outcome)
    {
    case MissionOutcome::InProgress:
    case MissionOutcome::Succeeded:
    case MissionOutcome::Failed:
        return true;
    }
    return false;
}

enum class MissionFailureReason : std::uint8_t
{
    None = 0U,
    PlayerDefeated,
    ObjectiveTimerExpired,
    FailConditionTriggered,
};

[[nodiscard]] constexpr bool IsValidMissionFailureReason(
    const MissionFailureReason reason) noexcept
{
    switch (reason)
    {
    case MissionFailureReason::None:
    case MissionFailureReason::PlayerDefeated:
    case MissionFailureReason::ObjectiveTimerExpired:
    case MissionFailureReason::FailConditionTriggered:
        return true;
    }
    return false;
}

enum class MissionGraphErrorCode : std::uint8_t
{
    EmptyGraph = 0U,
    TooManyNodes,
    NoRequiredObjective,
    InvalidObjectiveId,
    DuplicateObjectiveId,
    InvalidObjectiveKind,
    TooManyPrerequisites,
    DuplicatePrerequisite,
    MissingPrerequisite,
    CycleDetected,
    InvalidTimer,
    InvalidCheckpointBit,
    InvalidCheckpointSnapshot,
};

[[nodiscard]] constexpr std::string_view MissionGraphErrorCodeName(
    const MissionGraphErrorCode code) noexcept
{
    switch (code)
    {
    case MissionGraphErrorCode::EmptyGraph:
        return "empty_graph";
    case MissionGraphErrorCode::TooManyNodes:
        return "too_many_nodes";
    case MissionGraphErrorCode::NoRequiredObjective:
        return "no_required_objective";
    case MissionGraphErrorCode::InvalidObjectiveId:
        return "invalid_objective_id";
    case MissionGraphErrorCode::DuplicateObjectiveId:
        return "duplicate_objective_id";
    case MissionGraphErrorCode::InvalidObjectiveKind:
        return "invalid_objective_kind";
    case MissionGraphErrorCode::TooManyPrerequisites:
        return "too_many_prerequisites";
    case MissionGraphErrorCode::DuplicatePrerequisite:
        return "duplicate_prerequisite";
    case MissionGraphErrorCode::MissingPrerequisite:
        return "missing_prerequisite";
    case MissionGraphErrorCode::CycleDetected:
        return "cycle_detected";
    case MissionGraphErrorCode::InvalidTimer:
        return "invalid_timer";
    case MissionGraphErrorCode::InvalidCheckpointBit:
        return "invalid_checkpoint_bit";
    case MissionGraphErrorCode::InvalidCheckpointSnapshot:
        return "invalid_checkpoint_snapshot";
    }
    return "empty_graph";
}

// Identity-free error value carrying only static literals.
struct MissionGraphError final
{
    MissionGraphErrorCode code = MissionGraphErrorCode::EmptyGraph;
    std::string_view message;

    [[nodiscard]] friend constexpr bool operator==(
        const MissionGraphError&, const MissionGraphError&) noexcept = default;
};

struct MissionObjectiveNode final
{
    // Unique non-zero objective identifier.
    std::uint32_t id = 0U;
    MissionObjectiveKind kind = MissionObjectiveKind::ReachZone;
    // Domain-specific target identifier (zone, enemy group, interactable, or bonus ID).
    std::uint32_t target_id = 0U;
    std::array<std::uint32_t, kMaxObjectivePrerequisites> prerequisite_ids{};
    std::uint8_t prerequisite_count = 0U;
    // Required nodes gate MissionOutcome::Succeeded; OptionalBonus must set required = false.
    bool required = true;
    // For SurviveTimer: required (> 0) duration to stay alive and complete.
    // For other kinds: optional (> 0) deadline before node fails (0 = untimed).
    float time_limit_seconds = 0.0F;
    // Optional bit index [0..31] set in checkpoint_mask when this node completes.
    std::optional<std::uint8_t> checkpoint_bit;

    [[nodiscard]] friend constexpr bool operator==(
        const MissionObjectiveNode&, const MissionObjectiveNode&) noexcept = default;
};

struct MissionGraphDefinition final
{
    std::array<MissionObjectiveNode, kMaxMissionObjectives> nodes{};
    std::size_t node_count = 0U;

    [[nodiscard]] std::expected<void, MissionGraphError> AddNode(
        const MissionObjectiveNode& node) noexcept;

    [[nodiscard]] std::span<const MissionObjectiveNode> Nodes() const noexcept
    {
        return std::span<const MissionObjectiveNode>(nodes.data(), node_count);
    }
};

struct MissionCheckpointSnapshot final
{
    std::uint32_t schema_version = kMissionCheckpointSchemaVersion;
    std::uint32_t node_count = 0U;
    std::uint64_t topology_fingerprint = 0U;
    std::uint32_t active_mask = 0U;
    std::uint32_t completed_mask = 0U;
    std::uint32_t failed_mask = 0U;
    std::uint32_t checkpoint_mask = 0U;
    std::uint32_t active_phase = 0U;
    MissionOutcome outcome = MissionOutcome::InProgress;
    MissionFailureReason failure_reason = MissionFailureReason::None;
    double mission_elapsed_seconds = 0.0;
    std::array<double, kMaxMissionObjectives> node_elapsed_seconds{};

    [[nodiscard]] friend constexpr bool operator==(
        const MissionCheckpointSnapshot&, const MissionCheckpointSnapshot&) noexcept = default;
};

// [any thread; reentrant; zero-alloc] Validates a MissionGraphDefinition
// without allocating (checks node count, unique IDs, valid enums, timers,
// checkpoint bits, prerequisite existence, and iterative Kahn acyclicity).
[[nodiscard]] std::expected<void, MissionGraphError> ValidateMissionGraphDefinition(
    std::span<const MissionObjectiveNode> nodes) noexcept;

class MissionGraphRuntime final
{
public:
    // [any thread; reentrant; zero-alloc] Validates and constructs a live
    // MissionGraphRuntime with all zero-prerequisite root objectives active.
    [[nodiscard]] static std::expected<MissionGraphRuntime, MissionGraphError> Create(
        const MissionGraphDefinition& definition) noexcept;
    [[nodiscard]] static std::expected<MissionGraphRuntime, MissionGraphError> Create(
        std::span<const MissionObjectiveNode> nodes) noexcept;

    // [simulation thread; zero-alloc] Resets all objective states, timers, and
    // checkpoint masks back to mission start.
    void Reset() noexcept;

    // [simulation thread; zero-alloc] Advances active timers by `dt` in double
    // precision. Non-finite or non-positive `dt`, or an already-terminal
    // mission, is a deterministic no-op.
    MissionOutcome Step(float dt) noexcept;

    // [simulation thread; zero-alloc] Typed gameplay event notifications.
    // Returns the number of active objectives completed by this event.
    std::size_t NotifyZoneReached(std::uint32_t zone_id) noexcept;
    std::size_t NotifyGroupEliminated(std::uint32_t group_id) noexcept;
    std::size_t NotifyInteracted(std::uint32_t target_id) noexcept;
    std::size_t NotifyOptionalBonusCompleted(std::uint32_t bonus_id) noexcept;
    void NotifyPlayerDefeated() noexcept;
    void NotifyFailConditionTriggered() noexcept;

    // [simulation thread; zero-alloc] Captures a deterministic snapshot of
    // live bitmasks, timers, phase, and outcome.
    [[nodiscard]] MissionCheckpointSnapshot CaptureCheckpoint() const noexcept;

    // [simulation thread; zero-alloc] Fail-closed transactional restore. Any
    // schema, topology, bitmask, timer, or invariant mismatch leaves the live
    // runtime 100% untouched.
    [[nodiscard]] std::expected<void, MissionGraphError> RestoreCheckpoint(
        const MissionCheckpointSnapshot& snapshot) noexcept;

    [[nodiscard]] MissionOutcome Outcome() const noexcept { return outcome_; }
    [[nodiscard]] MissionFailureReason FailureReason() const noexcept { return failure_reason_; }
    [[nodiscard]] std::optional<MissionObjectiveState> StateOf(
        std::uint32_t objective_id) const noexcept;
    [[nodiscard]] std::optional<double> ElapsedSecondsOf(
        std::uint32_t objective_id) const noexcept;

    [[nodiscard]] std::uint32_t ActiveMask() const noexcept { return active_mask_; }
    [[nodiscard]] std::uint32_t CompletedMask() const noexcept { return completed_mask_; }
    [[nodiscard]] std::uint32_t FailedMask() const noexcept { return failed_mask_; }
    [[nodiscard]] std::uint32_t CheckpointMask() const noexcept { return checkpoint_mask_; }
    [[nodiscard]] std::uint32_t ActivePhase() const noexcept { return active_phase_; }
    [[nodiscard]] double MissionElapsedSeconds() const noexcept { return mission_elapsed_seconds_; }
    [[nodiscard]] std::size_t NodeCount() const noexcept { return node_count_; }
    [[nodiscard]] std::span<const MissionObjectiveNode> Nodes() const noexcept
    {
        return std::span<const MissionObjectiveNode>(nodes_.data(), node_count_);
    }
    [[nodiscard]] std::size_t ActiveCount() const noexcept;
    [[nodiscard]] std::size_t CompletedRequiredCount() const noexcept;
    [[nodiscard]] std::size_t TotalRequiredCount() const noexcept { return total_required_count_; }

private:
    MissionGraphRuntime() noexcept = default;

    std::size_t NotifyMatchingActive(MissionObjectiveKind kind, std::uint32_t target_id) noexcept;
    void CompleteNodeByIndex(std::size_t index) noexcept;
    void FailMission(MissionFailureReason reason) noexcept;
    void ActivateReadyNodes() noexcept;
    void RefreshOutcomeAndPhase() noexcept;
    [[nodiscard]] std::optional<std::size_t> FindNodeIndex(
        std::uint32_t objective_id) const noexcept;

    std::array<MissionObjectiveNode, kMaxMissionObjectives> nodes_{};
    std::array<std::uint32_t, kMaxMissionObjectives> prereq_masks_{};
    std::array<std::uint8_t, kMaxMissionObjectives> topo_depths_{};
    std::size_t node_count_ = 0U;
    std::size_t total_required_count_ = 0U;
    std::uint32_t required_mask_ = 0U;
    std::uint64_t topology_fingerprint_ = 0U;

    std::uint32_t active_mask_ = 0U;
    std::uint32_t completed_mask_ = 0U;
    std::uint32_t failed_mask_ = 0U;
    std::uint32_t checkpoint_mask_ = 0U;
    std::uint32_t active_phase_ = 0U;
    MissionOutcome outcome_ = MissionOutcome::InProgress;
    MissionFailureReason failure_reason_ = MissionFailureReason::None;
    double mission_elapsed_seconds_ = 0.0;
    std::array<double, kMaxMissionObjectives> node_elapsed_seconds_{};
};
} // namespace omega::gameplay
