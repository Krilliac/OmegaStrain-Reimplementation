#include "omega/gameplay/spatial_bvh.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace omega::gameplay
{
namespace
{
using asset::Float3IR;

[[nodiscard]] SpatialBvhError MakeError(
    const SpatialBvhErrorCode code, const std::string_view message) noexcept
{
    try
    {
        return SpatialBvhError{
            .code = code,
            .message = std::string(message),
        };
    }
    catch (...)
    {
        return SpatialBvhError{
            .code = code,
            .message = {},
        };
    }
}

[[nodiscard]] bool IsFiniteVec3(const Float3IR& v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] Float3IR Sub(const Float3IR& a, const Float3IR& b) noexcept
{
    return Float3IR{.x = a.x - b.x, .y = a.y - b.y, .z = a.z - b.z};
}

[[nodiscard]] float Dot(const Float3IR& a, const Float3IR& b) noexcept
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

[[nodiscard]] SpatialBvhAabb EmptyAabb() noexcept
{
    constexpr float kInf = std::numeric_limits<float>::infinity();
    return SpatialBvhAabb{
        .minimum = {.x = kInf, .y = kInf, .z = kInf},
        .maximum = {.x = -kInf, .y = -kInf, .z = -kInf},
    };
}

void ExpandAabb(SpatialBvhAabb& box, const Float3IR& p) noexcept
{
    box.minimum.x = std::min(box.minimum.x, p.x);
    box.minimum.y = std::min(box.minimum.y, p.y);
    box.minimum.z = std::min(box.minimum.z, p.z);
    box.maximum.x = std::max(box.maximum.x, p.x);
    box.maximum.y = std::max(box.maximum.y, p.y);
    box.maximum.z = std::max(box.maximum.z, p.z);
}

void ExpandAabb(SpatialBvhAabb& box, const SpatialBvhAabb& other) noexcept
{
    ExpandAabb(box, other.minimum);
    ExpandAabb(box, other.maximum);
}

[[nodiscard]] SpatialBvhAabb TriangleAabb(const CollisionTriangle& t) noexcept
{
    SpatialBvhAabb box = EmptyAabb();
    ExpandAabb(box, t.a);
    ExpandAabb(box, t.b);
    ExpandAabb(box, t.c);
    return box;
}

struct Vec3D final
{
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

[[nodiscard]] Vec3D SubD(const Float3IR& a, const Float3IR& b) noexcept
{
    return Vec3D{
        .x = static_cast<double>(a.x) - static_cast<double>(b.x),
        .y = static_cast<double>(a.y) - static_cast<double>(b.y),
        .z = static_cast<double>(a.z) - static_cast<double>(b.z),
    };
}

[[nodiscard]] Vec3D CrossD(const Vec3D& a, const Vec3D& b) noexcept
{
    return Vec3D{
        .x = a.y * b.z - a.z * b.y,
        .y = a.z * b.x - a.x * b.z,
        .z = a.x * b.y - a.y * b.x,
    };
}

[[nodiscard]] double DotD(const Vec3D& a, const Vec3D& b) noexcept
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

[[nodiscard]] Float3IR TriangleCentroid(const CollisionTriangle& t) noexcept
{
    return Float3IR{
        .x = static_cast<float>((static_cast<double>(t.a.x) +
                                    static_cast<double>(t.b.x) +
                                    static_cast<double>(t.c.x)) /
                                3.0),
        .y = static_cast<float>((static_cast<double>(t.a.y) +
                                    static_cast<double>(t.b.y) +
                                    static_cast<double>(t.c.y)) /
                                3.0),
        .z = static_cast<float>((static_cast<double>(t.a.z) +
                                    static_cast<double>(t.b.z) +
                                    static_cast<double>(t.c.z)) /
                                3.0),
    };
}

[[nodiscard]] float Component(const Float3IR& v, const int axis) noexcept
{
    return axis == 0 ? v.x : (axis == 1 ? v.y : v.z);
}

[[nodiscard]] bool AabbOverlaps(const SpatialBvhAabb& a, const SpatialBvhAabb& b) noexcept
{
    return a.minimum.x <= b.maximum.x && a.maximum.x >= b.minimum.x &&
           a.minimum.y <= b.maximum.y && a.maximum.y >= b.minimum.y &&
           a.minimum.z <= b.maximum.z && a.maximum.z >= b.minimum.z;
}

// IEEE-safe slab ray-AABB intersection for unit ray `origin + t * dir` on [0, max_t].
// Returns entry t (>= 0) when intersected, or nullopt on miss.
[[nodiscard]] std::optional<float> IntersectRayAabb(const SpatialBvhAabb& box,
    const Float3IR& origin, const Float3IR& dir, const float max_t) noexcept
{
    float tmin = 0.0F;
    float tmax = max_t;
    for (int axis = 0; axis < 3; ++axis)
    {
        const float o = Component(origin, axis);
        const float d = Component(dir, axis);
        const float bmin = Component(box.minimum, axis);
        const float bmax = Component(box.maximum, axis);
        if (std::fabs(d) <= 1.0e-12F)
        {
            if (o < bmin || o > bmax)
                return std::nullopt;
            continue;
        }
        const float inv = 1.0F / d;
        float t0 = (bmin - o) * inv;
        float t1 = (bmax - o) * inv;
        if (t0 > t1)
            std::swap(t0, t1);
        tmin = std::max(tmin, t0);
        tmax = std::min(tmax, t1);
        if (tmin > tmax)
            return std::nullopt;
    }
    return tmin;
}

// Möller–Trumbore ray-triangle intersection for unit `dir`, t in [0, max_t].
// Returns (distance, unit normal oriented against `dir`) on hit.
// [any thread; reentrant] Borrows all inputs and callback state; no allocation or moves.
// Filtered requires a non-null accept callback, invoked before the hit can affect pruning.
template <bool Filtered>
[[nodiscard]] std::optional<std::pair<float, Float3IR>> IntersectRayTriangle(
    const Float3IR& origin, const Float3IR& dir, const CollisionTriangle& tri,
    const float max_t, const SpatialHitFilter accept, const void* context,
    const std::uint32_t triangle_index) noexcept
{
    const Vec3D e1 = SubD(tri.b, tri.a);
    const Vec3D e2 = SubD(tri.c, tri.a);
    const Vec3D cross_e = CrossD(e1, e2);
    const double area2_sq = DotD(cross_e, cross_e);
    if (!(area2_sq > 1.0e-20) || !std::isfinite(area2_sq))
        return std::nullopt; // degenerate zero-area triangle

    const Vec3D dir_d{
        .x = static_cast<double>(dir.x),
        .y = static_cast<double>(dir.y),
        .z = static_cast<double>(dir.z),
    };
    const Vec3D pvec = CrossD(dir_d, e2);
    const double det = DotD(e1, pvec);
    const double area2 = std::sqrt(area2_sq);
    const double det_eps = 1.0e-7 * area2;
    if (!std::isfinite(det) || std::fabs(det) <= det_eps)
        return std::nullopt; // ray parallel to triangle plane

    const double inv_det = 1.0 / det;
    const Vec3D tvec = SubD(origin, tri.a);
    const double u = DotD(tvec, pvec) * inv_det;
    if (!std::isfinite(u) || u < -1.0e-6 || u > 1.0 + 1.0e-6)
        return std::nullopt;

    const Vec3D qvec = CrossD(tvec, e1);
    const double v = DotD(dir_d, qvec) * inv_det;
    if (!std::isfinite(v) || v < -1.0e-6 || u + v > 1.0 + 1.0e-6)
        return std::nullopt;

    const double t_d = DotD(e2, qvec) * inv_det;
    if (!std::isfinite(t_d) || t_d < 0.0 || t_d > static_cast<double>(max_t))
        return std::nullopt;
    const float t = static_cast<float>(t_d);
    if (!std::isfinite(t))
        return std::nullopt;

    if constexpr (Filtered)
    {
        if (!accept(context, triangle_index, static_cast<float>(u), static_cast<float>(v)))
            return std::nullopt;
    }

    const double inv_norm = 1.0 / area2;
    Float3IR normal{
        .x = static_cast<float>(cross_e.x * inv_norm),
        .y = static_cast<float>(cross_e.y * inv_norm),
        .z = static_cast<float>(cross_e.z * inv_norm),
    };
    if (Dot(normal, dir) > 0.0F)
    {
        normal.x = -normal.x;
        normal.y = -normal.y;
        normal.z = -normal.z;
    }
    return std::make_pair(t, normal);
}

struct BuildTask final
{
    std::uint32_t node_index = 0U;
    std::uint32_t begin = 0U;
    std::uint32_t count = 0U;
    std::uint32_t depth = 0U;
};
} // namespace

std::string_view SpatialBvhErrorCodeName(const SpatialBvhErrorCode code) noexcept
{
    switch (code)
    {
    case SpatialBvhErrorCode::NonFiniteGeometry:
        return "non-finite-geometry";
    case SpatialBvhErrorCode::InvalidIndex:
        return "invalid-index";
    case SpatialBvhErrorCode::LimitExceeded:
        return "limit-exceeded";
    case SpatialBvhErrorCode::AllocationFailed:
        return "allocation-failed";
    }
    return "unknown";
}

std::expected<SpatialBvh, SpatialBvhError> BuildSpatialBvh(
    const std::span<const CollisionTriangle> triangles,
    const SpatialBvhBuildOptions& options) noexcept
{
    const std::uint32_t max_triangles =
        std::min(options.max_triangles, kSpatialBvhHardMaxTriangles);
    if (triangles.size() > max_triangles)
    {
        return std::unexpected(MakeError(SpatialBvhErrorCode::LimitExceeded,
            "triangle count exceeds BVH limit"));
    }

    for (const CollisionTriangle& tri : triangles)
    {
        if (!IsFiniteVec3(tri.a) || !IsFiniteVec3(tri.b) || !IsFiniteVec3(tri.c))
        {
            return std::unexpected(MakeError(SpatialBvhErrorCode::NonFiniteGeometry,
                "collision triangle contains a non-finite vertex coordinate"));
        }
    }

    SpatialBvh bvh;
    if (triangles.empty())
        return bvh;

    const std::uint32_t max_depth = std::clamp(options.max_depth, 1U, kSpatialBvhHardMaxDepth);
    const std::uint32_t leaf_size =
        std::clamp(options.leaf_size, kSpatialBvhMinLeafSize, kSpatialBvhMaxLeafSize);

    try
    {
        const std::uint32_t tri_count = static_cast<std::uint32_t>(triangles.size());
        bvh.triangles_.assign(triangles.begin(), triangles.end());
        bvh.ordered_indices_.resize(tri_count);
        std::vector<SpatialBvhAabb> tri_bounds(tri_count);
        std::vector<Float3IR> tri_centroids(tri_count);
        for (std::uint32_t i = 0U; i < tri_count; ++i)
        {
            bvh.ordered_indices_[i] = i;
            tri_bounds[i] = TriangleAabb(bvh.triangles_[i]);
            tri_centroids[i] = TriangleCentroid(bvh.triangles_[i]);
        }

        bvh.nodes_.reserve(std::min<std::size_t>(static_cast<std::size_t>(tri_count) * 2U,
            static_cast<std::size_t>(kSpatialBvhHardMaxTriangles) * 2U));
        bvh.nodes_.push_back(SpatialBvhNode{});

        // Iterative build stack (depth bounded by kSpatialBvhHardMaxDepth = 64).
        std::vector<BuildTask> stack;
        stack.reserve(static_cast<std::size_t>(max_depth) + 2U);
        stack.push_back(BuildTask{.node_index = 0U, .begin = 0U, .count = tri_count, .depth = 0U});

        while (!stack.empty())
        {
            const BuildTask task = stack.back();
            stack.pop_back();
            bvh.max_depth_reached_ = std::max(bvh.max_depth_reached_, task.depth);

            SpatialBvhAabb node_box = EmptyAabb();
            SpatialBvhAabb centroid_box = EmptyAabb();
            for (std::uint32_t i = 0U; i < task.count; ++i)
            {
                const std::uint32_t tri_idx = bvh.ordered_indices_[task.begin + i];
                ExpandAabb(node_box, tri_bounds[tri_idx]);
                ExpandAabb(centroid_box, tri_centroids[tri_idx]);
            }

            if (task.count <= leaf_size || task.depth >= max_depth)
            {
                bvh.nodes_[task.node_index] = SpatialBvhNode{
                    .bounds = node_box,
                    .left_or_first = task.begin,
                    .right_child = 0U,
                    .count = task.count,
                };
                continue;
            }

            // Pick longest centroid-bounds axis; partition around median for guaranteed balance.
            const Float3IR extent = Sub(centroid_box.maximum, centroid_box.minimum);
            int axis = 0;
            if (extent.y > extent.x && extent.y >= extent.z)
                axis = 1;
            else if (extent.z > extent.x && extent.z > extent.y)
                axis = 2;

            const std::uint32_t mid = task.begin + (task.count / 2U);
            auto range_begin =
                bvh.ordered_indices_.begin() + static_cast<std::ptrdiff_t>(task.begin);
            auto range_mid = bvh.ordered_indices_.begin() + static_cast<std::ptrdiff_t>(mid);
            auto range_end =
                bvh.ordered_indices_.begin() + static_cast<std::ptrdiff_t>(task.begin + task.count);

            std::nth_element(range_begin, range_mid, range_end,
                [&](const std::uint32_t lhs, const std::uint32_t rhs) {
                    const float lc = Component(tri_centroids[lhs], axis);
                    const float rc = Component(tri_centroids[rhs], axis);
                    if (lc != rc)
                        return lc < rc;
                    return lhs < rhs; // deterministic tie-break
                });

            const std::uint32_t left_count = mid - task.begin;
            const std::uint32_t right_count = task.count - left_count;
            const std::uint32_t left_node = static_cast<std::uint32_t>(bvh.nodes_.size());
            const std::uint32_t right_node = left_node + 1U;
            bvh.nodes_.push_back(SpatialBvhNode{});
            bvh.nodes_.push_back(SpatialBvhNode{});

            bvh.nodes_[task.node_index] = SpatialBvhNode{
                .bounds = node_box,
                .left_or_first = left_node,
                .right_child = right_node,
                .count = 0U,
            };

            stack.push_back(BuildTask{
                .node_index = right_node,
                .begin = mid,
                .count = right_count,
                .depth = task.depth + 1U,
            });
            stack.push_back(BuildTask{
                .node_index = left_node,
                .begin = task.begin,
                .count = left_count,
                .depth = task.depth + 1U,
            });
        }
        return bvh;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(
            SpatialBvhErrorCode::AllocationFailed, "spatial BVH build allocation failed"));
    }
}

std::expected<SpatialBvh, SpatialBvhError> BuildSpatialBvh(
    const asset::SpatialMeshIR& mesh, const SpatialBvhBuildOptions& options) noexcept
{
    const std::uint32_t max_triangles =
        std::min(options.max_triangles, kSpatialBvhHardMaxTriangles);
    if (mesh.triangles.size() > max_triangles)
    {
        return std::unexpected(MakeError(SpatialBvhErrorCode::LimitExceeded,
            "spatial mesh triangle count exceeds BVH limit"));
    }

    try
    {
        std::vector<CollisionTriangle> triangles;
        triangles.reserve(mesh.triangles.size());
        const std::size_t vertex_count = mesh.vertices.size();
        for (const asset::SpatialTriangleIR& tri : mesh.triangles)
        {
            const std::uint32_t i0 = tri.vertex_indices[0];
            const std::uint32_t i1 = tri.vertex_indices[1];
            const std::uint32_t i2 = tri.vertex_indices[2];
            if (i0 >= vertex_count || i1 >= vertex_count || i2 >= vertex_count)
            {
                return std::unexpected(MakeError(SpatialBvhErrorCode::InvalidIndex,
                    "spatial mesh triangle references out-of-range vertex index"));
            }
            triangles.push_back(CollisionTriangle{
                .a = mesh.vertices[i0],
                .b = mesh.vertices[i1],
                .c = mesh.vertices[i2],
            });
        }
        return BuildSpatialBvh(triangles, options);
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(
            SpatialBvhErrorCode::AllocationFailed, "spatial mesh triangle flatten allocation failed"));
    }
}

