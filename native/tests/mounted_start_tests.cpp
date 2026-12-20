#include "mounted_start.h"
#include "mounted_ground.h"
#include "omega/gameplay/spatial_bvh.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
using omega::asset::Float3IR;
using omega::gameplay::CollisionTriangle;
using omega::gameplay::SpatialBvh;

// Project-authored geometry and positions only; these tests claim no retail
// navigation or spawn semantics. Z is up and the player sphere radius is two.
struct Node final { Float3IR position; };
struct Actor final { Float3IR position; };
constexpr float kRadius = 2.0F;
constexpr Float3IR kLedgeStart{0.0F, 0.0F, 22.05F};
constexpr Float3IR kFloorStart{0.0F, 0.0F, 2.05F};
constexpr std::array<Node, 4> kFloorNodes{{
    {{12.0F, 0.0F, 0.0F}}, {{16.0F, 8.0F, 0.0F}},
    {{-12.0F, 0.0F, 0.0F}}, {{-16.0F, -8.0F, 0.0F}},
}};
constexpr std::array<Actor, 0> kNoActors{};
int failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

bool Near(const float a, const float b)
{
    return std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= 0.001F;
}

void AddQuad(std::vector<CollisionTriangle>& triangles, const Float3IR a,
    const Float3IR b, const Float3IR c, const Float3IR d)
{
    triangles.push_back({a, b, c});
    triangles.push_back({a, c, d});
}

SpatialBvh MakeRoom(const bool floor = true, const bool low_ceiling = false,
    const float extent = 40.0F)
{
    std::vector<CollisionTriangle> triangles;
    if (floor)
        AddQuad(triangles, {-extent, -extent, 0.0F}, {extent, -extent, 0.0F},
            {extent, extent, 0.0F}, {-extent, extent, 0.0F});
    // Four-unit-wide ledge: the center ray hits, but the four-unit support
    // ring is outside the ledge and cannot reach the floor twenty units below.
    AddQuad(triangles, {-2.0F, -2.0F, 20.0F}, {2.0F, -2.0F, 20.0F},
        {2.0F, 2.0F, 20.0F}, {-2.0F, 2.0F, 20.0F});
    AddQuad(triangles, {-extent, -extent, 0.0F}, {-extent, extent, 0.0F},
        {-extent, extent, 40.0F}, {-extent, -extent, 40.0F});
    AddQuad(triangles, {extent, extent, 0.0F}, {extent, -extent, 0.0F},
        {extent, -extent, 40.0F}, {extent, extent, 40.0F});
    AddQuad(triangles, {-extent, extent, 0.0F}, {extent, extent, 0.0F},
        {extent, extent, 40.0F}, {-extent, extent, 40.0F});
    AddQuad(triangles, {extent, -extent, 0.0F}, {-extent, -extent, 0.0F},
        {-extent, -extent, 40.0F}, {extent, -extent, 40.0F});
    if (low_ceiling)
        AddQuad(triangles, {-extent, -extent, 3.0F}, {-extent, extent, 3.0F},
            {extent, extent, 3.0F}, {extent, -extent, 3.0F});
    auto built = omega::gameplay::BuildSpatialBvh(triangles);
    Check(built.has_value(), "synthetic room collision builds successfully");
    return built ? std::move(*built) : SpatialBvh{};
}

template<class Nodes, class Actors>
std::optional<Float3IR> Find(const SpatialBvh& bvh, const Float3IR original,
    const Nodes& nodes, const Actors& actors)
{
    return omega::app::FindSupportedMountedStart(
        bvh, original, nodes, actors, kRadius, 0.5F);
}

bool IsFloorCandidate(const std::optional<Float3IR>& result)
{
    return result && Near(result->z, 2.05F) &&
        std::any_of(kFloorNodes.begin(), kFloorNodes.end(), [&](const Node& node) {
            return Near(result->x, node.position.x) && Near(result->y, node.position.y);
        });
}

