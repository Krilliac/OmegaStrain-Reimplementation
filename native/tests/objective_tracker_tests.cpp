#include "omega/gameplay/mission_data.h"
#include "omega/gameplay/objective_tracker.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <iostream>
#include <string_view>

namespace
{
using omega::gameplay::AdvanceObjectives;
using omega::gameplay::AreObjectivesComplete;
using omega::gameplay::EvaluateMissionOutcome;
using omega::gameplay::FindObjectiveIndex;
using omega::gameplay::InitialObjectiveState;
using omega::gameplay::IsObjectiveComplete;
using omega::gameplay::MissionData;
using omega::gameplay::MissionOutcome;
using omega::gameplay::ObjectiveChoice;
using omega::gameplay::ObjectiveDef;
using omega::gameplay::ObjectiveError;
using omega::gameplay::ObjectiveKind;
using omega::gameplay::ObjectiveState;
using omega::gameplay::ObjectiveStatus;

int failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (condition)
        return;
    ++failures;
    std::cerr << "FAILED: " << message << '\n';
}

// A small synthetic mission: two primaries + one optional.
constexpr std::array<ObjectiveDef, 3U> kSyntheticObjectives{{
    {1U, "one_menu", "one_map", "v1", ObjectiveKind::Primary},
    {2U, "two_menu", "two_map", "", ObjectiveKind::Primary},
    {9U, "opt_menu", "opt_map", "", ObjectiveKind::Optional},
}};
constexpr MissionData kSynthetic{
    .label = "TEST",
    .objectives = kSyntheticObjectives,
};

// A mission whose objective list is empty -- the shape a level that failed to
// load would present. It must never read as a mission win.
constexpr MissionData kEmptyMission{
    .label = "EMPTY",
    .objectives = {},
};

// A mission with nothing but an optional objective: no primary exists, so no
// amount of optional progress can decide it.
constexpr std::array<ObjectiveDef, 1U> kOptionalOnlyObjectives{{
    {5U, "opt_only_menu", "opt_only_map", "", ObjectiveKind::Optional},
}};
constexpr MissionData kOptionalOnly{
    .label = "OPTONLY",
    .objectives = kOptionalOnlyObjectives,
};

[[nodiscard]] ObjectiveState Apply(const MissionData& mission, ObjectiveState state,
    const ObjectiveChoice choice, const std::uint16_t id)
{
    const auto step = AdvanceObjectives(mission, state, {choice, id});
    Check(step.has_value(), "expected a successful transition");
    return step ? step->state : state;
}
} // namespace

