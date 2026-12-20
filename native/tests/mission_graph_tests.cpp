#include "omega/gameplay/mission_graph.h"

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <optional>
#include <string_view>
#include <vector>

namespace
{
std::atomic<bool> g_forbid_heap_allocations{false};
std::atomic<std::uint64_t> g_trapped_allocations{0U};
} // namespace

void* operator new(const std::size_t size)
{
    if (g_forbid_heap_allocations.load(std::memory_order_relaxed))
        g_trapped_allocations.fetch_add(1U, std::memory_order_relaxed);
    void* ptr = std::malloc(size == 0U ? 1U : size);
    if (ptr == nullptr)
        throw std::bad_alloc();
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
using namespace omega::gameplay;

int g_failures = 0;

void Expect(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

struct ScopedNoHeapAllocations final
{
    ScopedNoHeapAllocations() noexcept
    {
        g_trapped_allocations.store(0U, std::memory_order_relaxed);
        g_forbid_heap_allocations.store(true, std::memory_order_relaxed);
    }
    ~ScopedNoHeapAllocations() noexcept
    {
        g_forbid_heap_allocations.store(false, std::memory_order_relaxed);
    }
    [[nodiscard]] std::uint64_t Count() const noexcept
    {
        return g_trapped_allocations.load(std::memory_order_relaxed);
    }
};

// Diamond + optional bonus mission graph:
//   10 (ReachZone z=100, cp=0)
//     ├──> 20 (EliminateGroup g=200, cp=1)
//     ├──> 30 (Interact t=300, deadline=10s, cp=2)
//     └──> 50 (OptionalBonus b=500, required=false, deadline=5s, cp=5)
//   {20, 30} ──> 40 (SurviveTimer 3.0s, cp=3)
[[nodiscard]] MissionGraphDefinition MakeDiamondMission()
{
    MissionGraphDefinition def{};
    (void)def.AddNode(MissionObjectiveNode{
        .id = 10U,
        .kind = MissionObjectiveKind::ReachZone,
        .target_id = 100U,
        .required = true,
        .checkpoint_bit = static_cast<std::uint8_t>(0U),
    });
    (void)def.AddNode(MissionObjectiveNode{
        .id = 20U,
        .kind = MissionObjectiveKind::EliminateGroup,
        .target_id = 200U,
        .prerequisite_ids = {10U, 0U, 0U, 0U},
        .prerequisite_count = 1U,
        .required = true,
        .checkpoint_bit = static_cast<std::uint8_t>(1U),
    });
    (void)def.AddNode(MissionObjectiveNode{
        .id = 30U,
        .kind = MissionObjectiveKind::Interact,
        .target_id = 300U,
        .prerequisite_ids = {10U, 0U, 0U, 0U},
        .prerequisite_count = 1U,
        .required = true,
        .time_limit_seconds = 10.0F,
        .checkpoint_bit = static_cast<std::uint8_t>(2U),
    });
    (void)def.AddNode(MissionObjectiveNode{
        .id = 40U,
        .kind = MissionObjectiveKind::SurviveTimer,
        .target_id = 0U,
        .prerequisite_ids = {20U, 30U, 0U, 0U},
        .prerequisite_count = 2U,
        .required = true,
        .time_limit_seconds = 3.0F,
        .checkpoint_bit = static_cast<std::uint8_t>(3U),
    });
    (void)def.AddNode(MissionObjectiveNode{
        .id = 50U,
        .kind = MissionObjectiveKind::OptionalBonus,
        .target_id = 500U,
        .prerequisite_ids = {10U, 0U, 0U, 0U},
        .prerequisite_count = 1U,
        .required = false,
        .time_limit_seconds = 5.0F,
        .checkpoint_bit = static_cast<std::uint8_t>(5U),
    });
    return def;
}

void TestGraphValidationRejections()
{
    // Empty graph
    {
        MissionGraphDefinition empty{};
        const auto res = MissionGraphRuntime::Create(empty);
        Expect(!res.has_value() && res.error().code == MissionGraphErrorCode::EmptyGraph,
               "Empty graph rejected");
    }

    // Too many nodes (> 32)
    {
        std::vector<MissionObjectiveNode> over(kMaxMissionObjectives + 1U);
        for (std::size_t i = 0U; i < over.size(); ++i)
        {
            over[i].id = static_cast<std::uint32_t>(i + 1U);
            over[i].kind = MissionObjectiveKind::ReachZone;
            over[i].required = true;
        }
        const auto res = MissionGraphRuntime::Create(over);
        Expect(!res.has_value() && res.error().code == MissionGraphErrorCode::TooManyNodes,
               ">32 nodes rejected with TooManyNodes");
    }

    // Duplicate ID
    {
        MissionGraphDefinition def{};
        (void)def.AddNode(MissionObjectiveNode{.id = 1U, .kind = MissionObjectiveKind::ReachZone});
        (void)def.AddNode(MissionObjectiveNode{.id = 1U, .kind = MissionObjectiveKind::Interact});
        const auto res = MissionGraphRuntime::Create(def);
        Expect(!res.has_value() && res.error().code == MissionGraphErrorCode::DuplicateObjectiveId,
               "Duplicate objective ID rejected");
    }

    // Missing prerequisite
    {
        MissionGraphDefinition def{};
        (void)def.AddNode(MissionObjectiveNode{
            .id = 1U,
            .kind = MissionObjectiveKind::ReachZone,
            .prerequisite_ids = {99U, 0U, 0U, 0U},
            .prerequisite_count = 1U,
        });
        const auto res = MissionGraphRuntime::Create(def);
        Expect(!res.has_value() && res.error().code == MissionGraphErrorCode::MissingPrerequisite,
               "Missing prerequisite rejected");
    }

    // Self-loop cycle
    {
        MissionGraphDefinition def{};
        (void)def.AddNode(MissionObjectiveNode{
            .id = 1U,
            .kind = MissionObjectiveKind::ReachZone,
            .prerequisite_ids = {1U, 0U, 0U, 0U},
            .prerequisite_count = 1U,
        });
        const auto res = MissionGraphRuntime::Create(def);
        Expect(!res.has_value() && res.error().code == MissionGraphErrorCode::CycleDetected,
               "Self-loop rejected with CycleDetected");
    }

    // 3-node cycle
    {
        MissionGraphDefinition def{};
        (void)def.AddNode(MissionObjectiveNode{
            .id = 1U, .prerequisite_ids = {3U, 0U, 0U, 0U}, .prerequisite_count = 1U});
        (void)def.AddNode(MissionObjectiveNode{
            .id = 2U, .prerequisite_ids = {1U, 0U, 0U, 0U}, .prerequisite_count = 1U});
        (void)def.AddNode(MissionObjectiveNode{
            .id = 3U, .prerequisite_ids = {2U, 0U, 0U, 0U}, .prerequisite_count = 1U});
        const auto res = MissionGraphRuntime::Create(def);
        Expect(!res.has_value() && res.error().code == MissionGraphErrorCode::CycleDetected,
               "3-node cycle rejected with CycleDetected");
    }

    // Invalid timers, invalid checkpoint bit, invalid enum, no required objective
    {
        MissionGraphDefinition def{};
        (void)def.AddNode(MissionObjectiveNode{
            .id = 1U, .kind = MissionObjectiveKind::SurviveTimer, .time_limit_seconds = 0.0F});
        const auto res = MissionGraphRuntime::Create(def);
        Expect(!res.has_value() && res.error().code == MissionGraphErrorCode::InvalidTimer,
               "SurviveTimer with 0 duration rejected");
    }
    {
        MissionGraphDefinition def{};
        (void)def.AddNode(MissionObjectiveNode{
            .id = 1U,
            .kind = MissionObjectiveKind::ReachZone,
            .time_limit_seconds = std::numeric_limits<float>::quiet_NaN(),
        });
        const auto res = MissionGraphRuntime::Create(def);
        Expect(!res.has_value() && res.error().code == MissionGraphErrorCode::InvalidTimer,
               "NaN timer rejected");
    }
    {
        MissionGraphDefinition def{};
        (void)def.AddNode(MissionObjectiveNode{
            .id = 1U,
            .kind = MissionObjectiveKind::ReachZone,
            .checkpoint_bit = static_cast<std::uint8_t>(32U),
        });
        const auto res = MissionGraphRuntime::Create(def);
        Expect(!res.has_value() && res.error().code == MissionGraphErrorCode::InvalidCheckpointBit,
               "checkpoint_bit >= 32 rejected");
    }
    {
        MissionGraphDefinition def{};
        (void)def.AddNode(MissionObjectiveNode{
            .id = 1U, .kind = static_cast<MissionObjectiveKind>(99U)});
        const auto res = MissionGraphRuntime::Create(def);
        Expect(!res.has_value() && res.error().code == MissionGraphErrorCode::InvalidObjectiveKind,
               "Invalid MissionObjectiveKind rejected");
    }
    {
        MissionGraphDefinition def{};
        (void)def.AddNode(MissionObjectiveNode{
            .id = 1U, .kind = MissionObjectiveKind::OptionalBonus, .required = false});
        const auto res = MissionGraphRuntime::Create(def);
        Expect(!res.has_value() && res.error().code == MissionGraphErrorCode::NoRequiredObjective,
               "Graph with zero required objectives rejected");
    }
    // BLOCKING #2 regression: required node cannot depend on non-required / OptionalBonus prerequisite
    {
        MissionGraphDefinition def{};
        (void)def.AddNode(MissionObjectiveNode{
            .id = 1U,
            .kind = MissionObjectiveKind::OptionalBonus,
            .required = false,
            .time_limit_seconds = 5.0F,
        });
        (void)def.AddNode(MissionObjectiveNode{
            .id = 2U,
            .kind = MissionObjectiveKind::ReachZone,
            .prerequisite_ids = {1U, 0U, 0U, 0U},
            .prerequisite_count = 1U,
            .required = true,
        });
        const auto res = MissionGraphRuntime::Create(def);
        Expect(!res.has_value() && res.error().code == MissionGraphErrorCode::InvalidObjectiveKind,
               "Required objective depending on OptionalBonus prerequisite is rejected");
    }
    {
        MissionGraphDefinition def{};
        (void)def.AddNode(MissionObjectiveNode{
            .id = 1U,
            .kind = MissionObjectiveKind::Interact,
            .required = false,
            .time_limit_seconds = 5.0F,
        });
        (void)def.AddNode(MissionObjectiveNode{
            .id = 2U,
            .kind = MissionObjectiveKind::ReachZone,
            .prerequisite_ids = {1U, 0U, 0U, 0U},
            .prerequisite_count = 1U,
            .required = true,
        });
        const auto res = MissionGraphRuntime::Create(def);
        Expect(!res.has_value() && res.error().code == MissionGraphErrorCode::InvalidObjectiveKind,
               "Required objective depending on non-required prerequisite is rejected");
    }
}

void TestDiamondDagOptionalBonusTimersCheckpointsAndZeroHeap()
{
    const MissionGraphDefinition def = MakeDiamondMission();

    ScopedNoHeapAllocations no_heap;

    auto runtime_res = MissionGraphRuntime::Create(def);
    Expect(runtime_res.has_value(), "Diamond mission creates cleanly with zero allocations");
    if (!runtime_res.has_value())
        return;

    MissionGraphRuntime rt = std::move(*runtime_res);
    Expect(rt.Outcome() == MissionOutcome::InProgress, "Initial outcome is InProgress");
    Expect(rt.StateOf(10U) == MissionObjectiveState::Active, "Root node 10 active");
    Expect(rt.StateOf(20U) == MissionObjectiveState::Locked &&
               rt.StateOf(30U) == MissionObjectiveState::Locked &&
               rt.StateOf(40U) == MissionObjectiveState::Locked &&
               rt.StateOf(50U) == MissionObjectiveState::Locked,
           "Downstream nodes initially locked");

    // Wrong event or locked objective event has no effect
    Expect(rt.NotifyGroupEliminated(200U) == 0U, "Locked node 20 ignores premature event");
    Expect(rt.NotifyZoneReached(999U) == 0U, "Mismatched zone ID completes nothing");

    // Non-finite / negative dt is a safe no-op
    Expect(rt.Step(std::numeric_limits<float>::quiet_NaN()) == MissionOutcome::InProgress &&
               rt.Step(-1.0F) == MissionOutcome::InProgress &&
               rt.MissionElapsedSeconds() == 0.0,
           "Invalid dt does not advance mission clock");

    // Complete root node 10 -> activates parallel branches 20, 30, and optional bonus 50!
    Expect(rt.NotifyZoneReached(100U) == 1U, "Node 10 completed");
    Expect(rt.StateOf(10U) == MissionObjectiveState::Completed, "Node 10 state Completed");
    Expect(rt.StateOf(20U) == MissionObjectiveState::Active &&
               rt.StateOf(30U) == MissionObjectiveState::Active &&
               rt.StateOf(50U) == MissionObjectiveState::Active,
           "Parallel branches 20, 30, 50 unlocked");
    Expect(rt.StateOf(40U) == MissionObjectiveState::Locked, "Join node 40 still locked");
    Expect(rt.CheckpointMask() == (1U << 0U), "Checkpoint bit 0 set");
    Expect(rt.ActivePhase() == 1U, "Active phase advanced to 1");

    // Advance 6 seconds: optional bonus 50 (5s limit) expires and fails, WITHOUT failing mission!
    Expect(rt.Step(6.0F) == MissionOutcome::InProgress,
           "Optional bonus expiry does not fail required mission");
    Expect(rt.StateOf(50U) == MissionObjectiveState::Failed, "Optional bonus 50 failed on timeout");
    Expect(rt.StateOf(30U) == MissionObjectiveState::Active, "Required node 30 (10s limit) still active");

    // Complete node 20 and capture checkpoint!
    Expect(rt.NotifyGroupEliminated(200U) == 1U, "Node 20 completed");
    Expect(rt.StateOf(40U) == MissionObjectiveState::Locked,
           "Join node 40 remains locked until BOTH 20 and 30 complete");
    Expect(rt.CheckpointMask() == ((1U << 0U) | (1U << 1U)), "Checkpoint bits 0 and 1 set");
    const MissionCheckpointSnapshot saved_cp = rt.CaptureCheckpoint();

    // Let required node 30 expire -> mission fails!
    Expect(rt.Step(5.0F) == MissionOutcome::Failed &&
               rt.FailureReason() == MissionFailureReason::ObjectiveTimerExpired,
           "Required node 30 timer expiry fails mission");
    Expect(rt.NotifyInteracted(300U) == 0U, "Terminal failed mission ignores subsequent events");

    // Tampered checkpoint restore must fail closed without mutating live state!
    {
        MissionCheckpointSnapshot bad_cp = saved_cp;
        bad_cp.checkpoint_mask |= (1U << 9U);
        const auto bad_res = rt.RestoreCheckpoint(bad_cp);
        Expect(!bad_res.has_value() &&
                   bad_res.error().code == MissionGraphErrorCode::InvalidCheckpointSnapshot,
               "Tampered checkpoint_mask fails closed");
        Expect(rt.Outcome() == MissionOutcome::Failed,
               "Live runtime untouched after rejected checkpoint restore");
    }
    {
        MissionCheckpointSnapshot bad_cp = saved_cp;
        bad_cp.completed_mask |= (1U << 3U); // Node 40 completed before prereq 30!
        bad_cp.checkpoint_mask |= (1U << 3U);
        bad_cp.active_phase = 3U;
        const auto bad_res = rt.RestoreCheckpoint(bad_cp);
        Expect(!bad_res.has_value() &&
                   bad_res.error().code == MissionGraphErrorCode::InvalidCheckpointSnapshot,
               "Prerequisite-violating checkpoint fails closed");
    }
    // IMPORTANT #2 regressions: unreached node marked Failed, locked non-zero timer,
    // node timer > mission_elapsed_seconds, and Failed with all_required_completed.
    {
        MissionCheckpointSnapshot bad_cp = saved_cp;
        bad_cp.failed_mask |= (1U << 3U); // Node 40 failed before prereq 30 completed!
        const auto bad_res = rt.RestoreCheckpoint(bad_cp);
        Expect(!bad_res.has_value() &&
                   bad_res.error().code == MissionGraphErrorCode::InvalidCheckpointSnapshot,
               "Unreached node marked Failed in checkpoint fails closed");
    }
    {
        MissionCheckpointSnapshot bad_cp = saved_cp;
        bad_cp.node_elapsed_seconds[3U] = 1.0; // Node 40 is locked!
        const auto bad_res = rt.RestoreCheckpoint(bad_cp);
        Expect(!bad_res.has_value() &&
                   bad_res.error().code == MissionGraphErrorCode::InvalidCheckpointSnapshot,
               "Locked node with non-zero timer in checkpoint fails closed");
    }
    {
        MissionCheckpointSnapshot bad_cp = saved_cp;
        bad_cp.node_elapsed_seconds[2U] = bad_cp.mission_elapsed_seconds + 1.0;
        const auto bad_res = rt.RestoreCheckpoint(bad_cp);
        Expect(!bad_res.has_value() &&
                   bad_res.error().code == MissionGraphErrorCode::InvalidCheckpointSnapshot,
               "Node timer exceeding mission_elapsed_seconds fails closed");
    }
    {
        MissionCheckpointSnapshot bad_cp = saved_cp;
        bad_cp.active_mask = 0U;
        bad_cp.completed_mask = (1U << 0U) | (1U << 1U) | (1U << 2U) | (1U << 3U);
        bad_cp.checkpoint_mask = (1U << 0U) | (1U << 1U) | (1U << 2U) | (1U << 3U);
        bad_cp.active_phase = 3U;
        bad_cp.outcome = MissionOutcome::Failed;
        bad_cp.failure_reason = MissionFailureReason::PlayerDefeated;
        const auto bad_res = rt.RestoreCheckpoint(bad_cp);
        Expect(!bad_res.has_value() &&
                   bad_res.error().code == MissionGraphErrorCode::InvalidCheckpointSnapshot,
               "Failed checkpoint with all required objectives completed fails closed");
    }

    // Valid lossless checkpoint restore recovers mid-mission state cleanly!
    const auto restore_ok = rt.RestoreCheckpoint(saved_cp);
    Expect(restore_ok.has_value(), "Valid checkpoint restores cleanly");
    Expect(rt.Outcome() == MissionOutcome::InProgress &&
               rt.FailureReason() == MissionFailureReason::None &&
               rt.StateOf(30U) == MissionObjectiveState::Active &&
               rt.StateOf(50U) == MissionObjectiveState::Failed &&
               rt.CheckpointMask() == ((1U << 0U) | (1U << 1U)),
           "Restored mission matches exact pre-failure checkpoint state");

    // Now finish node 30 -> unlocks SurviveTimer node 40 (3.0s)
    Expect(rt.NotifyInteracted(300U) == 1U, "Node 30 completed after restore");
    Expect(rt.StateOf(40U) == MissionObjectiveState::Active, "Join node 40 unlocked");
    Expect(rt.ElapsedSecondsOf(40U) == 0.0, "Newly unlocked SurviveTimer starts at 0.0s");

    // Survive 2.0s -> still active, then 1.5s -> completes SurviveTimer & mission SUCCEEDS!
    Expect(rt.Step(2.0F) == MissionOutcome::InProgress, "SurviveTimer in progress at 2.0s");
    Expect(rt.Step(1.5F) == MissionOutcome::Succeeded,
           "SurviveTimer completes at 3.0s and mission succeeds even with failed optional bonus");
    Expect(rt.StateOf(40U) == MissionObjectiveState::Completed, "Node 40 Completed");
    Expect(rt.CompletedRequiredCount() == rt.TotalRequiredCount() &&
               rt.TotalRequiredCount() == 4U,
           "All 4 required objectives completed");
    Expect(rt.CheckpointMask() == ((1U << 0U) | (1U << 1U) | (1U << 2U) | (1U << 3U)),
           "All 4 required checkpoint bits set (optional bonus bit 5 remains unset)");

    // Replay equivalence check: running the exact same event sequence from saved_cp produces identical final snapshot
    const MissionCheckpointSnapshot final_snap_1 = rt.CaptureCheckpoint();
    auto rt2 = *MissionGraphRuntime::Create(def);
    Expect(rt2.RestoreCheckpoint(saved_cp).has_value(), "Second runtime restores saved_cp");
    (void)rt2.NotifyInteracted(300U);
    (void)rt2.Step(2.0F);
    (void)rt2.Step(1.5F);
    Expect(rt2.CaptureCheckpoint() == final_snap_1,
           "Deterministic replay produces bit-identical MissionCheckpointSnapshot");

    // Optional bonus completion sets its checkpoint bit without prematurely completing mission
    rt2.Reset();
    Expect(rt2.NotifyZoneReached(100U) == 1U, "Reset replay completes root 10");
    Expect(rt2.NotifyOptionalBonusCompleted(500U) == 1U, "Optional bonus 50 completed via NotifyOptionalBonusCompleted");
    Expect(rt2.StateOf(50U) == MissionObjectiveState::Completed &&
               (rt2.CheckpointMask() & (1U << 5U)) != 0U &&
               rt2.Outcome() == MissionOutcome::InProgress,
           "Completed optional bonus sets checkpoint bit 5 while mission remains InProgress");

    // Player defeat & explicit fail condition paths
    rt2.Reset();
    rt2.NotifyPlayerDefeated();
    Expect(rt2.Outcome() == MissionOutcome::Failed &&
               rt2.FailureReason() == MissionFailureReason::PlayerDefeated,
           "NotifyPlayerDefeated transitions mission to Failed(PlayerDefeated)");

    rt2.Reset();
    rt2.NotifyFailConditionTriggered();
    Expect(rt2.Outcome() == MissionOutcome::Failed &&
               rt2.FailureReason() == MissionFailureReason::FailConditionTriggered,
           "NotifyFailConditionTriggered transitions mission to Failed(FailConditionTriggered)");

    Expect(no_heap.Count() == 0U,
           "ZERO heap allocations across Create, Step, Notify*, CaptureCheckpoint, and RestoreCheckpoint");
}

void TestSimultaneousSurviveCompletionAndDeadlineExpiryCheckpointRoundTrip()
{
    // BLOCKING #1 regression: SurviveTimer completes on the exact same Step(dt) tick
    // that a sibling required timed objective expires -> active_phase_ must stay synced
    // so CaptureCheckpoint() -> RestoreCheckpoint() round-trips cleanly!
    MissionGraphDefinition def{};
    (void)def.AddNode(MissionObjectiveNode{
        .id = 1U,
        .kind = MissionObjectiveKind::SurviveTimer,
        .required = true,
        .time_limit_seconds = 2.0F,
        .checkpoint_bit = static_cast<std::uint8_t>(0U),
    });
    (void)def.AddNode(MissionObjectiveNode{
        .id = 2U,
        .kind = MissionObjectiveKind::Interact,
        .target_id = 42U,
        .required = true,
        .time_limit_seconds = 2.0F,
        .checkpoint_bit = static_cast<std::uint8_t>(1U),
    });

    ScopedNoHeapAllocations no_heap;

    auto rt = *MissionGraphRuntime::Create(def);
    Expect(rt.Step(2.0F) == MissionOutcome::Failed &&
               rt.FailureReason() == MissionFailureReason::ObjectiveTimerExpired,
           "Simultaneous SurviveTimer completion + required deadline expiry fails mission");
    Expect(rt.StateOf(1U) == MissionObjectiveState::Completed &&
               rt.StateOf(2U) == MissionObjectiveState::Failed,
           "SurviveTimer node completed while sibling deadline node failed");
    Expect(rt.ActivePhase() == 1U,
           "active_phase_ updated on SurviveTimer completion before failure return");

    const MissionCheckpointSnapshot snap = rt.CaptureCheckpoint();
    auto rt2 = *MissionGraphRuntime::Create(def);
    const auto restore = rt2.RestoreCheckpoint(snap);
    Expect(restore.has_value(),
           "CaptureCheckpoint -> RestoreCheckpoint succeeds after simultaneous completion+expiry");
    Expect(rt2.CaptureCheckpoint() == snap,
           "Restored snapshot is bit-identical after simultaneous completion+expiry");
    Expect(no_heap.Count() == 0U, "Simultaneous completion+expiry test allocates zero heap bytes");
}
} // namespace

int main()
{
    TestGraphValidationRejections();
    TestDiamondDagOptionalBonusTimersCheckpointsAndZeroHeap();
    TestSimultaneousSurviveCompletionAndDeadlineExpiryCheckpointRoundTrip();

    if (g_failures != 0)
    {
        std::cerr << "mission_graph_tests FAILED with " << g_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "mission_graph_tests PASSED\n";
    return 0;
}