void TestLowerWalkCandidates()
{
    const auto room = MakeRoom();
    using omega::app::TryLowerMountedStart;
    std::vector<float> seen;
    const auto visit = [&](const Float3IR& p) {
        Check(Near(p.z, kFloorStart.z), "lower candidates are projected onto the floor");
        seen.push_back(p.x);
        return p.x < 0.0F;
    };
    Check(TryLowerMountedStart(room, kLedgeStart, kFloorNodes, kNoActors, kRadius, 0.7F, visit) &&
            seen == std::vector<float>{12.0F, -12.0F},
        "try the nearest points in source order and stop on success");
    seen.clear();
    const std::array<Actor, 1> occupied{{{{12.0F, 0.0F, 2.0F}}}};
    Check(TryLowerMountedStart(room, kLedgeStart, kFloorNodes, occupied, kRadius, 0.7F, visit) &&
            seen == std::vector<float>{-12.0F}, "a nearby actor disqualifies a candidate");
    seen.clear();
    Check(!TryLowerMountedStart(room, kFloorStart, kFloorNodes, kNoActors, kRadius, 0.7F, visit) &&
            !TryLowerMountedStart(MakeRoom(true, true), kLedgeStart, kFloorNodes,
                kNoActors, kRadius, 0.7F, visit) &&
            !TryLowerMountedStart(MakeRoom(false), kLedgeStart, kFloorNodes,
                kNoActors, kRadius, 0.7F, visit) && seen.empty(),
        "the same floor, a low ceiling or a missing floor never reaches the controller");
    std::vector<Node> nodes;
    for (int x = 19; x >= 10; --x)
        nodes.push_back({{static_cast<float>(x), 0.0F, 0.0F}});
    Check(!TryLowerMountedStart(room, kLedgeStart, nodes, kNoActors, kRadius, 0.7F, visit) &&
            seen == std::vector<float>{10, 11, 12, 13, 14, 15, 16, 17},
        "only eight nearest candidates reach the walk trial even in reverse input order");
    seen.clear();
    nodes.assign(2048U, Node{{std::numeric_limits<float>::quiet_NaN(), 0, 0}});
    nodes.push_back(kFloorNodes[2]);
    Check(!TryLowerMountedStart(room, kLedgeStart, nodes, kNoActors, kRadius, 0.7F, visit) &&
            seen.empty(), "invalid entries and nodes beyond the retained range are ignored");
}

void TestRawFloorNodesRecoverFromHighLedge()
{
    const auto bvh = MakeRoom();
    const auto center_hit = bvh.Raycast(kLedgeStart, {0.0F, 0.0F, -1.0F}, 6.0F);
    Check(center_hit && Near(center_hit->distance, 2.05F),
        "fixture initial center ray hits the high ledge");
    Check(!bvh.Raycast({4.0F, 0.0F, 24.05F}, {0.0F, 0.0F, -1.0F}, 6.0F),
        "fixture high ledge has no support at the four-unit ring");
    const auto result = Find(bvh, kLedgeStart, kFloorNodes, kNoActors);
    Check(IsFloorCandidate(result),
        "raw floor node positions recover a supported center below the high ledge");
    for (int repeat = 0; repeat < 8; ++repeat)
        Check(Find(bvh, kLedgeStart, kFloorNodes, kNoActors) == result,
            "identical room and inputs choose a deterministic start");
}

void TestSupportedRoomFloorIsPreserved()
{
    const auto bvh = MakeRoom();
    Check(!Find(bvh, kFloorStart, kFloorNodes, kNoActors),
        "a supported floor inside a room preserves the original start");
    constexpr Float3IR away_from_center{8.0F, -6.0F, 2.05F};
    Check(!Find(bvh, away_from_center, kFloorNodes, kNoActors),
        "a supported off-center room floor preserves the original start");
}

