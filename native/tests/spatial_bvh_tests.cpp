#include "omega/gameplay/spatial_bvh.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <optional>
#include <string_view>
#include <vector>

namespace
{
using omega::asset::Float3IR;
using omega::asset::SpatialMeshIR;
using omega::asset::SpatialTriangleIR;
using omega::gameplay::BuildSpatialBvh;
using omega::gameplay::CollisionTriangle;
using omega::gameplay::SpatialBvh;
using omega::gameplay::SpatialBvhBuildOptions;
using omega::gameplay::SpatialBvhErrorCode;
using omega::gameplay::SpatialBvhErrorCodeName;
using omega::gameplay::SpatialRaycastHit;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] bool Near(const float a, const float b, const float eps = 1e-4F) noexcept
{
    return std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= eps;
}

// Independent brute-force linear AABB overlap reference.
std::vector<std::uint32_t> BruteForceAabb(
    const std::span<const CollisionTriangle> tris, const Float3IR& qmin, const Float3IR& qmax)
{
    std::vector<std::uint32_t> hits;
    for (std::uint32_t i = 0U; i < tris.size(); ++i)
    {
        const auto& t = tris[i];
        const float min_x = std::min({t.a.x, t.b.x, t.c.x});
        const float max_x = std::max({t.a.x, t.b.x, t.c.x});
        const float min_y = std::min({t.a.y, t.b.y, t.c.y});
        const float max_y = std::max({t.a.y, t.b.y, t.c.y});
        const float min_z = std::min({t.a.z, t.b.z, t.c.z});
        const float max_z = std::max({t.a.z, t.b.z, t.c.z});
        if (min_x <= qmax.x && max_x >= qmin.x && min_y <= qmax.y && max_y >= qmin.y &&
            min_z <= qmax.z && max_z >= qmin.z)
        {
            hits.push_back(i);
        }
    }
    return hits;
}

// Independent brute-force linear Möller–Trumbore raycast reference.
std::optional<SpatialRaycastHit> BruteForceRaycast(const std::span<const CollisionTriangle> tris,
    const Float3IR& origin, const Float3IR& raw_dir, const float max_dist)
{
    const float len = std::sqrt(raw_dir.x * raw_dir.x + raw_dir.y * raw_dir.y + raw_dir.z * raw_dir.z);
    if (!(len > 0.0F))
        return std::nullopt;
    const Float3IR dir{.x = raw_dir.x / len, .y = raw_dir.y / len, .z = raw_dir.z / len};

    std::optional<SpatialRaycastHit> best;
    float best_t = max_dist;
    for (std::uint32_t i = 0U; i < tris.size(); ++i)
    {
        const auto& tr = tris[i];
        const Float3IR e1{.x = tr.b.x - tr.a.x, .y = tr.b.y - tr.a.y, .z = tr.b.z - tr.a.z};
        const Float3IR e2{.x = tr.c.x - tr.a.x, .y = tr.c.y - tr.a.y, .z = tr.c.z - tr.a.z};
        const Float3IR ce{
            .x = e1.y * e2.z - e1.z * e2.y,
            .y = e1.z * e2.x - e1.x * e2.z,
            .z = e1.x * e2.y - e1.y * e2.x,
        };
        const float area2_sq = ce.x * ce.x + ce.y * ce.y + ce.z * ce.z;
        if (!(area2_sq > 1.0e-20F))
            continue;

        const Float3IR pvec{
            .x = dir.y * e2.z - dir.z * e2.y,
            .y = dir.z * e2.x - dir.x * e2.z,
            .z = dir.x * e2.y - dir.y * e2.x,
        };
        const float det = e1.x * pvec.x + e1.y * pvec.y + e1.z * pvec.z;
        if (std::fabs(det) <= 1.0e-7F * std::sqrt(area2_sq))
            continue;
        const float inv_det = 1.0F / det;
        const Float3IR tvec{.x = origin.x - tr.a.x, .y = origin.y - tr.a.y, .z = origin.z - tr.a.z};
        const float u = (tvec.x * pvec.x + tvec.y * pvec.y + tvec.z * pvec.z) * inv_det;
        if (u < -1.0e-6F || u > 1.0F + 1.0e-6F)
            continue;
        const Float3IR qvec{
            .x = tvec.y * e1.z - tvec.z * e1.y,
            .y = tvec.z * e1.x - tvec.x * e1.z,
            .z = tvec.x * e1.y - tvec.y * e1.x,
        };
        const float v = (dir.x * qvec.x + dir.y * qvec.y + dir.z * qvec.z) * inv_det;
        if (v < -1.0e-6F || u + v > 1.0F + 1.0e-6F)
            continue;
        const float t = (e2.x * qvec.x + e2.y * qvec.y + e2.z * qvec.z) * inv_det;
        if (t < 0.0F || t > best_t)
            continue;

        const float inv_n = 1.0F / std::sqrt(area2_sq);
        Float3IR n{.x = ce.x * inv_n, .y = ce.y * inv_n, .z = ce.z * inv_n};
        if (n.x * dir.x + n.y * dir.y + n.z * dir.z > 0.0F)
            n = {.x = -n.x, .y = -n.y, .z = -n.z};

        if (!best.has_value() || t < best_t || (t == best_t && i < best->triangle_index))
        {
            best_t = t;
            best = SpatialRaycastHit{.distance = t, .triangle_index = i, .normal = n};
        }
    }
    return best;
}

