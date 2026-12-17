#include "mounted_start.h"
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
} // namespace

int main()
{
    TestRawFloorNodesRecoverFromHighLedge();
    TestSupportedRoomFloorIsPreserved();
    TestEmptyAndMalformedNodes();
    TestFloorHeadroomDistanceAndActorGuards();
    TestFarSupportedCandidatesAreNotPickedUp();
    if (failures != 0)
    {
        std::cerr << failures << " mounted start test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_mounted_start_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