int main()
{
    const MissionData& mission = kSynthetic;

    // Initial state: all inactive, count matches.
    ObjectiveState state = InitialObjectiveState(mission);
    Check(state.count == 3U, "initial state has one slot per objective");
    Check(state.status[0] == ObjectiveStatus::Inactive &&
              state.status[1] == ObjectiveStatus::Inactive &&
              state.status[2] == ObjectiveStatus::Inactive,
        "initial objectives are inactive");
    Check(!AreObjectivesComplete(mission, state),
        "an all-inactive mission is not complete");

    // FindObjectiveIndex.
    Check(FindObjectiveIndex(mission, 2U).value_or(99U) == 1U,
        "find returns the objective's slot index");
    Check(!FindObjectiveIndex(mission, 42U).has_value(),
        "find fails for an unknown id");

    // Unknown id is rejected.
    {
        const auto unknown = AdvanceObjectives(mission, state, {ObjectiveChoice::Add, 42U});
        Check(!unknown.has_value() && unknown.error() == ObjectiveError::UnknownObjective,
            "add of an unknown objective is rejected");
    }

    // Pass/Fail on an inactive objective is an invalid transition.
    {
        const auto bad_pass = AdvanceObjectives(mission, state, {ObjectiveChoice::Pass, 1U});
        Check(!bad_pass.has_value() && bad_pass.error() == ObjectiveError::InvalidTransition,
            "pass on an inactive objective is invalid");
        const auto bad_fail = AdvanceObjectives(mission, state, {ObjectiveChoice::Fail, 1U});
        Check(!bad_fail.has_value() && bad_fail.error() == ObjectiveError::InvalidTransition,
            "fail on an inactive objective is invalid");
    }

    // Add: Inactive -> Active, emits hud/map/voice from the def.
    {
        const auto step = AdvanceObjectives(mission, state, {ObjectiveChoice::Add, 1U});
        Check(step.has_value(), "add succeeds");
        Check(step->state.status[0] == ObjectiveStatus::Active, "add activates the objective");
        Check(step->hud_add == "one_menu" && step->map_add == "one_map" &&
                  step->voice_cue == "v1",
            "add emits the objective's hud/map/voice");
        Check(step->hud_remove.empty() && step->map_remove.empty(),
            "add emits no removals");
        state = step->state;
    }

    // Idempotent add on an active objective: no effects.
    {
        const auto step = AdvanceObjectives(mission, state, {ObjectiveChoice::Add, 1U});
        Check(step.has_value() && step->state == state &&
                  step->hud_add.empty() && step->voice_cue.empty(),
            "re-adding an active objective is an idempotent no-effect success");
    }

    // Check is a pure query: no mutation, no effects.
    {
        const auto step = AdvanceObjectives(mission, state, {ObjectiveChoice::Check, 1U});
        Check(step.has_value() && step->state == state && step->hud_add.empty() &&
                  step->hud_remove.empty() && step->voice_cue.empty(),
            "check does not mutate or emit");
    }

    // Pass: Active -> Complete, emits removals + completion voice.
    {
        const auto step = AdvanceObjectives(mission, state, {ObjectiveChoice::Pass, 1U});
        Check(step.has_value(), "pass succeeds");
        Check(step->state.status[0] == ObjectiveStatus::Complete, "pass completes the objective");
        Check(step->hud_remove == "one_menu" && step->map_remove == "one_map",
            "pass emits the objective's hud/map removal");
        state = step->state;
    }
    Check(IsObjectiveComplete(mission, state, 1U), "objective 1 reads complete");
    Check(!IsObjectiveComplete(mission, state, 2U), "objective 2 is not complete");

    // Idempotent pass on a complete objective.
    {
        const auto repass = AdvanceObjectives(mission, state, {ObjectiveChoice::Pass, 1U});
        Check(repass.has_value() && repass->state == state,
            "re-passing a complete objective is idempotent");
    }

    // Not complete while primary #2 is still inactive... activate + complete it.
    Check(!AreObjectivesComplete(mission, state),
        "mission incomplete while a primary is still inactive");
    state = Apply(mission, state, ObjectiveChoice::Add, 2U);
    Check(!AreObjectivesComplete(mission, state),
        "mission incomplete while primary #2 is active");
    state = Apply(mission, state, ObjectiveChoice::Pass, 2U);
    Check(AreObjectivesComplete(mission, state),
        "mission complete once every primary objective is complete");

    // The optional objective's state does not affect primary completion.
    state = Apply(mission, state, ObjectiveChoice::Add, 9U);
    Check(AreObjectivesComplete(mission, state),
        "an active optional objective does not block completion");

    // Fail path: fail the optional; primaries still complete.
    {
        const auto step = AdvanceObjectives(mission, state, {ObjectiveChoice::Fail, 9U});
        Check(step.has_value() && step->state.status[2] == ObjectiveStatus::Failed,
            "fail marks the objective failed");
        Check(step->hud_remove == "opt_menu" && step->voice_cue.empty(),
            "fail emits hud/map removal and no voice");
        state = step->state;
    }
    Check(AreObjectivesComplete(mission, state),
        "a failed optional does not block primary completion");

    // A failed PRIMARY blocks completion.
    {
        ObjectiveState s = InitialObjectiveState(mission);
        s = Apply(mission, s, ObjectiveChoice::Add, 1U);
        s = Apply(mission, s, ObjectiveChoice::Pass, 1U);
        s = Apply(mission, s, ObjectiveChoice::Add, 2U);
        const auto step = AdvanceObjectives(mission, s, {ObjectiveChoice::Fail, 2U});
        Check(step.has_value(), "fail a primary succeeds");
        Check(!AreObjectivesComplete(mission, step->state),
            "a failed primary blocks mission completion");
    }

    // Remove: any -> Inactive, idempotent when already inactive.
    {
        ObjectiveState s = InitialObjectiveState(mission);
        s = Apply(mission, s, ObjectiveChoice::Add, 1U);
        const auto removed = AdvanceObjectives(mission, s, {ObjectiveChoice::Remove, 1U});
        Check(removed.has_value() && removed->state.status[0] == ObjectiveStatus::Inactive &&
                  removed->hud_remove == "one_menu",
            "remove deactivates and emits removal");
        if (removed.has_value())
        {
            const auto removed_again =
                AdvanceObjectives(mission, removed->state, {ObjectiveChoice::Remove, 1U});
            Check(removed_again.has_value() && removed_again->state == removed->state,
                "removing an inactive objective is idempotent");
        }
    }

    // State/mission mismatch is rejected.
    {
        ObjectiveState mismatched = state;
        mismatched.count = 99U;
        const auto res = AdvanceObjectives(mission, mismatched, {ObjectiveChoice::Check, 1U});
        Check(!res.has_value() && res.error() == ObjectiveError::StateMissionMismatch,
            "a state/mission count mismatch is rejected");
        Check(!IsObjectiveComplete(mission, mismatched, 1U),
            "IsObjectiveComplete rejects a state/mission count mismatch");
    }

    // --- Mission outcome, derived from the objective set ---------------------
    static_assert(noexcept(EvaluateMissionOutcome(kSynthetic, ObjectiveState{})),
        "EvaluateMissionOutcome is noexcept");

    // THE TRAP: an empty objective set is in progress, never a vacuous win --
    // a level that failed to load must not report success.
    {
        const ObjectiveState empty_state = InitialObjectiveState(kEmptyMission);
        Check(empty_state.count == 0U, "an empty mission has no objective slots");
        Check(EvaluateMissionOutcome(kEmptyMission, empty_state) ==
                  MissionOutcome::InProgress,
            "an empty objective set is in progress, NOT succeeded");
    }

    // A mission with no primary objective cannot be won, however much of its
    // optional content is complete.
    {
        ObjectiveState s = InitialObjectiveState(kOptionalOnly);
        Check(EvaluateMissionOutcome(kOptionalOnly, s) == MissionOutcome::InProgress,
            "an untouched optional-only mission is in progress");
        s = Apply(kOptionalOnly, s, ObjectiveChoice::Add, 5U);
        s = Apply(kOptionalOnly, s, ObjectiveChoice::Pass, 5U);
        Check(s.status[0] == ObjectiveStatus::Complete, "the optional completed");
        Check(EvaluateMissionOutcome(kOptionalOnly, s) == MissionOutcome::InProgress,
            "a mission with no primary objective is never succeeded");
    }

    // A completed SECONDARY alone is not success: the primaries still decide.
    {
        ObjectiveState s = InitialObjectiveState(mission);
        Check(EvaluateMissionOutcome(mission, s) == MissionOutcome::InProgress,
            "an all-inactive mission is in progress");
        s = Apply(mission, s, ObjectiveChoice::Add, 9U);
        s = Apply(mission, s, ObjectiveChoice::Pass, 9U);
        Check(EvaluateMissionOutcome(mission, s) == MissionOutcome::InProgress,
            "a completed optional objective alone is not mission success");
    }

    // Mixed active/complete primaries are still in progress; all complete wins.
    {
        ObjectiveState s = InitialObjectiveState(mission);
        s = Apply(mission, s, ObjectiveChoice::Add, 1U);
        s = Apply(mission, s, ObjectiveChoice::Pass, 1U);
        s = Apply(mission, s, ObjectiveChoice::Add, 2U);
        Check(EvaluateMissionOutcome(mission, s) == MissionOutcome::InProgress,
            "one primary complete and one still active is in progress");
        s = Apply(mission, s, ObjectiveChoice::Pass, 2U);
        Check(EvaluateMissionOutcome(mission, s) == MissionOutcome::Succeeded,
            "every primary complete is mission success");

        // The optional objective does not gate that success, in any status.
        ObjectiveState with_optional = Apply(mission, s, ObjectiveChoice::Add, 9U);
        Check(EvaluateMissionOutcome(mission, with_optional) == MissionOutcome::Succeeded,
            "an active optional does not block success");
        with_optional = Apply(mission, with_optional, ObjectiveChoice::Fail, 9U);
        Check(with_optional.status[2] == ObjectiveStatus::Failed, "the optional failed");
        Check(EvaluateMissionOutcome(mission, with_optional) == MissionOutcome::Succeeded,
            "a FAILED optional does not fail the mission");
    }

    // Failure dominates: one failed primary is a failed mission even when every
    // other primary completed -- and regardless of which slot failed.
    {
        ObjectiveState late = InitialObjectiveState(mission);
        late = Apply(mission, late, ObjectiveChoice::Add, 1U);
        late = Apply(mission, late, ObjectiveChoice::Pass, 1U);
        late = Apply(mission, late, ObjectiveChoice::Add, 2U);
        late = Apply(mission, late, ObjectiveChoice::Fail, 2U);
        Check(late.status[0] == ObjectiveStatus::Complete &&
                  late.status[1] == ObjectiveStatus::Failed,
            "primary 1 complete, primary 2 failed");
        Check(EvaluateMissionOutcome(mission, late) == MissionOutcome::Failed,
            "a failed primary fails the mission even though the other completed");

        ObjectiveState early = InitialObjectiveState(mission);
        early = Apply(mission, early, ObjectiveChoice::Add, 1U);
        early = Apply(mission, early, ObjectiveChoice::Fail, 1U);
        early = Apply(mission, early, ObjectiveChoice::Add, 2U);
        early = Apply(mission, early, ObjectiveChoice::Pass, 2U);
        Check(early.status[0] == ObjectiveStatus::Failed &&
                  early.status[1] == ObjectiveStatus::Complete,
            "primary 1 failed, primary 2 complete");
        Check(EvaluateMissionOutcome(mission, early) == MissionOutcome::Failed,
            "failure dominates regardless of which primary slot failed");
        Check(!AreObjectivesComplete(mission, early),
            "a failed primary is not 'objectives complete' either");
    }

    // Fail-soft: a state that does not describe this mission decides nothing.
    {
        ObjectiveState mismatched = InitialObjectiveState(mission);
        mismatched.count = 99U;
        Check(EvaluateMissionOutcome(mission, mismatched) == MissionOutcome::InProgress,
            "a state/mission count mismatch reads in progress, never a win");
    }

    // Determinism: the same sequence yields identical snapshots.
    {
        ObjectiveState a = InitialObjectiveState(mission);
        ObjectiveState b = InitialObjectiveState(mission);
        for (const std::uint16_t id : {std::uint16_t{1U}, std::uint16_t{2U}})
        {
            a = Apply(mission, a, ObjectiveChoice::Add, id);
            b = Apply(mission, b, ObjectiveChoice::Add, id);
        }
        Check(a == b, "identical event sequences produce identical state snapshots");
    }

    // An invalid mission is rejected, never silently truncated or first-match resolved.
    {
        static constexpr std::array<ObjectiveDef, 33U> kTooMany = [] {
            std::array<ObjectiveDef, 33U> defs{};
            for (std::size_t index = 0U; index < defs.size(); ++index)
                defs[index].id = static_cast<std::uint16_t>(index + 1U);
            return defs;
        }();
        static constexpr MissionData too_many{.label = "TOO_MANY", .objectives = kTooMany};
        Check(!omega::gameplay::IsMissionDataValid(too_many),
            "a mission above the objective capacity is invalid");
        Check(InitialObjectiveState(too_many).count == 0U,
            "an over-capacity mission yields an empty state, not a truncated one");
        Check(!FindObjectiveIndex(too_many, 33U).has_value() &&
                  !FindObjectiveIndex(too_many, 1U).has_value(),
            "an over-capacity mission resolves no objective");
        const auto too_many_step = AdvanceObjectives(
            too_many, InitialObjectiveState(too_many), {ObjectiveChoice::Add, 1U});
        Check(!too_many_step && too_many_step.error() == ObjectiveError::InvalidMission,
            "advancing an over-capacity mission is rejected as InvalidMission");
        Check(EvaluateMissionOutcome(too_many, InitialObjectiveState(too_many)) ==
                      MissionOutcome::InProgress &&
                  !AreObjectivesComplete(too_many, InitialObjectiveState(too_many)),
            "an over-capacity mission never reads complete or succeeded");

        static constexpr std::array<ObjectiveDef, 32U> kAtCapacity = [] {
            std::array<ObjectiveDef, 32U> defs{};
            for (std::size_t index = 0U; index < defs.size(); ++index)
                defs[index].id = static_cast<std::uint16_t>(index + 1U);
            return defs;
        }();
        static constexpr MissionData at_capacity{.label = "FULL", .objectives = kAtCapacity};
        Check(omega::gameplay::IsMissionDataValid(at_capacity) &&
                  InitialObjectiveState(at_capacity).count == 32U,
            "exactly kMaxMissionObjectives objectives is valid");

        static constexpr std::array<ObjectiveDef, 2U> kDuplicate{{
            {7U, "a_menu", "a_map", "", ObjectiveKind::Primary},
            {7U, "b_menu", "b_map", "", ObjectiveKind::Primary},
        }};
        static constexpr MissionData duplicate{.label = "DUP", .objectives = kDuplicate};
        Check(!omega::gameplay::IsMissionDataValid(duplicate),
            "duplicate objective ids make a mission invalid");
        const auto dup_step = AdvanceObjectives(
            duplicate, InitialObjectiveState(duplicate), {ObjectiveChoice::Add, 7U});
        Check(!dup_step && dup_step.error() == ObjectiveError::InvalidMission,
            "a duplicate-id mission cannot silently act on its first match");
        Check(EvaluateMissionOutcome(duplicate, InitialObjectiveState(duplicate)) ==
                  MissionOutcome::InProgress,
            "a duplicate-id mission reads in progress");
    }

    if (failures != 0)
    {
        std::cerr << failures << " objective tracker test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "objective tracker tests passed\n";
    return EXIT_SUCCESS;
}