// Deterministic 24x24 quad terrain grid -> 1,152 triangles with wavy Z height.
std::vector<CollisionTriangle> MakeTerrainGrid(const std::uint32_t cells_x, const std::uint32_t cells_y)
{
    auto height_at = [](const std::uint32_t gx, const std::uint32_t gy) {
        return std::sin(static_cast<float>(gx) * 0.45F) * 1.5F +
               std::cos(static_cast<float>(gy) * 0.35F) * 1.25F;
    };
    std::vector<CollisionTriangle> tris;
    tris.reserve(static_cast<std::size_t>(cells_x) * cells_y * 2U);
    for (std::uint32_t y = 0U; y < cells_y; ++y)
    {
        for (std::uint32_t x = 0U; x < cells_x; ++x)
        {
            const Float3IR p00{static_cast<float>(x), static_cast<float>(y), height_at(x, y)};
            const Float3IR p10{
                static_cast<float>(x + 1U), static_cast<float>(y), height_at(x + 1U, y)};
            const Float3IR p01{
                static_cast<float>(x), static_cast<float>(y + 1U), height_at(x, y + 1U)};
            const Float3IR p11{static_cast<float>(x + 1U), static_cast<float>(y + 1U),
                height_at(x + 1U, y + 1U)};
            tris.push_back(CollisionTriangle{.a = p00, .b = p10, .c = p11});
            tris.push_back(CollisionTriangle{.a = p00, .b = p11, .c = p01});
        }
    }
    return tris;
}