void TestEmptyAndMalformedNodes()
{
    const auto bvh = MakeRoom();
    const std::array<Node, 0> empty{};
    Check(!Find(bvh, kLedgeStart, empty, kNoActors),
        "an unsupported start has no alternate with empty nodes");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float infinity = std::numeric_limits<float>::infinity();
    const std::array<Node, 4> malformed{{
        {{nan, 0.0F, 0.0F}}, {{0.0F, infinity, 0.0F}},
        {{12.0F, 0.0F, nan}}, {{0.0F, 0.0F, -infinity}},
    }};
    Check(!Find(bvh, kLedgeStart, malformed, kNoActors),
        "nonfinite node coordinates cannot produce an alternate start");
    std::vector<Node> mixed(malformed.begin(), malformed.end());
    mixed.insert(mixed.end(), kFloorNodes.begin(), kFloorNodes.end());
    Check(IsFloorCandidate(Find(bvh, kLedgeStart, mixed, kNoActors)),
        "malformed nodes do not hide valid raw floor candidates");
}

void TestFloorHeadroomDistanceAndActorGuards()
{
    Check(!Find(MakeRoom(false), kLedgeStart, kFloorNodes, kNoActors),
        "nodes without floor beneath them are rejected");
    Check(!Find(MakeRoom(true, true), kLedgeStart, kFloorNodes, kNoActors),
        "floor nodes under a three-unit ceiling cannot fit a radius-two player");
    const auto room = MakeRoom();
    std::array<Actor, kFloorNodes.size()> nearby_actors{};
    for (std::size_t i = 0; i < nearby_actors.size(); ++i)
        nearby_actors[i].position = {kFloorNodes[i].position.x,
            kFloorNodes[i].position.y + 11.5F, 2.05F};
    Check(!Find(room, kLedgeStart, kFloorNodes, nearby_actors),
        "every candidate within twelve units of an actor is rejected");
    const std::array<Actor, 1> distant_actor{{{{100.0F, 100.0F, 2.05F}}}};
    Check(IsFloorCandidate(Find(room, kLedgeStart, kFloorNodes, distant_actor)),
        "an actor far from all candidates does not block recovery");
    Check(!Find(SpatialBvh{}, kLedgeStart, kFloorNodes, kNoActors),
        "an empty collision world cannot support a mounted start");
}

void TestFarSupportedCandidatesAreNotPickedUp()
{
    // Two distant copies of the successful room ensure distance is the only
    // reason these otherwise usable candidates cannot be selected.
    const auto room = MakeRoom();
    std::vector<CollisionTriangle> triangles;
    std::vector<Node> nodes;
    for (const float shift : {-160.0F, 160.0F})
    {
        for (auto triangle : room.triangles())
        {
            triangle.a.x += shift;
            triangle.b.x += shift;
            triangle.c.x += shift;
            triangles.push_back(triangle);
        }
        for (auto node : kFloorNodes)
        {
            node.position.x += shift;
            nodes.push_back(node);
        }
    }
    auto built = omega::gameplay::BuildSpatialBvh(triangles);
    Check(built.has_value(), "distant supported room fixtures build successfully");
    if (!built)
        return;
    Check(Find(*built, {-160.0F, 0.0F, 22.05F}, nodes, kNoActors).has_value(),
        "distant candidates are usable when the original is in their room");
    Check(!Find(*built, kLedgeStart, nodes, kNoActors),
        "supported candidates beyond 128 units cannot relocate the start");
}

omega::gameplay::CharacterControllerParams GroundParams()
{
    omega::gameplay::CharacterControllerParams params;
    params.radius = kRadius;
    params.gravity = 30.0F;
    params.move_speed = 24.0F;
    params.jump_speed = 10.0F;
    return params;
}

