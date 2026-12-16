#include "omega/asset/geometry_ir.h"
#include "omega/gameplay/character_controller.h"
#include "omega/gameplay/npc_ai.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <span>
#include <string_view>

namespace
{
using omega::asset::Float3IR;
using omega::gameplay::CollisionTriangle;
using omega::gameplay::NpcAwareness;
using omega::gameplay::NpcPatrolPlan;
using omega::gameplay::NpcSeesPlayer;
using omega::gameplay::NpcVisionParams;
using omega::gameplay::NpcAwarenessParams;
using omega::gameplay::NpcAwarenessState;
using omega::gameplay::NpcHoldsPositionToAim;
using omega::gameplay::NpcPursuing;
using omega::gameplay::NpcState;
using omega::gameplay::PlanNpcPatrol;
using omega::gameplay::PlanNpcPursuit;
using omega::gameplay::SegmentIntersectsTriangle;
using omega::gameplay::StepNpcAwareness;
using omega::gameplay::StepNpcAwarenessLoop;

int failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (condition)
        return;
    ++failures;
    std::cerr << "FAILED: " << message << '\n';
}

// A wall in the plane x = px spanning y,z in [-50,50] (two triangles as one big
// triangle is enough for the on-axis tests here).
constexpr CollisionTriangle Wall(const float px)
{
    return CollisionTriangle{
        .a = Float3IR{.x = px, .y = -50.0F, .z = -50.0F},
        .b = Float3IR{.x = px, .y = 50.0F, .z = -50.0F},
        .c = Float3IR{.x = px, .y = 0.0F, .z = 50.0F},
    };
}
} // namespace