void TestGridParityAgainstBruteForce()
{
    const auto tris = MakeTerrainGrid(24U, 24U); // 1,152 triangles (> 1,000)
    Check(tris.size() == 1152U, "grid fixture has 1,152 triangles");

    const auto built = BuildSpatialBvh(tris, SpatialBvhBuildOptions{.leaf_size = 4U});
    Check(built.has_value(), "1,152-triangle terrain grid builds BVH cleanly");
    if (!built)
        return;
    const SpatialBvh& bvh = *built;
    Check(bvh.triangle_count() == tris.size() && bvh.node_count() > 1U &&
              bvh.max_depth_reached() > 0U,
        "BVH builds multi-level tree over terrain grid");

    const auto bounds = bvh.bounds();
    Check(bounds && bounds->minimum.x == 0.0F && bounds->minimum.y == 0.0F &&
              bounds->maximum.x == 24.0F && bounds->maximum.y == 24.0F &&
              std::all_of(tris.begin(), tris.end(), [&](const CollisionTriangle& tri) {
                  return std::min({tri.a.z, tri.b.z, tri.c.z}) >= bounds->minimum.z &&
                      std::max({tri.a.z, tri.b.z, tri.c.z}) <= bounds->maximum.z;
              }),
        "root bounds cover the entire grid including both child subtrees");

    // 40 deterministic AABB overlap queries -> 100% agreement with brute force.
    std::vector<std::uint32_t> bvh_hits;
    bool all_aabb_match = true;
    for (int i = 0; i < 40; ++i)
    {
        const float x0 = static_cast<float>((i * 5) % 23) - 0.5F;
        const float y0 = static_cast<float>((i * 7) % 23) - 0.5F;
        const Float3IR qmin{.x = x0, .y = y0, .z = -4.0F};
        const Float3IR qmax{.x = x0 + 3.2F, .y = y0 + 2.7F, .z = 4.0F};
        bvh.QueryAabb(qmin, qmax, bvh_hits);
        const auto ref_hits = BruteForceAabb(tris, qmin, qmax);
        if (bvh_hits != ref_hits)
        {
            all_aabb_match = false;
            break;
        }
    }
    Check(all_aabb_match, "BVH QueryAabb matches brute-force reference 100% across 40 boxes");

    // 120 deterministic raycasts (downward, angled, grazing, miss) -> 100% agreement with brute force.
    bool all_ray_match = true;
    int hit_count = 0;
    for (int i = 0; i < 120; ++i)
    {
        const float ox = static_cast<float>((i * 3) % 26) - 0.75F;
        const float oy = static_cast<float>((i * 5) % 26) - 0.75F;
        const float oz = (i % 5 == 0) ? -10.0F : 12.0F;
        const Float3IR origin{.x = ox, .y = oy, .z = oz};
        const Float3IR dir{
            .x = std::sin(static_cast<float>(i) * 0.7F) * 0.4F,
            .y = std::cos(static_cast<float>(i) * 0.9F) * 0.4F,
            .z = (oz > 0.0F) ? -1.0F : 1.0F,
        };
        const float max_dist = (i % 7 == 0) ? 5.0F : 50.0F;

        const auto bvh_hit = bvh.Raycast(origin, dir, max_dist);
        const auto ref_hit = BruteForceRaycast(tris, origin, dir, max_dist);
        if (bvh_hit.has_value() != ref_hit.has_value())
        {
            all_ray_match = false;
            break;
        }
        if (bvh_hit && ref_hit)
        {
            ++hit_count;
            const float nlen = std::sqrt(bvh_hit->normal.x * bvh_hit->normal.x +
                                         bvh_hit->normal.y * bvh_hit->normal.y +
                                         bvh_hit->normal.z * bvh_hit->normal.z);
            if (!Near(bvh_hit->distance, ref_hit->distance, 1e-3F) ||
                bvh_hit->triangle_index != ref_hit->triangle_index || !Near(nlen, 1.0F, 1e-3F))
            {
                all_ray_match = false;
                break;
            }
        }
    }
    Check(all_ray_match && hit_count > 60,
        "BVH Raycast matches brute-force reference 100% across 120 rays with unit normals");
}