SpatialBvh MakeSlope(const float gradient = 0.1F, const float end_y = 40.0F)
{
    std::vector<CollisionTriangle> triangles;
    AddQuad(triangles, {-40.0F, -40.0F, 40.0F * gradient},
        {40.0F, -40.0F, 40.0F * gradient},
        {40.0F, end_y, -end_y * gradient},
        {-40.0F, end_y, -end_y * gradient});
    auto built = omega::gameplay::BuildSpatialBvh(triangles);
    Check(built.has_value(), "authored downhill slope builds successfully");
    return built ? std::move(*built) : SpatialBvh{};
}

void TestDownhillContactAndJump()
{
    const auto bvh = MakeSlope();
    const auto params = GroundParams();
    const omega::gameplay::CharacterInput moving{{0.0F, 1.0F, 0.0F}, false};
    // A sphere tangent to z=-0.1*y has this center height at y=0.
    omega::gameplay::CharacterState state{
        {0.0F, 0.0F, kRadius * std::sqrt(1.01F)}, {}, true};
    constexpr float dt = 1.0F / 60.0F;
    const auto uncorrected = omega::gameplay::StepCharacter(
        state, moving, params, bvh.triangles(), dt);
    Check(!uncorrected.grounded,
        "fixture reproduces lost ground contact on the first raw downhill step");
    for (int step = 0; step < 24; ++step)
    {
        const auto raw = omega::gameplay::StepCharacter(
            state, moving, params, bvh.triangles(), dt);
        const auto corrected = omega::app::KeepMountedGroundContact(
            bvh, state, raw, moving, params, bvh.triangles());
        Check(corrected.grounded, "each of 24 downhill steps retains grounded contact");
        Check(Near(corrected.position.x, raw.position.x) &&
            Near(corrected.position.y, raw.position.y),
            "ground contact correction preserves horizontal movement");
        Check(corrected.position.y - state.position.y > 0.39F &&
            corrected.position.y - state.position.y < 0.41F,
            "downhill movement advances smoothly at the requested speed");
        Check(corrected.position.z < state.position.z &&
            state.position.z - corrected.position.z < 0.075F,
            "each downhill step descends smoothly without a fall-sized snap");
        Check(std::fabs(corrected.position.z + 0.1F * corrected.position.y -
            kRadius * std::sqrt(1.01F)) < 0.025F,
            "downhill sphere stays close to analytic slope contact height");
        Check(Near(corrected.velocity.z, 0.0F),
            "retained contact cancels downward velocity");
        state = corrected;
    }
    auto jumping = moving;
    jumping.jump_requested = true;
    const auto launched = omega::gameplay::StepCharacter(
        state, jumping, params, bvh.triangles(), dt);
    const auto corrected_jump = omega::app::KeepMountedGroundContact(
        bvh, state, launched, jumping, params, bvh.triangles());
    Check(!launched.grounded && launched.velocity.z > 9.0F &&
        launched.position.z > state.position.z,
        "jump launches immediately from retained downhill contact");
    Check(corrected_jump == launched, "contact correction preserves the entire jump state");
}