int main()
{
    // --- SegmentIntersectsTriangle ---
    {
        const CollisionTriangle wall = Wall(0.0F);
        Check(SegmentIntersectsTriangle(Float3IR{.x = -5.0F}, Float3IR{.x = 5.0F}, wall),
            "segment crossing the wall plane inside the triangle intersects");
        Check(!SegmentIntersectsTriangle(
                  Float3IR{.x = -5.0F}, Float3IR{.x = -1.0F}, wall),
            "segment that stops before the plane does not intersect");
        Check(!SegmentIntersectsTriangle(
                  Float3IR{.x = -5.0F, .y = 100.0F, .z = 100.0F},
                  Float3IR{.x = 5.0F, .y = 100.0F, .z = 100.0F}, wall),
            "segment crossing the plane outside the triangle does not intersect");
        Check(!SegmentIntersectsTriangle(
                  Float3IR{.x = -5.0F, .y = 0.0F, .z = 0.0F},
                  Float3IR{.x = -5.0F, .y = 5.0F, .z = 0.0F}, wall),
            "segment parallel to the triangle plane does not intersect");
    }

    // --- Vision cone + range + LOS ---
    {
        const NpcVisionParams params{
            .range = 200.0F, .cos_half_angle = 0.5F, .eye_height = 8.0F};
        const Float3IR npc{.x = 0.0F, .y = 0.0F, .z = 0.0F};
        const Float3IR facing{.x = 1.0F, .y = 0.0F, .z = 0.0F};

        Check(NpcSeesPlayer(npc, facing, Float3IR{.x = 100.0F}, params, {}),
            "player in front, in range, clear -> seen");
        Check(!NpcSeesPlayer(npc, facing, Float3IR{.x = 300.0F}, params, {}),
            "player beyond range -> not seen");
        Check(!NpcSeesPlayer(npc, facing, Float3IR{.x = -100.0F}, params, {}),
            "player behind (outside the facing cone) -> not seen");
        Check(!NpcSeesPlayer(npc, facing, Float3IR{.x = 100.0F, .y = 300.0F}, params, {}),
            "player far off-axis (outside the cone) -> not seen");

        const std::array<CollisionTriangle, 1U> blockers{Wall(50.0F)};
        Check(!NpcSeesPlayer(npc, facing, Float3IR{.x = 100.0F}, params,
                  std::span<const CollisionTriangle>(blockers)),
            "player in cone + range but a wall between -> not seen (occluded)");
        Check(NpcSeesPlayer(npc, facing, Float3IR{.x = 30.0F}, params,
                  std::span<const CollisionTriangle>(blockers)),
            "player in front of the wall (nearer than it) -> still seen");
    }

    // --- Vision: the cone and the LOS ray share ONE origin (the eye) and one
    // target (the player's centre). Each case below is chosen so that it would
    // have come out differently when the cone was judged from the NPC's centre
    // while the ray ran eye -> player + up*eye_height. ---
    {
        const NpcVisionParams params{
            .range = 200.0F, .cos_half_angle = 0.5F, .eye_height = 8.0F};
        // Both characters stand on a floor at z = 0. The kinematic controller's
        // sphere has radius 4, so a grounded centre sits at z = 4 and the top of
        // the character at z = 8; the NPC's eye is therefore at z = 12.
        const Float3IR npc{.x = 0.0F, .y = 0.0F, .z = 4.0F};
        const Float3IR facing{.x = 1.0F, .y = 0.0F, .z = 0.0F};
        const Float3IR player{.x = 60.0F, .y = 0.0F, .z = 4.0F};

        // A lintel: the wall ABOVE a doorway, filling the plane x = 50 from
        // z = 10 upward. Everything below z = 10 is the open doorway.
        const std::array<CollisionTriangle, 1U> lintel{CollisionTriangle{
            .a = Float3IR{.x = 50.0F, .y = -50.0F, .z = 10.0F},
            .b = Float3IR{.x = 50.0F, .y = 50.0F, .z = 10.0F},
            .c = Float3IR{.x = 50.0F, .y = 0.0F, .z = 60.0F}}};
        // eye (z=12) -> player centre (z=4) crosses x = 50 at z ~= 5.3, under
        // the lintel. Aiming at player + up*eye_height instead would run the ray
        // flat at z = 12 -- above the player's own head -- straight into it.
        Check(NpcSeesPlayer(npc, facing, player, params,
                  std::span<const CollisionTriangle>(lintel)),
            "eye->centre sight line passes under a lintel the old eye->raised "
            "ray flew into -> seen");
        // The same lintel must still occlude a line that genuinely runs through
        // it, so the case above is a geometry fix and not a blanket weakening.
        const Float3IR balcony{.x = 60.0F, .y = 0.0F, .z = 30.0F};
        Check(!NpcSeesPlayer(npc, facing, balcony, params,
                  std::span<const CollisionTriangle>(lintel)),
            "a player up on a balcony is still occluded by the same lintel");

        // Cone origin, downward: judged from the eye a target almost underfoot
        // is steeply below the eye-line. From the NPC's centre this same target
        // read as dead ahead (cos = 1). Documented consequence, not an accident.
        Check(!NpcSeesPlayer(npc, facing, Float3IR{.x = 4.0F, .y = 0.0F, .z = 4.0F},
                  params, {}),
            "4 units ahead at the NPC's own height is ~63 deg below the eye-line "
            "-> outside the 60 deg cone");
        Check(NpcSeesPlayer(npc, facing, Float3IR{.x = 10.0F, .y = 0.0F, .z = 4.0F},
                  params, {}),
            "10 units ahead at the same height is inside the eye cone -> seen");

        // Cone origin, upward: the flip runs both ways. This target is outside a
        // cone measured from the centre (cos ~= 0.447) and inside one measured
        // from the higher eye (cos ~= 0.64).
        Check(NpcSeesPlayer(npc, facing, Float3IR{.x = 10.0F, .y = 0.0F, .z = 24.0F},
                  params, {}),
            "target on a ledge above is inside the eye cone (it was outside a "
            "cone measured from the NPC's centre)");

        // Range stayed centre-to-centre: this player is exactly `range` from the
        // NPC's centre but 200.16 from its eye, so an eye-measured range would
        // have rejected it.
        Check(NpcSeesPlayer(npc, facing, Float3IR{.x = 200.0F, .y = 0.0F, .z = 4.0F},
                  params, {}),
            "exactly `range` centre-to-centre is in range (the eye offset grants "
            "no reach)");
        Check(!NpcSeesPlayer(npc, facing, Float3IR{.x = 201.0F, .y = 0.0F, .z = 4.0F},
                  params, {}),
            "one unit past `range` -> not seen");

        // A non-finite eye leaves no usable sighting origin: fail soft to "cannot
        // see" like the other non-finite inputs, rather than letting a NaN angle
        // slip through the cone comparison.
        const NpcVisionParams broken{.range = 200.0F, .cos_half_angle = 0.5F,
            .eye_height = std::numeric_limits<float>::infinity()};
        Check(!NpcSeesPlayer(npc, facing, player, broken, {}),
            "non-finite eye height -> cannot see");
    }

    // --- Awareness transition ---
    {
        Check(StepNpcAwareness(NpcAwareness::Patrol, true) == NpcAwareness::Alerted,
            "Patrol + sees player -> Alerted");
        Check(StepNpcAwareness(NpcAwareness::Patrol, false) == NpcAwareness::Patrol,
            "Patrol + does not see -> Patrol");
        Check(StepNpcAwareness(NpcAwareness::Alerted, false) == NpcAwareness::Alerted,
            "Alerted latches even when the player is lost");
    }

    // --- Patrol planning ---
    {
        const std::array<Float3IR, 2U> waypoints{
            Float3IR{.x = 10.0F, .y = 0.0F, .z = 0.0F},
            Float3IR{.x = 0.0F, .y = 10.0F, .z = 0.0F}};
        const Float3IR def{.x = 1.0F, .y = 0.0F, .z = 0.0F};

        const NpcPatrolPlan moving = PlanNpcPatrol(
            Float3IR{}, std::span<const Float3IR>(waypoints), 0U, 1.0F, def);
        Check(moving.waypoint == 0U && std::abs(moving.move.x - 1.0F) < 1e-4F &&
                  std::abs(moving.move.y) < 1e-4F,
            "away from waypoint 0 -> unit move toward it, index unchanged");
        Check(std::abs(moving.facing.x - moving.move.x) < 1e-6F,
            "facing follows the move direction");

        const NpcPatrolPlan arrived = PlanNpcPatrol(
            Float3IR{.x = 10.0F, .y = 0.0F, .z = 0.0F},
            std::span<const Float3IR>(waypoints), 0U, 1.0F, def);
        Check(arrived.waypoint == 1U,
            "arriving at waypoint 0 advances to waypoint 1");
        Check(arrived.move.x < 0.0F && arrived.move.y > 0.0F,
            "after advancing, moves toward waypoint 1 (-x,+y)");

        const NpcPatrolPlan empty =
            PlanNpcPatrol(Float3IR{}, {}, 0U, 1.0F, def);
        Check(std::abs(empty.move.x) < 1e-6F && std::abs(empty.move.y) < 1e-6F &&
                  empty.facing == def,
            "empty waypoints -> zero move, facing falls back to default");
    }

    // --- Full stealth loop: Patrol -> Alerted -> Chasing -> Searching -> Patrol ---
    {
        const NpcAwarenessParams params{.alerted_seconds = 0.5F,
            .lose_sight_seconds = 2.0F, .search_seconds = 4.0F};
        const Float3IR player{.x = 100.0F, .y = 0.0F, .z = 0.0F};
        constexpr float dt = 0.5F;

        // Patrol -> Alerted on first sight, records last-seen.
        NpcAwarenessState s{};
        s = StepNpcAwarenessLoop(s, true, player, params, dt);
        Check(s.state == NpcState::Alerted && s.has_last_seen &&
                  s.last_seen_player_pos == player,
            "Patrol + sees -> Alerted, last-seen recorded");

        // Alerted -> Chasing after alerted_seconds of continued sight.
        s = StepNpcAwarenessLoop(s, true, player, params, dt); // timer 0.5 >= 0.5
        Check(s.state == NpcState::Chasing, "Alerted -> Chasing after reaction delay");
        Check(NpcPursuing(s.state), "Chasing pursues last-seen");

        // Chasing: lose sight; last-seen frozen; -> Searching after lose_sight_seconds.
        const Float3IR moved{.x = 140.0F, .y = 0.0F, .z = 0.0F};
        s = StepNpcAwarenessLoop(s, false, moved, params, dt); // timer 0.5
        Check(s.state == NpcState::Chasing &&
                  s.last_seen_player_pos == player,
            "Chasing without sight holds, last-seen frozen (not updated while unseen)");
        s = StepNpcAwarenessLoop(s, false, moved, params, dt); // 1.0
        s = StepNpcAwarenessLoop(s, false, moved, params, dt); // 1.5
        s = StepNpcAwarenessLoop(s, false, moved, params, dt); // 2.0 >= 2.0
        Check(s.state == NpcState::Searching, "Chasing -> Searching after losing sight");
        Check(NpcPursuing(s.state), "Searching still pursues last-seen");

        // Searching -> Chasing on re-sight (updates last-seen).
        NpcAwarenessState resight = StepNpcAwarenessLoop(s, true, moved, params, dt);
        Check(resight.state == NpcState::Chasing &&
                  resight.last_seen_player_pos == moved,
            "Searching + re-sight -> Chasing, last-seen updated");

        // Searching -> Patrol after search_seconds without sight.
        NpcAwarenessState give_up = s; // Searching, timer 0
        for (int i = 0; i < 8 && give_up.state == NpcState::Searching; ++i)
            give_up = StepNpcAwarenessLoop(give_up, false, moved, params, dt);
        Check(give_up.state == NpcState::Patrol,
            "Searching -> Patrol after the search times out");
    }

    // --- Pursuit planning ---
    {
        const Float3IR def{.x = 1.0F, .y = 0.0F, .z = 0.0F};
        const NpcPatrolPlan chase = PlanNpcPursuit(
            Float3IR{}, Float3IR{.x = 0.0F, .y = 10.0F, .z = 5.0F}, 1.0F, def);
        Check(std::abs(chase.move.x) < 1e-4F && std::abs(chase.move.y - 1.0F) < 1e-4F &&
                  std::abs(chase.move.z) < 1e-6F,
            "pursuit moves horizontally toward the target, ignoring z");
        const NpcPatrolPlan reached = PlanNpcPursuit(
            Float3IR{.x = 0.0F, .y = 10.0F, .z = 0.0F},
            Float3IR{.x = 0.0F, .y = 10.0F, .z = 40.0F}, 1.0F, def);
        Check(std::abs(reached.move.x) < 1e-6F && std::abs(reached.move.y) < 1e-6F &&
                  reached.facing == def,
            "within arrive radius (horizontally) -> zero move, default facing");
        Check(!NpcPursuing(NpcState::Patrol) && NpcPursuing(NpcState::Chasing),
            "NpcPursuing: Patrol no, Chasing yes");
    }

    // --- Hold position to aim (every state x sight combination) ---
    {
        // In sight + committed -> plant and aim, so the aim ramp can finish
        // before a walking player leaves the cone.
        Check(NpcHoldsPositionToAim(NpcState::Alerted, true),
            "Alerted + sees player -> holds position to aim");
        Check(NpcHoldsPositionToAim(NpcState::Chasing, true),
            "Chasing + sees player -> holds position to aim (shoots, not closes)");

        // Everything else keeps moving.
        Check(!NpcHoldsPositionToAim(NpcState::Chasing, false),
            "Chasing without sight -> moves (pursues the last-seen position)");
        Check(!NpcHoldsPositionToAim(NpcState::Alerted, false),
            "Alerted without sight -> moves");
        Check(!NpcHoldsPositionToAim(NpcState::Searching, true),
            "Searching -> moves even with sight (the loop re-alerts it first)");
        Check(!NpcHoldsPositionToAim(NpcState::Searching, false),
            "Searching without sight -> moves (it must hunt)");
        Check(!NpcHoldsPositionToAim(NpcState::Patrol, true),
            "Patrol -> keeps walking its route even with sight");
        Check(!NpcHoldsPositionToAim(NpcState::Patrol, false),
            "Patrol without sight -> keeps walking its route");
    }

    // Fail-closed vision: NaN gates and overflowing operands never pass the cone.
    {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        const Float3IR npc{};
        const Float3IR facing{.x = 1.0F, .y = 0.0F, .z = 0.0F};
        const Float3IR player{.x = 10.0F, .y = 0.0F, .z = 8.0F};
        NpcVisionParams vision{};
        Check(NpcSeesPlayer(npc, facing, player, vision, {}), "baseline: an in-cone player is seen");
        vision.cos_half_angle = nan;
        Check(!NpcSeesPlayer(npc, facing, player, vision, {}),
            "a NaN cone threshold sees nothing instead of passing every angle");
        vision = NpcVisionParams{};
        vision.range = inf;
        Check(!NpcSeesPlayer(npc, facing, player, vision, {}), "an infinite range sees nothing");
        vision.range = nan;
        Check(!NpcSeesPlayer(npc, facing, player, vision, {}), "a NaN range sees nothing");
        vision = NpcVisionParams{};
        Check(!NpcSeesPlayer(npc, Float3IR{.x = 3.0e38F, .y = 3.0e38F, .z = 3.0e38F}, player,
                  vision, {}),
            "a facing whose squared length overflows sees nothing");
        Check(!NpcSeesPlayer(npc, Float3IR{.x = nan}, player, vision, {}),
            "a NaN facing sees nothing");

        // Intersection with overflowing geometry reports no hit rather than a garbage answer.
        const CollisionTriangle huge{.a = {.x = -3.0e38F, .y = -3.0e38F, .z = 1.0F},
            .b = {.x = 3.0e38F, .y = -3.0e38F, .z = 1.0F},
            .c = {.x = 0.0F, .y = 3.0e38F, .z = 1.0F}};
        Check(!SegmentIntersectsTriangle(
                  Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.0F},
                  Float3IR{.x = 0.0F, .y = 0.0F, .z = 2.0F}, huge),
            "overflowing geometry reports no intersection");
        const CollisionTriangle normal{.a = {.x = -5.0F, .y = -5.0F, .z = 1.0F},
            .b = {.x = 5.0F, .y = -5.0F, .z = 1.0F}, .c = {.x = 0.0F, .y = 5.0F, .z = 1.0F}};
        Check(SegmentIntersectsTriangle(Float3IR{}, Float3IR{.x = 0.0F, .y = 0.0F, .z = 2.0F},
                  normal),
            "a segment crossing a triangle intersects it");
        Check(!SegmentIntersectsTriangle(Float3IR{.x = nan}, Float3IR{.z = 2.0F}, normal),
            "a NaN segment endpoint never intersects");
    }

    // The awareness loop repairs invalid thresholds and corrupt retained time instead of stalling.
    {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        NpcAwarenessParams bad{};
        bad.alerted_seconds = nan;
        bad.lose_sight_seconds = -1.0F;
        bad.search_seconds = std::numeric_limits<float>::infinity();
        NpcAwarenessState state{};
        state = StepNpcAwarenessLoop(state, true, Float3IR{}, bad, 0.1F);
        Check(state.state == NpcState::Alerted, "first sight alerts regardless of thresholds");
        for (int step = 0; step < 20 && state.state == NpcState::Alerted; ++step)
            state = StepNpcAwarenessLoop(state, true, Float3IR{}, bad, 0.1F);
        Check(state.state == NpcState::Chasing,
            "a NaN reaction threshold falls back to the default and still escalates");
        bool searched = false;
        for (int step = 0; step < 100 && !searched; ++step)
        {
            state = StepNpcAwarenessLoop(state, false, Float3IR{}, bad, 0.1F);
            searched = state.state == NpcState::Searching;
        }
        Check(searched, "a negative lose-sight threshold falls back to the default");
        bool patrolled = false;
        for (int step = 0; step < 200 && !patrolled; ++step)
        {
            state = StepNpcAwarenessLoop(state, false, Float3IR{}, bad, 0.1F);
            patrolled = state.state == NpcState::Patrol;
        }
        Check(patrolled, "an infinite search threshold falls back to the default");

        NpcAwarenessState corrupt{};
        corrupt.state = NpcState::Chasing;
        corrupt.timer = nan;
        const auto repaired =
            StepNpcAwarenessLoop(corrupt, false, Float3IR{}, NpcAwarenessParams{}, 0.5F);
        Check(std::isfinite(repaired.timer) && repaired.timer == 0.5F,
            "a NaN retained timer restarts from zero");
    }

    // Planning never produces NaN moves from overflowing or non-finite geometry.
    {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const Float3IR facing{.x = 0.0F, .y = 1.0F, .z = 0.0F};
        const auto far_plan = PlanNpcPursuit(Float3IR{.x = -3.0e38F, .y = 0.0F, .z = 0.0F},
            Float3IR{.x = 3.0e38F, .y = 0.0F, .z = 0.0F}, 1.0F, facing);
        Check(far_plan.move == Float3IR{} && far_plan.facing == facing,
            "an overflowing pursuit distance yields a zero move, not NaN");

        const std::array<Float3IR, 3U> waypoints{
            Float3IR{.x = nan, .y = 0.0F, .z = 0.0F}, Float3IR{.x = 10.0F, .y = 0.0F, .z = 0.0F},
            Float3IR{.x = 20.0F, .y = 0.0F, .z = 0.0F}};
        const auto skip = PlanNpcPatrol(Float3IR{}, waypoints, 0U, 1.0F, facing);
        Check(skip.waypoint == 1U && skip.move.x == 1.0F,
            "a non-finite waypoint is skipped to the next finite one");
        const std::array<Float3IR, 2U> all_bad{Float3IR{.x = nan}, Float3IR{.y = nan}};
        const auto none = PlanNpcPatrol(Float3IR{}, all_bad, 1U, 1.0F, facing);
        Check(none.waypoint == 0U && none.move == Float3IR{},
            "a route with no finite waypoint yields a zero move");
        const auto arrive = PlanNpcPatrol(Float3IR{.x = 10.0F}, waypoints, 1U, 1.0F, facing);
        Check(arrive.waypoint == 2U && arrive.move.x == 1.0F,
            "arrival advances to the next finite waypoint");
        const auto wrap = PlanNpcPatrol(Float3IR{.x = 20.0F}, waypoints, 2U, 1.0F, facing);
        Check(wrap.waypoint == 1U,
            "arrival at the last waypoint wraps past a non-finite entry");
    }

    if (failures != 0)
    {
        std::cerr << failures << " npc-ai test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "npc-ai tests passed\n";
    return EXIT_SUCCESS;
}