void TestFilteredRaycastAcceptanceAndBarycentrics()
{
    // Deliberately unsorted depths, including two coincident triangles: original indices
    // must survive BVH ordering, and rejected foreground hits must not shorten the ray.
    constexpr std::array<float, 5U> distances{9.0F, 2.0F, 5.0F, 5.0F, 7.0F};
    std::vector<CollisionTriangle> triangles;
    for (const float distance : distances)
    {
        const float z = 10.0F - distance;
        triangles.push_back(CollisionTriangle{
            .a = {0.0F, 0.0F, z}, .b = {4.0F, 0.0F, z}, .c = {0.0F, 2.0F, z}});
    }

    struct FilterContext
    {
        std::uint32_t accepted_mask;
        float expected_u = 0.25F;
        float expected_v = 0.5F;
        mutable std::uint32_t calls = 0U;
        mutable bool barycentrics_match = true;
    };
    const omega::gameplay::SpatialHitFilter filter =
        [](const void* raw, const std::uint32_t index, const float u, const float v) noexcept {
            const auto& context = *static_cast<const FilterContext*>(raw);
            ++context.calls;
            context.barycentrics_match = context.barycentrics_match &&
                Near(u, context.expected_u) && Near(v, context.expected_v);
            return index < 5U && (context.accepted_mask & (1U << index)) != 0U;
        };

    for (const std::uint32_t leaf_size : {1U, 4U, 64U})
    {
        const auto built = BuildSpatialBvh(triangles, SpatialBvhBuildOptions{.leaf_size = leaf_size});
        Check(built.has_value(), "filtered layered triangle fixture builds");
        if (!built)
            continue;
        const Float3IR origin{1.0F, 1.0F, 10.0F};
        const Float3IR direction{0.0F, 0.0F, -2.0F};
        const auto ordinary = built->Raycast(origin, direction, 10.0F);
        Check(ordinary && ordinary->triangle_index == 1U && Near(ordinary->distance, 2.0F),
            "ordinary raycast selects foreground despite unsorted input");
        Check(built->RaycastFiltered(origin, direction, 10.0F, nullptr, nullptr) == ordinary,
            "null filter exactly matches ordinary raycast");

        const FilterContext opaque{.accepted_mask = 0x1FU};
        Check(built->RaycastFiltered(origin, direction, 10.0F, filter, &opaque) == ordinary,
            "accept-all filter exactly matches ordinary raycast");
        Check(opaque.calls > 0U && opaque.barycentrics_match,
            "filter receives b and c weights u=1/4, v=1/2");

        const FilterContext behind{.accepted_mask = 0x1DU}; // Reject index 1 only.
        const auto hit = built->RaycastFiltered(origin, direction, 10.0F, filter, &behind);
        Check(hit && hit->triangle_index == 2U && Near(hit->distance, 5.0F) &&
                  Near(hit->normal.x, 0.0F) && Near(hit->normal.y, 0.0F) && Near(hit->normal.z, 1.0F),
            "rejected foreground exposes nearest accepted hit with lowest-index tie and unit normal");
        Check(behind.calls > 0U && behind.barycentrics_match,
            "accepted and rejected hits receive correct barycentrics");

        const FilterContext second_tie{.accepted_mask = 1U << 3U};
        const auto tied = built->RaycastFiltered(origin, direction, 5.0F, filter, &second_tie);
        Check(tied && tied->triangle_index == 3U && Near(tied->distance, 5.0F),
            "rejecting lower-index tie allows accepted coincident triangle at inclusive distance limit");
        Check(!built->RaycastFiltered(origin, direction, 4.75F, filter, &second_tie),
            "accepted triangle beyond distance limit misses despite rejected foreground");

        const FilterContext transparent{.accepted_mask = 0U};
        Check(!built->RaycastFiltered(origin, direction, 10.0F, filter, &transparent) &&
                  transparent.calls > 0U && transparent.barycentrics_match,
            "reject-all transparent layers produce a miss");
        Check(built->Raycast(origin, direction, 10.0F) == ordinary,
            "filtered queries preserve subsequent ordinary raycast");

        // Exact triangle vertices independently identify the callback's b/c weight order.
        for (const auto& sample : std::array<std::array<float, 4U>, 3U>{{
                 {0.0F, 0.0F, 0.0F, 0.0F},
                 {4.0F, 0.0F, 1.0F, 0.0F},
                 {0.0F, 2.0F, 0.0F, 1.0F}}})
        {
            const FilterContext vertex{
                .accepted_mask = 1U, .expected_u = sample[2], .expected_v = sample[3]};
            const auto vertex_hit = built->RaycastFiltered(
                {sample[0], sample[1], 10.0F}, direction, 10.0F, filter, &vertex);
            Check(vertex_hit && vertex_hit->triangle_index == 0U && Near(vertex_hit->distance, 9.0F) &&
                      vertex.calls > 0U && vertex.barycentrics_match,
                "filtered raycast includes vertices with exact a/b/c barycentric weights");
        }

        const FilterContext unused{.accepted_mask = 0x1FU};
        const float nan = std::numeric_limits<float>::quiet_NaN();
        Check(!built->RaycastFiltered({8.0F, 8.0F, 10.0F}, direction, 10.0F, filter, &unused) &&
                  !built->RaycastFiltered(origin, {0.0F, 0.0F, 0.0F}, 10.0F, filter, &unused) &&
                  !built->RaycastFiltered(origin, direction, nan, filter, &unused) && unused.calls == 0U,
            "geometric miss and invalid rays do not invoke acceptance filter");
    }

    const FilterContext unused{.accepted_mask = 0x1FU};
    Check(!SpatialBvh{}.RaycastFiltered(
              {1.0F, 1.0F, 10.0F}, {0.0F, 0.0F, -1.0F}, 10.0F, filter, &unused) && unused.calls == 0U,
        "empty filtered BVH misses without invoking callback");
}