void SpatialBvh::QueryAabb(const Float3IR& minimum, const Float3IR& maximum,
    std::vector<std::uint32_t>& out_indices) const
{
    out_indices.clear();
    if (nodes_.empty() || !IsFiniteVec3(minimum) || !IsFiniteVec3(maximum))
        return;
    if (minimum.x > maximum.x || minimum.y > maximum.y || minimum.z > maximum.z)
        return;

    const SpatialBvhAabb query_box{.minimum = minimum, .maximum = maximum};
    std::array<std::uint32_t, kSpatialBvhHardMaxDepth + 2U> stack{};
    std::size_t sp = 0U;
    stack[sp++] = 0U;

    while (sp > 0U)
    {
        const SpatialBvhNode& node = nodes_[stack[--sp]];
        if (!AabbOverlaps(node.bounds, query_box))
            continue;
        if (node.IsLeaf())
        {
            for (std::uint32_t i = 0U; i < node.count; ++i)
            {
                const std::uint32_t tri_idx = ordered_indices_[node.left_or_first + i];
                if (AabbOverlaps(TriangleAabb(triangles_[tri_idx]), query_box))
                    out_indices.push_back(tri_idx);
            }
        }
        else
        {
            stack[sp++] = node.right_child;
            stack[sp++] = node.left_or_first;
        }
    }
    std::sort(out_indices.begin(), out_indices.end());
}