void TestGroundContactGuards()
{
    const auto bvh = MakeSlope();
    const auto params = GroundParams();
    const omega::gameplay::CharacterInput moving{{0.0F, 1.0F, 0.0F}, false};
    const omega::gameplay::CharacterState before{
        {0.0F, 0.0F, kRadius * std::sqrt(1.01F)}, {}, true};
    const auto stepped = omega::gameplay::StepCharacter(
        before, moving, params, bvh.triangles(), 1.0F / 60.0F);
    Check(omega::app::KeepMountedGroundContact(
        bvh, before, stepped, moving, params, bvh.triangles()).grounded,
        "guard fixture is eligible for downhill correction");
    auto airborne = before;
    airborne.grounded = false;
    Check(omega::app::KeepMountedGroundContact(
        bvh, airborne, stepped, moving, params, bvh.triangles()) == stepped,
        "a previously airborne character cannot acquire synthetic landing");
    Check(omega::app::KeepMountedGroundContact(
        bvh, before, stepped, {}, params, bvh.triangles()) == stepped,
        "idle input cannot acquire ground contact");
    auto jumping = moving;
    jumping.jump_requested = true;
    Check(omega::app::KeepMountedGroundContact(
        bvh, before, stepped, jumping, params, bvh.triangles()) == stepped,
        "jump request prevents snapping even with descending stepped state");
    auto ascending = stepped;
    ascending.velocity.z = 1.0F;
    Check(omega::app::KeepMountedGroundContact(
        bvh, before, ascending, moving, params, bvh.triangles()) == ascending,
        "ascending velocity cannot be snapped to ground");
    auto fall = before;
    fall.position.z += 1.0F;
    Check(omega::app::KeepMountedGroundContact(
        bvh, fall, stepped, moving, params, bvh.triangles()) == stepped,
        "a real fall from above cannot acquire synthetic landing");
    auto short_move = stepped;
    short_move.position.y = 0.01F;
    Check(omega::app::KeepMountedGroundContact(
        bvh, before, short_move, moving, params, bvh.triangles()) == short_move,
        "horizontal displacement also limits allowable downward correction");
    auto invalid_params = params;
    invalid_params.radius = std::numeric_limits<float>::quiet_NaN();
    Check(omega::app::KeepMountedGroundContact(
        bvh, before, stepped, moving, invalid_params, bvh.triangles()) == stepped,
        "nonfinite radius cannot produce ground contact");
    auto invalid_before = before;
    invalid_before.position.z = std::numeric_limits<float>::infinity();
    Check(omega::app::KeepMountedGroundContact(
        bvh, invalid_before, stepped, moving, params, bvh.triangles()) == stepped,
        "nonfinite prior position cannot produce ground contact");
    auto invalid_input = moving;
    invalid_input.move.y = std::numeric_limits<float>::infinity();
    Check(omega::app::KeepMountedGroundContact(
        bvh, before, stepped, invalid_input, params, bvh.triangles()) == stepped,
        "nonfinite movement cannot produce ground contact");
    auto restrictive_params = params;
    restrictive_params.walkable_normal_dot = 0.9999F;
    Check(omega::app::KeepMountedGroundContact(
        bvh, before, stepped, moving, restrictive_params, bvh.triangles()) == stepped,
        "contact respects a stricter caller walkable-normal threshold");
    auto other_up = params;
    other_up.up = {0.0F, 1.0F, 0.0F};
    Check(omega::app::KeepMountedGroundContact(
        bvh, before, stepped, moving, other_up, bvh.triangles()) == stepped,
        "mounted Z-up correction does not change another up-axis controller");
    Check(omega::app::KeepMountedGroundContact(
        SpatialBvh{}, before, stepped, moving, params, {}) == stepped,
        "empty geometry cannot produce ground contact");
    const auto cliff = MakeSlope(0.1F, 0.2F);
    Check(!cliff.Raycast(stepped.position, {0.0F, 0.0F, -1.0F}, 4.0F),
        "cliff fixture lacks support directly below the stepped center");
    Check(omega::app::KeepMountedGroundContact(
        cliff, before, stepped, moving, params, cliff.triangles()) == stepped,
        "a nearby cliff edge cannot bridge missing center support");
    // The center is over a narrow crack; triangle edges remain within the sphere.
    std::vector<CollisionTriangle> crack_triangles;
    for (const auto& bounds : {std::pair{-40.0F, -0.25F}, std::pair{0.25F, 40.0F}})
        AddQuad(crack_triangles, {bounds.first, -40.0F, 4.0F},
            {bounds.second, -40.0F, 4.0F}, {bounds.second, 40.0F, -4.0F},
            {bounds.first, 40.0F, -4.0F});
    auto crack = omega::gameplay::BuildSpatialBvh(crack_triangles);
    Check(crack.has_value(), "crack geometry builds successfully");
    if (crack)
        Check(omega::app::KeepMountedGroundContact(
            *crack, before, stepped, moving, params, crack->triangles()) == stepped,
            "sphere overlap on both sides of a crack cannot bridge missing center support");
    const auto steep = MakeSlope(2.0F);
    auto steep_params = params;
    steep_params.walkable_normal_dot = 0.9F;
    auto high = before;
    high.position.z = kRadius * std::sqrt(5.0F);
    auto high_step = high;
    high_step.position.y = 0.1F;
    high_step.position.z -= 0.005F;
    high_step.velocity.z = -0.5F;
    high_step.grounded = false;
    Check(omega::app::KeepMountedGroundContact(
        steep, high, high_step, moving, steep_params, steep.triangles()) == high_step,
        "steep nonwalkable slope cannot acquire ground contact");
}