void TestEdgeCasesSpatialMeshAndValidation()
{
    // Empty BVH: builds cleanly and returns empty/miss.
    {
        const auto empty_bvh = BuildSpatialBvh(std::span<const CollisionTriangle>{});
        Check(empty_bvh.has_value() && empty_bvh->empty(), "empty triangle span builds empty BVH");
        if (empty_bvh)
        {
            Check(!empty_bvh->bounds(), "an empty BVH has no world bounds");
            std::vector<std::uint32_t> hits{1U, 2U};
            empty_bvh->QueryAabb({0.0F, 0.0F, 0.0F}, {1.0F, 1.0F, 1.0F}, hits);
            Check(hits.empty(), "empty BVH QueryAabb clears output");
            Check(!empty_bvh->Raycast({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, -1.0F}, 10.0F).has_value(),
                "empty BVH Raycast misses");
        }
    }

    // SpatialMeshIR overload + out-of-range index rejection.
    {
        SpatialMeshIR mesh;
        mesh.vertices = {
            Float3IR{0.0F, 0.0F, 0.0F},
            Float3IR{2.0F, 0.0F, 0.0F},
            Float3IR{0.0F, 2.0F, 0.0F},
        };
        mesh.triangles = {SpatialTriangleIR{.vertex_indices = {0U, 1U, 2U}}};
        const auto built = BuildSpatialBvh(mesh);
        Check(built.has_value() && built->triangle_count() == 1U,
            "BuildSpatialBvh(SpatialMeshIR) builds cleanly");
        if (built)
        {
            const auto bounds = built->bounds();
            Check(bounds && bounds->minimum == Float3IR{0.0F, 0.0F, 0.0F} &&
                      bounds->maximum == Float3IR{2.0F, 2.0F, 0.0F},
                "the BVH root covers the indexed triangle");
            // Direct hit from above -> normal points +Z, distance = 5.
            const auto hit = built->Raycast({0.5F, 0.5F, 5.0F}, {0.0F, 0.0F, -2.0F}, 10.0F);
            Check(hit.has_value() && Near(hit->distance, 5.0F) && hit->triangle_index == 0U &&
                      Near(hit->normal.z, 1.0F),
                "unnormalized ray direction hits at true world distance 5 with +Z normal");

            // Grazing parallel ray in triangle plane -> miss.
            Check(!built->Raycast({-2.0F, 0.5F, 0.0F}, {1.0F, 0.0F, 0.0F}, 10.0F).has_value(),
                "parallel grazing ray misses cleanly");

            // Non-finite / zero-dir / negative max_distance raycasts -> miss.
            const float nan = std::numeric_limits<float>::quiet_NaN();
            Check(!built->Raycast({nan, 0.0F, 5.0F}, {0.0F, 0.0F, -1.0F}, 10.0F).has_value(),
                "NaN ray origin returns nullopt");
            Check(!built->Raycast({0.5F, 0.5F, 5.0F}, {0.0F, 0.0F, 0.0F}, 10.0F).has_value(),
                "zero ray direction returns nullopt");
            Check(!built->Raycast({0.5F, 0.5F, 5.0F}, {0.0F, 0.0F, -1.0F}, -1.0F).has_value(),
                "negative max_distance returns nullopt");

            // Inverted or NaN AABB query returns empty.
            std::vector<std::uint32_t> hits;
            built->QueryAabb({2.0F, 0.0F, 0.0F}, {0.0F, 2.0F, 0.0F}, hits);
            Check(hits.empty(), "inverted AABB query yields empty output");
            built->QueryAabb({nan, 0.0F, 0.0F}, {2.0F, 2.0F, 0.0F}, hits);
            Check(hits.empty(), "NaN AABB query yields empty output");
        }

        mesh.triangles[0].vertex_indices[2] = 7U;
        const auto bad_idx = BuildSpatialBvh(mesh);
        Check(!bad_idx && bad_idx.error().code == SpatialBvhErrorCode::InvalidIndex,
            "SpatialMeshIR out-of-range vertex index rejected");
    }

    // Degenerate zero-area triangle does not crash or hit; NaN triangle rejected at build; limit enforced.
    {
        const std::array<CollisionTriangle, 1U> degen{
            CollisionTriangle{.a = {0.0F, 0.0F, 0.0F}, .b = {1.0F, 0.0F, 0.0F}, .c = {2.0F, 0.0F, 0.0F}},
        };
        const auto built = BuildSpatialBvh(degen);
        Check(built.has_value(), "collinear degenerate triangle builds without error");
        if (built)
        {
            Check(!built->Raycast({1.0F, 0.0F, 5.0F}, {0.0F, 0.0F, -1.0F}, 10.0F).has_value(),
                "ray against zero-area degenerate triangle misses cleanly");
        }

        const std::array<CollisionTriangle, 1U> nan_tri{
            CollisionTriangle{
                .a = {std::numeric_limits<float>::quiet_NaN(), 0.0F, 0.0F},
                .b = {1.0F, 0.0F, 0.0F},
                .c = {0.0F, 1.0F, 0.0F},
            },
        };
        const auto bad_geo = BuildSpatialBvh(nan_tri);
        Check(!bad_geo && bad_geo.error().code == SpatialBvhErrorCode::NonFiniteGeometry,
            "non-finite triangle rejected at BVH build");

        const auto over_limit = BuildSpatialBvh(degen, SpatialBvhBuildOptions{.max_triangles = 0U});
        Check(!over_limit && over_limit.error().code == SpatialBvhErrorCode::LimitExceeded,
            "triangle count above max_triangles rejected");
        Check(SpatialBvhErrorCodeName(SpatialBvhErrorCode::InvalidIndex) == "invalid-index",
            "error code diagnostic names are stable");
    }

    // Large-coordinate triangle (~1e12 wide) and huge-offset centroid (~1.5e38)
    // must not overflow float cross-product / centroid accumulation.
    {
        constexpr float kBig = 1.0e12F;
        const std::array<CollisionTriangle, 1U> wide_tri{{
            CollisionTriangle{
                .a = Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.0F},
                .b = Float3IR{.x = kBig, .y = 0.0F, .z = 0.0F},
                .c = Float3IR{.x = 0.0F, .y = kBig, .z = 0.0F},
            },
        }};
        const auto bvh = BuildSpatialBvh(wide_tri);
        Check(bvh.has_value(), "wide 1e12 triangle builds BVH cleanly");
        if (bvh)
        {
            const auto hit = bvh->Raycast(
                Float3IR{.x = 1.0e11F, .y = 1.0e11F, .z = 10.0F},
                Float3IR{.x = 0.0F, .y = 0.0F, .z = -1.0F}, 100.0F);
            Check(hit.has_value() && hit->triangle_index == 0U &&
                      Near(hit->distance, 10.0F) && Near(hit->normal.z, 1.0F),
                "raycast hits 1e12-wide triangle without float area2_sq overflow");
        }

        constexpr float kHuge = 1.5e38F;
        const std::array<CollisionTriangle, 2U> far_tris{{
            CollisionTriangle{
                .a = Float3IR{.x = kHuge, .y = 0.0F, .z = 0.0F},
                .b = Float3IR{.x = kHuge, .y = 1.0e37F, .z = 0.0F},
                .c = Float3IR{.x = kHuge, .y = 0.0F, .z = 1.0e37F},
            },
            CollisionTriangle{
                .a = Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.0F},
                .b = Float3IR{.x = 1.0F, .y = 0.0F, .z = 0.0F},
                .c = Float3IR{.x = 0.0F, .y = 1.0F, .z = 0.0F},
            },
        }};
        const auto far_bvh = BuildSpatialBvh(far_tris);
        Check(far_bvh.has_value(),
            "1.5e38-offset triangle builds BVH without float centroid overflow");
    }
}
} // namespace

int main()
{
    TestGridParityAgainstBruteForce();
    TestFilteredRaycastAcceptanceAndBarycentrics();
    TestEdgeCasesSpatialMeshAndValidation();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " spatial BVH test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_spatial_bvh_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