std::optional<SpatialRaycastHit> SpatialBvh::Raycast(
    const Float3IR& origin, const Float3IR& direction, const float max_distance) const noexcept
{
    return RaycastImpl<false>(origin, direction, max_distance, nullptr, nullptr);
}

std::optional<SpatialRaycastHit> SpatialBvh::RaycastFiltered(
    const Float3IR& origin, const Float3IR& direction, const float max_distance,
    const SpatialHitFilter accept, const void* context) const noexcept
{
    if (accept == nullptr)
        return Raycast(origin, direction, max_distance);
    return RaycastImpl<true>(origin, direction, max_distance, accept, context);
}

template <bool Filtered>
std::optional<SpatialRaycastHit> SpatialBvh::RaycastImpl(
    const Float3IR& origin, const Float3IR& direction, const float max_distance,
    const SpatialHitFilter accept, const void* context) const noexcept
{
    if (nodes_.empty() || !IsFiniteVec3(origin) || !IsFiniteVec3(direction) ||
        !std::isfinite(max_distance) || max_distance < 0.0F)
    {
        return std::nullopt;
    }

    const float largest = std::fmax(
        std::fabs(direction.x), std::fmax(std::fabs(direction.y), std::fabs(direction.z)));
    if (!(largest > 0.0F) || !std::isfinite(largest))
        return std::nullopt;
    const Float3IR scaled{
        .x = direction.x / largest, .y = direction.y / largest, .z = direction.z / largest};
    const float len = std::sqrt(Dot(scaled, scaled));
    if (!(len > 0.0F) || !std::isfinite(len))
        return std::nullopt;
    const Float3IR unit_dir{
        .x = scaled.x / len, .y = scaled.y / len, .z = scaled.z / len};

    if (!IntersectRayAabb(nodes_[0].bounds, origin, unit_dir, max_distance).has_value())
        return std::nullopt;

    std::optional<SpatialRaycastHit> best;
    float best_t = max_distance;

    // Iterative traversal pushing farther child first so nearer child is popped first.
    std::array<std::uint32_t, kSpatialBvhHardMaxDepth + 2U> stack{};
    std::size_t sp = 0U;
    stack[sp++] = 0U;

    while (sp > 0U)
    {
        const SpatialBvhNode& node = nodes_[stack[--sp]];
        if (!IntersectRayAabb(node.bounds, origin, unit_dir, best_t).has_value())
            continue;

        if (node.IsLeaf())
        {
            for (std::uint32_t i = 0U; i < node.count; ++i)
            {
                const std::uint32_t tri_idx = ordered_indices_[node.left_or_first + i];
                const auto hit = IntersectRayTriangle<Filtered>(
                    origin, unit_dir, triangles_[tri_idx], best_t, accept, context, tri_idx);
                if (!hit)
                    continue;
                const bool strictly_nearer = !best.has_value() || hit->first < best_t;
                const bool tie_lower_index =
                    best.has_value() && hit->first == best_t && tri_idx < best->triangle_index;
                if (strictly_nearer || tie_lower_index)
                {
                    best_t = hit->first;
                    best = SpatialRaycastHit{
                        .distance = hit->first,
                        .triangle_index = tri_idx,
                        .normal = hit->second,
                    };
                }
            }
        }
        else
        {
            const auto left_t =
                IntersectRayAabb(nodes_[node.left_or_first].bounds, origin, unit_dir, best_t);
            const auto right_t =
                IntersectRayAabb(nodes_[node.right_child].bounds, origin, unit_dir, best_t);
            if (left_t && right_t)
            {
                if (*left_t <= *right_t)
                {
                    stack[sp++] = node.right_child;
                    stack[sp++] = node.left_or_first;
                }
                else
                {
                    stack[sp++] = node.left_or_first;
                    stack[sp++] = node.right_child;
                }
            }
            else if (left_t)
            {
                stack[sp++] = node.left_or_first;
            }
            else if (right_t)
            {
                stack[sp++] = node.right_child;
            }
        }
    }
    return best;
}
} // namespace omega::gameplay
