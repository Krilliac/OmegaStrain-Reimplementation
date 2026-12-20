#pragma once

#include "omega/asset/geometry_ir.h"
#include "omega/asset/spatial_mesh_ir.h"
#include "omega/gameplay/character_controller.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace omega::gameplay
{
// M3/M4 Project-Owned Deterministic Spatial BVH Broadphase & Raycast.
//
// Builds a bounded, iterative-traversal AABB BVH over CollisionTriangle spans or canonical
// asset::SpatialMeshIR geometry. Supports AABB overlap queries and Möller–Trumbore raycasts
// with slab AABB pruning. Zero recursion during traversal (fixed explicit stack). Project-owned
// acceleration structure only; asserts no retail spatial tree or collision query behavior.

inline constexpr std::uint32_t kSpatialBvhHardMaxTriangles = 1'000'000U;
inline constexpr std::uint32_t kSpatialBvhHardMaxDepth = 64U;
inline constexpr std::uint32_t kSpatialBvhMinLeafSize = 1U;
inline constexpr std::uint32_t kSpatialBvhMaxLeafSize = 64U;

struct SpatialBvhBuildOptions final
{
    std::uint32_t max_triangles = kSpatialBvhHardMaxTriangles;
    std::uint32_t max_depth = 32U;
    std::uint32_t leaf_size = 8U;

    [[nodiscard]] friend constexpr bool operator==(
        const SpatialBvhBuildOptions&, const SpatialBvhBuildOptions&) noexcept = default;
};

enum class SpatialBvhErrorCode : std::uint8_t
{
    NonFiniteGeometry = 0U,
    InvalidIndex,
    LimitExceeded,
    AllocationFailed,
};

struct SpatialBvhError final
{
    SpatialBvhErrorCode code = SpatialBvhErrorCode::NonFiniteGeometry;
    std::string message;

    [[nodiscard]] bool operator==(const SpatialBvhError&) const = default;
};

[[nodiscard]] std::string_view SpatialBvhErrorCodeName(SpatialBvhErrorCode code) noexcept;

struct SpatialBvhAabb final
{
    asset::Float3IR minimum{};
    asset::Float3IR maximum{};

    [[nodiscard]] friend constexpr bool operator==(
        const SpatialBvhAabb&, const SpatialBvhAabb&) noexcept = default;
};

struct SpatialBvhNode final
{
    SpatialBvhAabb bounds{};
    // Internal node: count == 0, left_or_first = left child index, right_child = right child index.
    // Leaf node: count > 0, left_or_first = first index in ordered_triangles_.
    std::uint32_t left_or_first = 0U;
    std::uint32_t right_child = 0U;
    std::uint32_t count = 0U;

    [[nodiscard]] constexpr bool IsLeaf() const noexcept { return count > 0U; }
};

struct SpatialRaycastHit final
{
    float distance = 0.0F;
    std::uint32_t triangle_index = 0U;
    asset::Float3IR normal{};

    [[nodiscard]] friend constexpr bool operator==(
        const SpatialRaycastHit&, const SpatialRaycastHit&) noexcept = default;
};

// Borrowed callback/context; neither is retained or owned by the BVH. u and v are the
// barycentric weights of triangle vertices b and c (not texture coordinates).
using SpatialHitFilter = bool (*)(const void* context, std::uint32_t triangle_index,
    float u, float v) noexcept;

class SpatialBvh final
{
public:
    SpatialBvh() = default;

    [[nodiscard]] bool empty() const noexcept { return triangles_.empty(); }
    [[nodiscard]] std::size_t triangle_count() const noexcept { return triangles_.size(); }
    [[nodiscard]] std::size_t node_count() const noexcept { return nodes_.size(); }
    [[nodiscard]] std::uint32_t max_depth_reached() const noexcept { return max_depth_reached_; }
    // [any thread, immutable] Return the root bounds by value. A tree with
    // no indexed triangles has no spatial extent.
    [[nodiscard]] std::optional<SpatialBvhAabb> bounds() const noexcept
    {
        if (nodes_.empty())
            return std::nullopt;
        return nodes_.front().bounds;
    }
    [[nodiscard]] std::span<const CollisionTriangle> triangles() const noexcept
    {
        return triangles_;
    }

    // [any thread; reentrant] Appends original triangle indices whose AABB overlaps [min, max]
    // into `out_indices` (cleared first). Result indices are sorted in ascending order for
    // deterministic consumption. Non-finite or inverted bounds yield an empty output.
    void QueryAabb(const asset::Float3IR& minimum, const asset::Float3IR& maximum,
        std::vector<std::uint32_t>& out_indices) const;

    // [any thread; reentrant] Casts ray `origin + t * normalize(direction)` for t in
    // [0, max_distance] against all triangles in the BVH using iterative slab AABB pruning and
    // Möller–Trumbore ray-triangle tests. Returns nearest hit (tie-breaking on lowest triangle
    // index) with a unit face normal oriented against the ray direction, or nullopt on miss or
    // non-finite/degenerate ray parameters.
    [[nodiscard]] std::optional<SpatialRaycastHit> Raycast(const asset::Float3IR& origin,
        const asset::Float3IR& direction, float max_distance) const noexcept;

    // [any thread; reentrant] Allocation-free Raycast with a borrowed synchronous filter.
    // Rejected hits do not shorten the search. nullptr accept is equivalent to Raycast.
    // The caller keeps context alive during the query and synchronizes any callback state;
    // the callback may issue nested queries but must not mutate or destroy this BVH.
    [[nodiscard]] std::optional<SpatialRaycastHit> RaycastFiltered(const asset::Float3IR& origin,
        const asset::Float3IR& direction, float max_distance, SpatialHitFilter accept,
        const void* context) const noexcept;

private:
    friend std::expected<SpatialBvh, SpatialBvhError> BuildSpatialBvh(
        std::span<const CollisionTriangle>, const SpatialBvhBuildOptions&) noexcept;

    // Borrows all inputs; owns only local query state. No allocation, retained state, or moves.
    // [any thread; reentrant] Compile-time specialization removes filter dispatch from Raycast.
    template <bool Filtered>
    [[nodiscard]] std::optional<SpatialRaycastHit> RaycastImpl(const asset::Float3IR& origin,
        const asset::Float3IR& direction, float max_distance, SpatialHitFilter accept,
        const void* context) const noexcept;

    std::vector<CollisionTriangle> triangles_;
    std::vector<std::uint32_t> ordered_indices_;
    std::vector<SpatialBvhNode> nodes_;
    std::uint32_t max_depth_reached_ = 0U;
};

// [any thread; reentrant] Builds a deterministic bounded BVH over a span of CollisionTriangles.
// Empty input produces a valid empty BVH. Rejects any non-finite vertex coordinate or triangle
// counts above `min(options.max_triangles, kSpatialBvhHardMaxTriangles)`.
[[nodiscard]] std::expected<SpatialBvh, SpatialBvhError> BuildSpatialBvh(
    std::span<const CollisionTriangle> triangles,
    const SpatialBvhBuildOptions& options = {}) noexcept;

// [any thread; reentrant] Convenience overload building directly from canonical SpatialMeshIR.
// Rejects out-of-range vertex indices or non-finite vertices.
[[nodiscard]] std::expected<SpatialBvh, SpatialBvhError> BuildSpatialBvh(
    const asset::SpatialMeshIR& mesh, const SpatialBvhBuildOptions& options = {}) noexcept;
} // namespace omega::gameplay