void TestWave65DownhillStairRampRetention()
{
    // ~29 deg retail stair-ramp (gradient = 0.55, normal.z = 1/sqrt(1.3025) ~ 0.876 >= 0.85).
    constexpr float kStairGrad = 0.55F;
    const auto stair_bvh = MakeSlope(kStairGrad);
    const auto params = GroundParams();
    const omega::gameplay::CharacterInput moving{{0.0F, 1.0F, 0.0F}, false};
    const float contact_offset = kRadius * std::sqrt(1.0F + kStairGrad * kStairGrad);
    omega::gameplay::CharacterState state{{0.0F, 0.0F, contact_offset}, {}, true};
    constexpr float dt = 1.0F / 60.0F;

    for (int step = 0; step < 16; ++step)
    {
        const auto raw = omega::gameplay::StepCharacter(
            state, moving, params, stair_bvh.triangles(), dt);
        const auto corrected = omega::app::KeepMountedGroundContact(
            stair_bvh, state, raw, moving, params, stair_bvh.triangles());
        Check(corrected.grounded,
            "Wave 65 ~29 deg downhill stair-ramp retains grounded contact on every step");
        Check(Near(corrected.position.x, raw.position.x) &&
                  Near(corrected.position.y, raw.position.y),
            "Wave 65 stair-ramp contact preserves horizontal travel");
        Check(std::fabs(corrected.position.z + kStairGrad * corrected.position.y -
                        contact_offset) < 0.05F,
            "Wave 65 stair-ramp sphere stays flush with analytic ~29 deg ramp surface");
        Check(Near(corrected.velocity.z, 0.0F),
            "Wave 65 stair-ramp contact cancels downward velocity");
        state = corrected;
    }

    // ~35 deg steeper slope (gradient = 0.70, normal.z ~ 0.819 < 0.85) must be rejected.
    constexpr float kTooSteepGrad = 0.70F;
    const auto too_steep_bvh = MakeSlope(kTooSteepGrad);
    const float steep_offset = kRadius * std::sqrt(1.0F + kTooSteepGrad * kTooSteepGrad);
    omega::gameplay::CharacterState steep_before{{0.0F, 0.0F, steep_offset}, {}, true};
    const auto steep_raw = omega::gameplay::StepCharacter(
        steep_before, moving, params, too_steep_bvh.triangles(), dt);
    Check(omega::app::KeepMountedGroundContact(
              too_steep_bvh, steep_before, steep_raw, moving, params, too_steep_bvh.triangles()) ==
              steep_raw,
        "Wave 65 ~35 deg slope (normal.z < 0.85) does not acquire downhill ground follow");
}
} // namespace

int main()
{
    TestLowerWalkCandidates();
    TestRawFloorNodesRecoverFromHighLedge();
    TestSupportedRoomFloorIsPreserved();
    TestEmptyAndMalformedNodes();
    TestFloorHeadroomDistanceAndActorGuards();
    TestFarSupportedCandidatesAreNotPickedUp();
    TestDownhillContactAndJump();
    TestGroundContactGuards();
    TestWave65DownhillStairRampRetention();
    if (failures != 0)
    {
        std::cerr << failures << " mounted start test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_mounted_start_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
