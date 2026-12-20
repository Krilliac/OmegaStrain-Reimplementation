#include "omega/frontend_presentation/retail_front_end_frame.h"
#include "omega/frontend_presentation/ps2_to_pc_text_adapter.h"

#include "omega/asset/frontend_ir.h"
#include "omega/content/front_end_screen_bundle.h"
#include "omega/content/game_data_service.h"
#include "omega/frontend/compositor_math.h"
#include "omega/frontend_presentation/retail_frontend_texture_sampler.h"
#include "omega/frontend_presentation/retail_frontend_timeline.h"
#include "omega/frontend_presentation/retail_mission_ring.h"
#include "omega/frontend_text/text_layout.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace omega::frontend::presentation
{
namespace
{
// Bounds recursion over the decoded visual tree so pathological/hostile nesting
// cannot exhaust the native stack. The value is a project-owned safety policy.
inline constexpr std::uint32_t kMaximumVisualTreeDepth = 64U;

// A decrement-only append budget avoids size+count overflow and checks the
// caller's triangle ceiling before every triangle-vector mutation. Once
// exhausted, all producers stop and the frame returns LimitExceeded without
// rasterizing the bounded prefix.
struct TriangleAppendBudget final
{
    std::uint32_t remaining = 0U;
    bool exceeded = false;

    [[nodiscard]] bool TryAppend(
        std::vector<RetailFrontEndRasterTriangle>& out,
        RetailFrontEndRasterTriangle&& triangle)
    {
        if (remaining == 0U)
        {
            exceeded = true;
            return false;
        }
        out.push_back(std::move(triangle));
        --remaining;
        return true;
    }
};

[[nodiscard]] RetailFrontEndFrameError MapRasterError(
    const RetailFrontEndRasterError error) noexcept
{
    switch (error)
    {
    case RetailFrontEndRasterError::InvalidLimits:
    case RetailFrontEndRasterError::LimitExceeded:
        return RetailFrontEndFrameError::LimitExceeded;
    case RetailFrontEndRasterError::NonFiniteInput:
    case RetailFrontEndRasterError::ColorOutOfRange:
    case RetailFrontEndRasterError::DegenerateTriangle:
        return RetailFrontEndFrameError::InvalidGeometry;
    case RetailFrontEndRasterError::TextureSamplingFailure:
    case RetailFrontEndRasterError::RasterizationFailure:
        return RetailFrontEndFrameError::RasterizationFailure;
    case RetailFrontEndRasterError::ArithmeticFailure:
        return RetailFrontEndFrameError::ArithmeticFailure;
    case RetailFrontEndRasterError::AllocationFailure:
        return RetailFrontEndFrameError::AllocationFailure;
    }
    return RetailFrontEndFrameError::RasterizationFailure;
}

// Replicates the screen-space triangle kernel's degeneracy rejection exactly
// (screen_space_triangle_kernel.cpp: same double-precision Edge formula, reject
// when the signed twice area is non-finite or exactly zero). Real retail UI
// meshes carry collinear / zero-area helper triangles that the kernel refuses,
// so the compositor drops them here (fail-soft) instead of failing the screen.
// Negative (opposite-winding) area is valid and kept, matching the kernel.
[[nodiscard]] bool IsRasterizableTriangle(
    const RetailFrontEndRasterTriangle& triangle) noexcept
{
    for (const auto& vertex : triangle.vertices)
    {
        if (!std::isfinite(vertex.x) || !std::isfinite(vertex.y))
            return false;
    }
    const double ax = static_cast<double>(triangle.vertices[0U].x);
    const double ay = static_cast<double>(triangle.vertices[0U].y);
    const double bx = static_cast<double>(triangle.vertices[1U].x);
    const double by = static_cast<double>(triangle.vertices[1U].y);
    const double cx = static_cast<double>(triangle.vertices[2U].x);
    const double cy = static_cast<double>(triangle.vertices[2U].y);
    const double signed_twice_area =
        (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
    return std::isfinite(signed_twice_area) && signed_twice_area != 0.0;
}

// Preflight before any scope lookup (whose exact-identifier DFS assumes a
// validated document). A depth overflow is a hard limit error, never a partial
// frame with the tail of the visual tree silently omitted.
[[nodiscard]] bool VisualTreeDepthIsBounded(
    const asset::FrontendVisualNodeIR& node,
    const std::uint32_t depth) noexcept
{
    if (depth >= kMaximumVisualTreeDepth)
        return false;
    for (const auto& child : node.children)
    {
        if (!VisualTreeDepthIsBounded(child, depth + 1U))
            return false;
    }
    return true;
}

struct VisualParentTransform final
{
    // Scope-root through the target's parent, excluding the target's own local
    // transform (AppendVisualNodeTriangles composes that exactly once).
    AffineTransform12 world = kIdentityAffineTransform12;
    bool valid = true;
};

// Finds the transform chain from one visual scope's root to the target's parent.
// This mirrors the presentation inspector's widget_transform *
// record.world_transform rule while leaving the target local for the renderer.
// A non-finite ancestor still returns the target with valid=false so its widget
// claim can suppress the subtree instead of letting IE containment draw it.
[[nodiscard]] std::optional<VisualParentTransform> FindVisualParentTransform(
    const asset::FrontendVisualNodeIR& node,
    const asset::FrontendVisualNodeIR& target,
    const AffineTransform12& parent_world, const bool parent_valid,
    const std::uint32_t depth) noexcept
{
    if (depth >= kMaximumVisualTreeDepth)
        return std::nullopt;
    if (&node == &target)
        return VisualParentTransform{parent_world, parent_valid};

    AffineTransform12 world = parent_world;
    bool valid = parent_valid;
    if (parent_valid)
    {
        const auto composed = ComposeAffineTransforms(parent_world,
            AffineTransform12{.column_vectors = node.transform_values});
        if (composed)
            world = *composed;
        else
            valid = false;
    }
    for (const auto& child : node.children)
    {
        auto match = FindVisualParentTransform(
            child, target, world, valid, depth + 1U);
        if (match)
            return match;
    }
    return std::nullopt;
}

// One GUI widget's ownership of one IE visual node. A widget binding selects a
// resource and carries that resource's project placement, so the resolved node
// uses the owning widget's accumulated parent * local transform.
struct VisualNodeClaim final
{
    // Stable for the duration of composition: the immutable bundle owns the
    // widget tree.
    const asset::FrontendWidgetIR* owner = nullptr;
    // Nearest ancestor widget with a resolved claim. This associates nested
    // claims with one concrete shared-resource instance.
    const asset::FrontendWidgetIR* parent_owner = nullptr;
    // The scope owns both the node and any texture member it samples.
    const content::FrontEndVisualScope* scope = nullptr;
    // Includes the IE axis bridge exactly once, the widget binding chain, and
    // the visual-scope ancestors above this resource.
    AffineTransform12 world{};
    // False when this widget or any ancestor is currently hidden. Hidden claims
    // are still consumed so the IE containment walk cannot draw them instead.
    bool drawn = false;
    bool emitted = false;
};

// Widget preorder is retained within each node's claim list. A node may have
// multiple claims when several widgets instance one shared resource.
using VisualNodeClaimMap =
    std::map<const asset::FrontendVisualNodeIR*, std::vector<VisualNodeClaim>>;

// The decoded menu carries both free-standing shoulder icons and footer
// button groups. In the PC legend these are replaced by keyboard captions.
[[nodiscard]] bool IsCreationControllerArt(const asset::FrontendVisualNodeIR& node) noexcept
{
    using content::detail::FrontEndAsciiCaseEqual;
    if (FrontEndAsciiCaseEqual(node.identifier, "buttondpad") ||
        FrontEndAsciiCaseEqual(node.identifier, "buttontriangle") ||
        FrontEndAsciiCaseEqual(node.identifier, "buttonsquare"))
        return true;
    if (!node.texture_member || !node.children.empty())
        return false;
    // The paired animated brackets follow the shoulder icons, independently
    // of the selected row. The PC view already highlights the focused text.
    if (FrontEndAsciiCaseEqual(*node.texture_member, "bracket.tdx"))
        return true;
    const auto prefix = std::string_view(*node.texture_member).substr(0U, 3U);
    return FrontEndAsciiCaseEqual(prefix, "L1_") || FrontEndAsciiCaseEqual(prefix, "R1_") ||
        FrontEndAsciiCaseEqual(prefix, "L2_") || FrontEndAsciiCaseEqual(prefix, "R2_");
}

struct CreationVisualMode
{
    bool keyboard = false;
    std::optional<std::string_view> controller_selection;
};

[[nodiscard]] bool IsCreationBracket(const asset::FrontendVisualNodeIR& node) noexcept
{
    return node.children.empty() && node.texture_member &&
           content::detail::FrontEndAsciiCaseEqual(*node.texture_member, "bracket.tdx");
}

[[nodiscard]] bool IsCreationRowMarker(const asset::FrontendVisualNodeIR& node) noexcept
{
    if (!node.children.empty() || !node.texture_member)
        return false;
    using content::detail::FrontEndAsciiCaseEqual;
    const std::string_view member = *node.texture_member;
    return IsCreationBracket(node) || FrontEndAsciiCaseEqual(member.substr(0, 3), "L1_") ||
           FrontEndAsciiCaseEqual(member.substr(0, 3), "R1_") ||
           FrontEndAsciiCaseEqual(member.substr(0, 8), "triangle");
}

// Depth-first preorder over the IE visual tree: each node emits its own
// triangles under its accumulated world transform (parent_world * local), THEN
// recurses into its children. This DFS, its mixed claimed/unclaimed sibling
// ordering, and the later IE/text interleave are bounded experimental PROJECT
// policies; they do not claim a recovered retail submission order. A node whose
// declared texture member is not resolvable falls back to vertex colors.
//
// `claims` redirects children only. A claimed child is emitted in its authored
// IE sibling position, preserving this project's painter order, but under its
// owning widget's placement. Deferring it to a later widget pass would reorder
// it relative to adjacent unclaimed siblings.
//
// Animation (Phase 3b): a node carrying animation_tracks is evaluated at
// `animation_tick` via the retail timeline primitive; its interpolated positions
// (VERTEX tracks), UV offset (UVOFF tracks), and opacity (OPACITY tracks,
// multiplied into vertex-colour alpha) replace the frame-0 base values. Tick 0
// reproduces frame-0 exactly, and a node with no tracks is untouched at any tick.
// Timeline clone/evaluation failure is fail-soft: the node renders at frame-0.
//
// The walk is FAIL-SOFT and never aborts the screen: an out-of-range vertex
// index, a non-finite transform/projection/colour, or a degenerate (zero-area)
// triangle drops only that one triangle; a non-finite node world transform drops
// only that node's subtree. This is project-owned developer-preview behavior, not
// a recovered claim about retail submission or failure policy; a wholly empty
// result is still caught by the caller.
void AppendVisualNodeTriangles(const content::FrontEndVisualScope& scope,
    const asset::FrontendVisualNodeIR& node,
    const AffineTransform12& parent_world, const std::uint32_t depth,
    const asset::FrontendWidgetIR* owner_context,
    const std::uint32_t animation_tick, VisualNodeClaimMap& claims,
    TriangleAppendBudget& budget,
    RetailFrontEndFrameDiagnostics* const diag,
    std::vector<RetailFrontEndRasterTriangle>& out, const CreationVisualMode& creation = {});

// Emits claims belonging to this concrete parent-widget instance only. Claims
// for another instance of the same shared parent remain pending until that
// parent's turn, preserving parentA,childA,parentB,childB widget order. A hidden
// contextual claim is consumed without drawing. The return value distinguishes
// "claimed but hidden/already emitted" from "not claimed in this instance", for
// which the caller must use inherited IE placement.
[[nodiscard]] bool AppendClaimedVisualNode(
    const asset::FrontendVisualNodeIR& node,
    std::vector<VisualNodeClaim>& node_claims, const std::uint32_t depth,
    const asset::FrontendWidgetIR* owner_context,
    const std::uint32_t animation_tick, VisualNodeClaimMap& claims,
    TriangleAppendBudget& budget,
    RetailFrontEndFrameDiagnostics* const diag,
    std::vector<RetailFrontEndRasterTriangle>& out, const CreationVisualMode& creation)
{
    if (budget.exceeded)
        return true;
    bool has_contextual_claim = false;
    for (auto& claim : node_claims)
    {
        if (claim.parent_owner != owner_context)
            continue;
        has_contextual_claim = true;
        if (claim.emitted)
            continue;
        claim.emitted = true;
        if (!claim.drawn || claim.scope == nullptr)
            continue;
        AppendVisualNodeTriangles(*claim.scope, node, claim.world, depth,
            claim.owner, animation_tick, claims, budget, diag, out, creation);
        if (budget.exceeded)
            return true;
    }
    return has_contextual_claim;
}

// The same screen can contain flat visual nodes in two perpendicular planes.
// Decide after the widget, visual and animation transforms, before projection.
// An isolated edge-on triangle in a non-flat node must remain edge-on.
[[nodiscard]] bool UsesAlternateVisualPlane(const AffineTransform12& world,
    const std::span<const asset::Float3IR> positions) noexcept
{
    if (positions.size() < 3U)
        return false;
    const auto first = TransformPoint(world, positions.front());
    if (!first)
        return false;
    bool other_axis_varies = false;
    for (const auto& position : positions.subspan(1U))
    {
        const auto point = TransformPoint(world, position);
        if (!point || point->z != first->z)
            return false;
        other_axis_varies |= point->y != first->y;
    }
    return other_axis_varies;
}

void AppendVisualNodeTriangles(const content::FrontEndVisualScope& scope,
    const asset::FrontendVisualNodeIR& node,
    const AffineTransform12& parent_world, const std::uint32_t depth,
    const asset::FrontendWidgetIR* const owner_context,
    const std::uint32_t animation_tick, VisualNodeClaimMap& claims,
    TriangleAppendBudget& budget,
    RetailFrontEndFrameDiagnostics* const diag,
    std::vector<RetailFrontEndRasterTriangle>& out, const CreationVisualMode& creation)
{
    if (budget.exceeded || depth >= kMaximumVisualTreeDepth)
        return;

    if (creation.keyboard && IsCreationControllerArt(node))
        return;
    const AffineTransform12 local_transform{
        .column_vectors = node.transform_values,
    };
    const auto world = ComposeAffineTransforms(parent_world, local_transform);
    if (!world)
        return;
    if (diag != nullptr)
        ++diag->visual_nodes_visited;

    // Animation: evaluate this node's tracks at the tick. On success the cloned
    // instance owns the interpolated positions and any resolved opacity / UV
    // offset; on failure (or with no tracks) the base frame-0 values are used.
    // The instance outlives the triangle loop so `effective_positions` stays valid.
    const std::vector<asset::Float3IR>* effective_positions = &node.positions;
    RgbaF opacity_modulation{1.0F, 1.0F, 1.0F, 1.0F};
    std::optional<asset::FrontendUvIR> uv_offset;
    std::optional<RetailFrontendVisualInstanceState> instance;
    if (!node.animation_tracks.empty())
    {
        auto cloned = CloneRetailFrontendVisualInstance(node);
        if (cloned)
        {
            const RetailFrontendTimelineInput timeline_input{
                .live_tick = animation_tick,
                .authored_timeline_tick = static_cast<float>(animation_tick),
            };
            const auto evaluation = EvaluateRetailFrontendTimeline(
                *cloned, node, timeline_input);
            if (evaluation)
            {
                instance = std::move(*cloned);
                if (instance->positions().size() == node.positions.size())
                    effective_positions = &instance->positions();
                if (instance->opacity())
                    opacity_modulation.alpha = *instance->opacity();
                if (instance->uv_offset_u() || instance->uv_offset_v())
                    uv_offset = asset::FrontendUvIR{
                        .u = instance->uv_offset_u().value_or(0.0F),
                        .v = instance->uv_offset_v().value_or(0.0F),
                    };
                if (diag != nullptr)
                    ++diag->animated_nodes;
            }
        }
    }

    // Fail-soft texture resolution within the node's owning scope. A missing or
    // absent texture member draws with vertex colors only.
    const content::FrontEndTextureBinding* texture = nullptr;
    if (node.texture_member)
        texture = scope.FindTexture(*node.texture_member);

    const bool alternate_plane = !node.triangles.empty() &&
        UsesAlternateVisualPlane(*world, *effective_positions);
    for (const auto& source_triangle : node.triangles)
    {
        RetailFrontEndRasterTriangle triangle{.texture = texture};
        bool vertices_valid = true;
        for (std::size_t vertex_index = 0U;
             vertex_index < triangle.vertices.size(); ++vertex_index)
        {
            const std::uint16_t position_index =
                source_triangle.position_indices[vertex_index];
            const std::uint16_t uv_index =
                source_triangle.uv_indices[vertex_index];
            const std::uint16_t color_index =
                source_triangle.color_indices[vertex_index];
            if (position_index >= effective_positions->size() ||
                uv_index >= node.uvs.size() ||
                color_index >= node.colors.size())
            {
                vertices_valid = false;
                if (diag != nullptr)
                    ++diag->triangles_skipped_out_of_range;
                break;
            }

            auto transformed = TransformPoint(
                *world, (*effective_positions)[position_index]);
            if (!transformed)
            {
                vertices_valid = false;
                if (diag != nullptr)
                    ++diag->triangles_skipped_non_finite;
                break;
            }
            // Keep the accumulated matrix intact for siblings and descendants.
            if (alternate_plane)
                std::swap(transformed->y, transformed->z);
            const auto projected = ProjectInterfaceElementPoint(*transformed);
            if (!projected)
            {
                vertices_valid = false;
                if (diag != nullptr)
                    ++diag->triangles_skipped_non_finite;
                break;
            }
            // Depth is not taken from projected Z. The experimental compositor
            // uses a project-owned preorder painter policy because decoded IE
            // nodes can project outside [0,1]; treating that value as raster
            // depth would reject otherwise valid decoded data. The project
            // submission ordinal overwrites this placeholder after the walk.
            const auto modulation = ModulateVertexColor(
                node.colors[color_index], opacity_modulation);
            if (!modulation)
            {
                vertices_valid = false;
                if (diag != nullptr)
                    ++diag->triangles_skipped_non_finite;
                break;
            }

            // Animated UV scroll: apply the resolved offset with unit scale
            // ((uv+offset-0.5)*1+0.5 == uv+offset); fail-soft to the base UV.
            asset::FrontendUvIR normalized_st = node.uvs[uv_index];
            if (uv_offset)
            {
                const auto scrolled = TransformUv(normalized_st, *uv_offset,
                    asset::FrontendUvIR{.u = 1.0F, .v = 1.0F});
                if (scrolled)
                    normalized_st = *scrolled;
            }

            triangle.vertices[vertex_index] = RetailFrontEndRasterVertex{
                .x = projected->raster_position.x,
                .y = projected->raster_position.y,
                .depth_rank = 0.0F,
                .normalized_st = normalized_st,
                .modulation = *modulation,
            };
        }
        if (!vertices_valid)
            continue;
        if (!IsRasterizableTriangle(triangle))
        {
            if (diag != nullptr)
                ++diag->triangles_skipped_degenerate;
            continue;
        }
        if (!budget.TryAppend(out, std::move(triangle)))
            return;
        if (diag != nullptr)
        {
            ++diag->ie_triangles_emitted;
            if (alternate_plane)
                ++diag->alternate_plane_triangles;
        }
    }

    // The creation menu also contains unused marker templates. Only the
    // bound button owns a live row. Its rectangle is in absolute GUI space,
    // while the bracket and button icons are relative to the row center.
    const bool marker_group = creation.controller_selection &&
        std::any_of(node.children.begin(), node.children.end(), IsCreationBracket);
    std::optional<AffineTransform12> marker_world;
    if (marker_group && owner_context && IsSelectableRetailButton(*owner_context) &&
        owner_context->identifier == *creation.controller_selection)
    {
        const auto group = claims.find(&node);
        if (group != claims.end() &&
            std::any_of(group->second.begin(), group->second.end(), [&](const auto& claim) {
                return claim.owner == owner_context && claim.drawn;
            }))
        {
            const auto& rect = owner_context->rectangle;
            auto anchor = kInterfaceElementAxisBridge;
            anchor.column_vectors[9] = rect.left + 0.5F * rect.width;
            anchor.column_vectors[11] = rect.top - 0.5F * rect.height;
            // The binding narrows the arrow rows relative to the shoulder rows.
            if (owner_context->binding)
                anchor.column_vectors[0] = std::abs(owner_context->binding->transform_values[0]);
            marker_world = anchor;
        }
    }

    for (const auto& child : node.children)
    {
        const auto claim_entry = claims.find(&child);
        const bool claimed = claim_entry != claims.end() &&
            AppendClaimedVisualNode(child, claim_entry->second, depth + 1U,
                owner_context, animation_tick, claims, budget, diag, out, creation);
        if (!claimed)
        {
            const bool marker = marker_group && IsCreationRowMarker(child);
            if (!marker || marker_world)
                AppendVisualNodeTriangles(scope, child, marker ? *marker_world : *world,
                    depth + 1U, owner_context, animation_tick, claims, budget, diag, out, creation);
        }
        if (budget.exceeded)
            return;
    }
}

// Records widget claims in bounded depth-first preorder. `world` is this
// widget's already-composed world transform. A widget without a binding passes
// it through unchanged. A non-finite binding transform marks that whole subtree
// not drawn while still collecting its claims, so its art cannot leak back in
// through IE containment. Current IR visibility is propagated through ancestors
// in the same way. `false` reports a depth-limit hit so the caller can fail
// closed instead of leaving deeper nodes accidentally unclaimed.
[[nodiscard]] bool CollectVisualNodeClaims(
    const content::FrontEndScreenBundle& bundle,
    const asset::FrontendWidgetIR& widget, const std::uint32_t depth,
    const bool parentless, const AffineTransform12& world,
    const bool ancestors_drawn, const bool transform_valid,
    const asset::FrontendWidgetIR* const parent_claim_owner,
    VisualNodeClaimMap& claims)
{
    if (depth >= kMaximumVisualTreeDepth)
        return false;
    const bool drawn = ancestors_drawn && transform_valid && widget.visible;

    bool claimed = false;
    if (widget.binding)
    {
        const auto* const scope =
            bundle.FindVisualScope(widget.binding->scope_reference);
        const auto* const node = bundle.ResolveVisualBinding(widget, parentless);
        if (scope != nullptr && node != nullptr)
        {
            const auto visual_parent = FindVisualParentTransform(
                scope->document().root, *node, kIdentityAffineTransform12,
                true, 0U);
            AffineTransform12 claim_world = world;
            bool claim_transform_valid =
                transform_valid && visual_parent && visual_parent->valid;
            if (claim_transform_valid)
            {
                const auto composed =
                    ComposeAffineTransforms(world, visual_parent->world);
                if (composed)
                    claim_world = *composed;
                else
                    claim_transform_valid = false;
            }
            claims[node].push_back(VisualNodeClaim{
                .owner = &widget,
                .parent_owner = parent_claim_owner,
                .scope = scope,
                .world = claim_world,
                .drawn = drawn && claim_transform_valid,
                .emitted = false,
            });
            claimed = true;
        }
    }

    bool complete = true;
    const auto* const child_parent_claim_owner =
        claimed ? &widget : parent_claim_owner;
    for (const auto& child : widget.children)
    {
        AffineTransform12 child_world = world;
        bool child_transform_valid = transform_valid;
        if (child.binding)
        {
            if (transform_valid)
            {
                const auto composed = ComposeAffineTransforms(world,
                    AffineTransform12{
                        .column_vectors = child.binding->transform_values});
                if (composed)
                    child_world = *composed;
                else
                    child_transform_valid = false;
            }
        }
        complete = CollectVisualNodeClaims(bundle, child, depth + 1U, false,
                       child_world, drawn, child_transform_valid,
                       child_parent_claim_owner, claims) &&
            complete;
    }
    return complete;
}

// A large bounding box alone would also match a frame with an empty center.
// Test the already validated triangles at the centers of 25 canvas cells.
// This is a preview heuristic for geometry and vertex modulation only. It
// neither samples textures nor claims the group is opaque at every pixel.
[[nodiscard]] bool CoversPreviewCanvas(
    std::span<const RetailFrontEndRasterTriangle> group) noexcept
{
    constexpr int grid = 5;
    for (int row = 0; row < grid; ++row)
    {
        const double y = (row + 0.5) * kCanonicalRasterHeight / grid;
        for (int column = 0; column < grid; ++column)
        {
            const double x = (column + 0.5) * kCanonicalRasterWidth / grid;
            const auto edge = [x, y](const RetailFrontEndRasterVertex& a,
                                  const RetailFrontEndRasterVertex& b) {
                return (static_cast<double>(b.x) - a.x) * (y - a.y) -
                    (static_cast<double>(b.y) - a.y) * (x - a.x);
            };
            const auto covers = [&](const RetailFrontEndRasterTriangle& t) {
                const auto& [a, b, c] = t.vertices;
                if (a.modulation.alpha < 0.99F || b.modulation.alpha < 0.99F ||
                    c.modulation.alpha < 0.99F)
                    return false;
                const double ab = edge(a, b);
                const double bc = edge(b, c);
                const double ca = edge(c, a);
                return (ab >= 0 && bc >= 0 && ca >= 0) ||
                    (ab <= 0 && bc <= 0 && ca <= 0);
            };
            if (std::none_of(group.begin(), group.end(), covers))
                return false;
        }
    }
    return true;
}

struct PrimaryVisualGroup final
{
    const content::FrontEndVisualScope& scope;
    std::size_t end = 0U;
};

// Emits claims unreachable from the primary IE root (for example, a shared
// resource in another scope) in widget preorder. Claims reachable through the IE
// walk have already been consumed in their authored IE sibling positions.
void AppendWidgetVisualTriangles(const content::FrontEndScreenBundle& bundle,
    const asset::FrontendWidgetIR& widget, const std::uint32_t depth,
    const bool parentless, VisualNodeClaimMap& claims,
    PrimaryVisualGroup& primary,
    const std::uint32_t animation_tick,
    TriangleAppendBudget& budget,
    RetailFrontEndFrameDiagnostics* const diag,
    std::vector<RetailFrontEndRasterTriangle>& out, const CreationVisualMode& creation = {})
{
    if (budget.exceeded || depth >= kMaximumVisualTreeDepth)
        return;

    if (widget.binding)
    {
        if (const auto* const node =
                bundle.ResolveVisualBinding(widget, parentless);
            node != nullptr)
        {
            const auto claim_entry = claims.find(node);
            if (claim_entry != claims.end())
            {
                for (auto& claim : claim_entry->second)
                {
                    if (claim.owner != &widget || claim.emitted)
                        continue;
                    claim.emitted = true;
                    if (!claim.drawn || claim.scope == nullptr)
                        continue;
                    const auto first = out.size();
                    AppendVisualNodeTriangles(*claim.scope, *node, claim.world,
                        0U, claim.owner, animation_tick, claims, budget, diag,
                        out, creation);
                    if (budget.exceeded)
                        return;
                    // Only consider the first nonempty group immediately
                    // following the root. A later modal or button stays above
                    // both layers. Rotate before submission ranks are assigned.
                    if (parentless)
                        primary.end = out.size();
                    else if (depth == 1U && first != 0U && first == primary.end &&
                        first < out.size() && claim.scope != &primary.scope &&
                        widget.kind == asset::FrontendWidgetKind::Container &&
                        widget.children.empty() &&
                        CoversPreviewCanvas(std::span(out).subspan(first)))
                    {
                        std::rotate(out.begin(),
                            out.begin() + static_cast<std::ptrdiff_t>(first),
                            out.end());
                        if (diag != nullptr)
                            diag->shared_backdrop_triangles =
                                static_cast<std::uint32_t>(out.size() - first);
                    }
                }
            }
        }
    }

    for (const auto& child : widget.children)
    {
        AppendWidgetVisualTriangles(bundle, child, depth + 1U, false, claims,
            primary, animation_tick, budget, diag, out, creation);
        if (budget.exceeded)
            return;
    }
}

// ---- Phase 2: GUI text pass ----------------------------------------------

[[nodiscard]] frontend::HorizontalTextAlignment MapHorizontalAlignment(
    const std::optional<asset::FrontendTextAlignment>& alignment) noexcept
{
    if (!alignment)
        return frontend::HorizontalTextAlignment::Left;
    switch (*alignment)
    {
    case asset::FrontendTextAlignment::Right:
        return frontend::HorizontalTextAlignment::Right;
    case asset::FrontendTextAlignment::Center:
        return frontend::HorizontalTextAlignment::Center;
    case asset::FrontendTextAlignment::Left:
        break;
    }
    return frontend::HorizontalTextAlignment::Left;
}

// Emits one atlas-textured quad (two triangles) for a laid-out glyph. The glyph
// rectangle is in canonical GUI space (Y up); GuiToCanonicalRaster bridges each
// corner to the 640x448 raster (x+320, 224-y). The glyph's atlas UV rectangle
// (already normalized) maps corner-for-corner. Fail-soft: a corner that will not
// bridge to a finite raster point drops the whole glyph.
[[nodiscard]] bool AppendGlyphQuad(const frontend::TextGlyphQuad& glyph,
    const content::FrontEndTextureBinding* const atlas, const RgbaF& color,
    TriangleAppendBudget& budget,
    std::vector<RetailFrontEndRasterTriangle>& out)
{
    if (budget.exceeded)
        return false;
    struct Corner
    {
        float gui_x;
        float gui_y;
        float u;
        float v;
    };
    const std::array<Corner, 4U> corners{
        Corner{glyph.left, glyph.top, glyph.uv.u_left, glyph.uv.v_top},
        Corner{glyph.right, glyph.top, glyph.uv.u_right, glyph.uv.v_top},
        Corner{glyph.right, glyph.bottom, glyph.uv.u_right, glyph.uv.v_bottom},
        Corner{glyph.left, glyph.bottom, glyph.uv.u_left, glyph.uv.v_bottom},
    };
    std::array<RetailFrontEndRasterVertex, 4U> vertices;
    for (std::size_t index = 0U; index < corners.size(); ++index)
    {
        const auto raster = GuiToCanonicalRaster(
            Point2F{corners[index].gui_x, corners[index].gui_y});
        if (!raster)
            return true;
        vertices[index] = RetailFrontEndRasterVertex{
            .x = raster->x,
            .y = raster->y,
            .depth_rank = 0.0F,
            .normalized_st = asset::FrontendUvIR{.u = corners[index].u,
                .v = corners[index].v},
            .modulation = color,
        };
    }
    // Two triangles: (0,1,2) and (0,2,3). Degenerate glyph boxes are dropped by
    // the shared rasterizability test, same as IE geometry.
    RetailFrontEndRasterTriangle first{
        .vertices = {vertices[0U], vertices[1U], vertices[2U]},
        .texture = atlas,
    };
    RetailFrontEndRasterTriangle second{
        .vertices = {vertices[0U], vertices[2U], vertices[3U]},
        .texture = atlas,
    };
    if (IsRasterizableTriangle(first) &&
        !budget.TryAppend(out, std::move(first)))
    {
        return false;
    }
    if (IsRasterizableTriangle(second) &&
        !budget.TryAppend(out, std::move(second)))
    {
        return false;
    }
    return true;
}

// Depth-first over the GUI widget tree. Each visible Text/Button widget carrying
// a text reference resolves its string (bundle string table, falling back to the
// reference text itself), its font and font atlas (bundle resolvers), lays the
// glyphs out with LayoutRetailText inside the widget rectangle, and appends
// atlas-textured glyph quads. Appending text after IE geometry is the same
// experimental PROJECT painter policy as the IE DFS; it is not a recovered
// retail interleave. Fail-soft: a missing string/font/atlas or a failed layout
// skips that widget, never the screen.
// Phase-3 selection affordance: the focused menu label is drawn in this colour
// instead of its authored colour so the player can see the current selection.
// Project-owned (the retail selected-button visual is not yet reverse-engineered).
inline constexpr RgbaF kRetailSelectionHighlightColor{1.0F, 0.85F, 0.20F, 1.0F};

// Constant inter-glyph tracking, in canonical GUI units, that the retail text
// pass adds on top of each glyph's atlas cell width.
//
// Recovered by MEASUREMENT against the retail reference captures, not from the
// disassembly and not decoded from any shipped file, so the exact integer is a
// PROJECT value fitted to that measurement. Method: for a label whose widget
// rectangle is known from its .GUI document, the horizontal screen mapping is
// pinned by two left-aligned labels whose first glyph lands on their box's left
// edge; each neighbouring glyph pair then yields (measured advance - atlas cell
// width). Over 35 such pairs spanning CALLOUT, DEFAULT and LARGEFNT on two
// captured screens the difference is 2.00 canonical units (sigma 0.48, standard
// error 0.08) and shows no dependence on glyph width or font size, so it is a
// constant and not a scale. The fit is corroborated by a centered label: with
// this constant the predicted origin of the centered on-line label falls within
// 0.1 units of its captured ink.
//
// Without it every string is roughly a sixth too narrow and reads as a
// different, cramped typeface even though the glyphs are the retail glyphs.
inline constexpr float kRetailGlyphTracking = 2.0F;

void AppendGuiTextTriangles(const content::FrontEndScreenBundle& bundle,
    const asset::FrontendWidgetIR& widget, const std::uint32_t depth,
    const std::string_view selected_identifier,
    std::span<const std::string_view>& remaining_labels,
    const bool adapt_ps2_text_for_pc,
    TriangleAppendBudget& budget,
    RetailFrontEndFrameDiagnostics* const diag,
    std::vector<RetailFrontEndRasterTriangle>& out)
{
    if (budget.exceeded || depth >= kMaximumVisualTreeDepth)
        return;
    // Current IR visibility gates the whole subtree. This also makes a runtime-
    // hidden ancestor suppress descendant text consistently with visual claims.
    if (!widget.visible)
        return;

    // Consume an ordinal even for an authored label or a missing reference.
    // Otherwise a name could be attributed to a different profile row.
    std::string_view pc_label;
    if (!remaining_labels.empty() && IsSelectableRetailButton(widget))
    {
        pc_label = remaining_labels.front();
        remaining_labels = remaining_labels.subspan(1U);
    }

    const bool is_text_widget =
        widget.kind == asset::FrontendWidgetKind::Text ||
        widget.kind == asset::FrontendWidgetKind::Button;
    if (is_text_widget && widget.text_reference)
    {
        if (diag != nullptr)
            ++diag->text_widgets_seen;

        std::string_view text;
        std::string adapted_text;
        bool supplied_by_pc = false;
        float legend_extension = 0.0F;
        // Retail localization convention (matches game_data_service's validation):
        // a widget text reference is a "$name" key; the string-table lookup strips
        // the leading '$'. RetailStringTableIR::Find lowercases the query to match
        // the decoder's already-lowercased entry keys.
        std::string_view lookup_key = *widget.text_reference;
        if (!lookup_key.empty() && lookup_key.front() == '$')
            lookup_key.remove_prefix(1U);
        if (const auto* const entry = bundle.strings().Find(lookup_key))
        {
            if (adapt_ps2_text_for_pc)
            {
                using content::detail::FrontEndAsciiCaseEqual;
                const bool legend = bundle.key() == content::FrontEndScreenKey::CreateAgent &&
                    widget.kind == asset::FrontendWidgetKind::Text;
                if (legend && FrontEndAsciiCaseEqual(entry->value, "modify"))
                {
                    text = "Body Q/E  Head H";
                    legend_extension = 68.0F;
                }
                else if (legend && FrontEndAsciiCaseEqual(entry->value, "rotate"))
                {
                    text = "Rotate A/D";
                    legend_extension = 24.0F;
                }
                else if (legend && FrontEndAsciiCaseEqual(entry->value, "navigate"))
                    text = "Nav (W/S)";
                else if (legend && FrontEndAsciiCaseEqual(entry->value, "save"))
                    text = "Save (F4)";
                else
                {
                    adapted_text = AdaptPs2TextForPc(entry->value);
                    text = adapted_text;
                }
            }
            else
            {
                text = entry->value;
            }
            if (diag != nullptr)
                ++diag->strings_resolved;
        }
        else if (widget.text_reference->empty() && !pc_label.empty() &&
            pc_label.size() <= kPcProfileLabelMaxBytes &&
            std::all_of(pc_label.begin(), pc_label.end(),
                [](unsigned char c) { return c >= 0x20U && c <= 0x7EU; }))
        {
            text = pc_label;
            supplied_by_pc = true;
            if (diag != nullptr)
                ++diag->pc_labels_resolved;
        }
        else
        {
            // A "$name" reference with no entry in the static string table is
            // runtime-filled dynamic content (mission names, live agent/rank
            // stats, chat) that a static screen render does not have. Render
            // NOTHING for it -- drawing the raw key here overlaps the screen's
            // real static labels (e.g. the Command Center hub's 38 dynamic
            // placeholders piling onto MODIFY AGENT / MEDALS / OMEGA STRAIN).
            // text stays empty -> no glyphs emitted below; children still recurse.
            if (diag != nullptr)
                ++diag->strings_missing;
        }

        const retail::FntV3IR* const font =
            bundle.ResolveFontReference(widget.font_reference);
        const content::FrontEndTextureBinding* const atlas =
            font != nullptr ? bundle.ResolveFontAtlas(*font) : nullptr;
        if (font != nullptr && atlas != nullptr)
        {
            if (diag != nullptr)
                ++diag->fonts_resolved;

            // Retail front-end strings are ASCII; each byte is one codepoint.
            std::u32string codepoints;
            try
            {
                codepoints.reserve(text.size());
                for (const unsigned char byte : text)
                    codepoints.push_back(static_cast<char32_t>(byte));
            }
            catch (const std::bad_alloc&)
            {
                return;
            }

            const bool is_selected = !selected_identifier.empty() &&
                widget.identifier == selected_identifier;
            const RgbaF color = is_selected
                ? kRetailSelectionHighlightColor
                : (widget.text_color
                          ? RgbaF{widget.text_color->red, widget.text_color->green,
                                widget.text_color->blue, widget.text_color->alpha}
                          : RgbaF{1.0F, 1.0F, 1.0F, 1.0F});

            // The font's own glyph row height is the line step, so the vertical
            // centering below centers the GLYPH CELL in the authored widget box
            // -- the placement recovered from the retail captures. Falling back
            // to the box height (the previous step) only happens for a font
            // whose glyph records disagree on their row height, which no
            // shipped retail font does.
            const float line_step =
                font->LineCellHeight(
                        static_cast<float>(atlas->image().height))
                    .value_or(widget.rectangle.height);

            // The animated selector can slide inside the button bounds.
            // Reserve the middle quarter of the canvas for a centered PC
            // caption, without changing the hit box or any disc text.
            auto rect = widget.rectangle;
            // Extend only replacement captions into the space freed by the
            // shoulder icons. Original widget and hit rectangles stay intact.
            rect.left -= legend_extension;
            rect.width += legend_extension;
            constexpr float pc_column = kCanonicalRasterWidth * 0.25F;
            if (supplied_by_pc && rect.width > pc_column &&
                widget.text_alignment == asset::FrontendTextAlignment::Center)
            {
                rect.left += (rect.width - pc_column) * 0.5F;
                rect.width = pc_column;
            }
            const frontend::TextLayoutOptions options{
                .rectangle = {.left = rect.left, .top = rect.top,
                    .width = rect.width, .height = rect.height},
                .atlas_extent = {.width =
                                     static_cast<float>(atlas->image().width),
                    .height = static_cast<float>(atlas->image().height)},
                .line_origin_step = line_step,
                .horizontal_alignment =
                    MapHorizontalAlignment(widget.text_alignment),
                .vertical_alignment = frontend::VerticalTextAlignment::Center,
                .wrap_mode = frontend::TextWrapMode::ExplicitNewlinesOnly,
                .ellipsis_mode = supplied_by_pc
                    ? frontend::TextEllipsisMode::LiteralThreeDots
                    : frontend::TextEllipsisMode::Disabled,
                .pair_adjustments = {},
                .limits = {.maximum_codepoints =
                               frontend::kMaximumTextLayoutCodepoints,
                    .maximum_lines = frontend::kMaximumTextLayoutLines,
                    .maximum_glyphs = frontend::kMaximumTextLayoutGlyphs,
                    .maximum_pair_adjustments =
                        frontend::kMaximumTextLayoutPairAdjustments,
                    .maximum_output_bytes =
                        frontend::kMaximumTextLayoutOutputBytes},
                .glyph_tracking = kRetailGlyphTracking,
                .vertical_origin = frontend::GlyphVerticalOrigin::LineOrigin,
            };

            auto layout = frontend::LayoutRetailText(
                *font, std::u32string_view(codepoints), options);
            if (supplied_by_pc && layout && layout->ellipsized)
            {
                // Keep a distinguishing final digit when only the added
                // tracking pushes a PC caption past the selector. Retain
                // the original ellipsis if native spacing also falls short.
                auto compact = options;
                compact.glyph_tracking = 0.0F;
                auto full = frontend::LayoutRetailText(
                    *font, std::u32string_view(codepoints), compact);
                if (full && !full->ellipsized)
                    layout = std::move(full);
            }
            if (layout)
            {
                bool emitted = false;
                for (const auto& glyph : layout->glyphs)
                {
                    const auto prior = out.size();
                    if (!AppendGlyphQuad(glyph, atlas, color, budget, out))
                        return;
                    if (supplied_by_pc && glyph.source_index && color.alpha > 0.0F &&
                        out.size() == prior + 2U)
                    {
                        const auto& a = out[prior].vertices[0U];
                        const auto& b = out[prior].vertices[2U];
                        emitted |= std::min(a.x, b.x) < kCanonicalRasterWidth &&
                            std::max(a.x, b.x) > 0.0F &&
                            std::min(a.y, b.y) < kCanonicalRasterHeight &&
                            std::max(a.y, b.y) > 0.0F;
                    }
                    if (diag != nullptr)
                        ++diag->glyph_quads_emitted;
                }
                if (diag != nullptr && emitted)
                    ++diag->pc_labels_emitted;
            }
            else if (diag != nullptr)
            {
                ++diag->text_layouts_failed;
            }
        }
        else if (diag != nullptr)
        {
            ++diag->fonts_missing;
        }
    }

    for (const auto& child : widget.children)
    {
        AppendGuiTextTriangles(bundle, child, depth + 1U, selected_identifier,
            remaining_labels, adapt_ps2_text_for_pc, budget, diag, out);
        if (budget.exceeded)
            return;
    }
}
} // namespace

bool RetailWidgetContainsRasterPoint(const asset::FrontendWidgetRectangleIR& rect,
    const double x, const double y) noexcept
{
    if (!std::isfinite(rect.width) || !std::isfinite(rect.height) ||
        rect.width <= 0.0F || rect.height <= 0.0F ||
        !(x >= 0.0 && x < kRetailFrontEndFrameWidth &&
          y >= 0.0 && y < kRetailFrontEndFrameHeight))
        return false;
    const auto origin = GuiToCanonicalRaster({rect.left, rect.top});
    return origin && x >= origin->x && y >= origin->y &&
        x - origin->x < rect.width && y - origin->y < rect.height;
}

RetailFrontEndFrameResult ComposeRetailFrontEndFrame(
    const content::FrontEndScreenBundle& bundle,
    const RetailFrontEndRasterLimits limits,
    RetailFrontEndFrameDiagnostics* const diagnostics,
    const std::string_view selected_widget_identifier,
    const std::uint32_t animation_tick,
    const RetailFrontEndRasterExecutor executor,
    std::span<const std::string_view> pc_profile_labels,
    const bool adapt_ps2_text_for_pc) noexcept
{
    if (diagnostics != nullptr)
        *diagnostics = {};
    if (!bundle.presentation_capability().valid())
        return std::unexpected(RetailFrontEndFrameError::InvalidRetailCapability);
    if (limits.maximum_triangles == 0U ||
        limits.maximum_triangles > kRetailFrontEndRasterMaximumTriangles)
    {
        return std::unexpected(RetailFrontEndFrameError::LimitExceeded);
    }

    const auto& root_widget = bundle.widget_document().root;
    if (root_widget.kind != asset::FrontendWidgetKind::Container ||
        !root_widget.visible || !root_widget.binding)
    {
        return std::unexpected(RetailFrontEndFrameError::UnsupportedRootWidget);
    }

    // Validate every immutable scope before ResolveVisualBinding performs its
    // exact-identifier DFS. A too-deep scope is rejected as one frame-level
    // limit error; no partially walked visual tree can reach publication.
    for (const auto& [unused_scope_name, visual_scope] : bundle.visual_scopes())
    {
        (void)unused_scope_name;
        if (!VisualTreeDepthIsBounded(visual_scope.document().root, 0U))
            return std::unexpected(RetailFrontEndFrameError::LimitExceeded);
    }

    // The root GUI widget selects the screen's visual scope and, parentless,
    // resolves the root IE node. The whole IE subtree below it is the screen.
    const auto* const scope =
        bundle.FindVisualScope(root_widget.binding->scope_reference);
    const auto* const root_visual = bundle.ResolveVisualBinding(root_widget, true);
    if (scope == nullptr || root_visual == nullptr)
        return std::unexpected(RetailFrontEndFrameError::MissingRootVisualBinding);

    // Apply the default IE (X,Y) to raster (X,Z) bridge once above both
    // transform chains. The alternate vertical axis for a flat node is a
    // local projection choice and never changes this hierarchy.
    const AffineTransform12 binding_transform{
        .column_vectors = root_widget.binding->transform_values,
    };
    const auto bridged_initial_world =
        ComposeAffineTransforms(kInterfaceElementAxisBridge, binding_transform);
    if (!bridged_initial_world)
        return std::unexpected(RetailFrontEndFrameError::TransformFailure);
    const AffineTransform12 initial_world = *bridged_initial_world;
    std::vector<RetailFrontEndRasterTriangle> triangles;
    TriangleAppendBudget triangle_budget{
        .remaining = limits.maximum_triangles,
        .exceeded = false,
    };
    try
    {
        VisualNodeClaimMap claims;
        if (!CollectVisualNodeClaims(bundle, root_widget, 0U, true,
                initial_world, true, true, nullptr, claims))
        {
            return std::unexpected(RetailFrontEndFrameError::LimitExceeded);
        }
        PrimaryVisualGroup primary{*scope};
        CreationVisualMode creation{};
        if (bundle.key() == content::FrontEndScreenKey::CreateAgent)
        {
            creation.keyboard = adapt_ps2_text_for_pc;
            if (!creation.keyboard && !selected_widget_identifier.empty())
                creation.controller_selection = selected_widget_identifier;
        }
        AppendWidgetVisualTriangles(bundle, root_widget, 0U, true, claims,
            primary, animation_tick, triangle_budget, diagnostics, triangles, creation);
        if (triangle_budget.exceeded)
            return std::unexpected(RetailFrontEndFrameError::LimitExceeded);
        // Phase 2 GUI text pass. The experimental PROJECT policy appends glyph
        // quads after IE geometry so submission ordinals draw them on top.
        // Public evidence does not establish the retail IE/text interleave.
        if (bundle.key() != content::FrontEndScreenKey::LoadAgent)
            pc_profile_labels = {};
        AppendGuiTextTriangles(bundle, bundle.widget_document().root, 0U,
            selected_widget_identifier, pc_profile_labels, adapt_ps2_text_for_pc,
            triangle_budget, diagnostics, triangles);
        if (triangle_budget.exceeded)
            return std::unexpected(RetailFrontEndFrameError::LimitExceeded);
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(RetailFrontEndFrameError::AllocationFailure);
    }
    if (triangles.empty())
        return std::unexpected(RetailFrontEndFrameError::MissingRootVisualBinding);

    // Assign each triangle its submission ordinal as depth_rank, normalized into
    // (0, 1). A later triangle gets a strictly larger rank and the CPU raster's
    // GEQUAL (larger-is-nearer) keep makes it cover earlier ones. This is the
    // experimental project-owned painter policy, not a recovered retail order.
    const float ordinal_scale = static_cast<float>(triangles.size() + 1U);
    for (std::size_t triangle_index = 0U; triangle_index < triangles.size();
         ++triangle_index)
    {
        const float rank =
            static_cast<float>(triangle_index + 1U) / ordinal_scale;
        for (auto& vertex : triangles[triangle_index].vertices)
            vertex.depth_rank = rank;
    }

    if (diagnostics != nullptr)
        diagnostics->total_triangles =
            static_cast<std::uint32_t>(triangles.size());

    auto rasterized = RasterizeRetailFrontEndTriangles(
        triangles, RgbaF{0.0F, 0.0F, 0.0F, 1.0F}, limits, executor);
    if (!rasterized)
        return std::unexpected(MapRasterError(rasterized.error()));
    if (diagnostics != nullptr)
    {
        diagnostics->frame_width = rasterized->width;
        diagnostics->frame_height = rasterized->height;
    }
    return std::move(*rasterized);
}

namespace
{
[[nodiscard]] bool AsciiEqualIgnoreCase(
    const std::string_view a, const std::string_view b) noexcept
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0U; i < a.size(); ++i)
    {
        const unsigned char ca = static_cast<unsigned char>(a[i]);
        const unsigned char cb = static_cast<unsigned char>(b[i]);
        const unsigned char ua = (ca >= 'a' && ca <= 'z') ? static_cast<unsigned char>(ca - 32U) : ca;
        const unsigned char ub = (cb >= 'a' && cb <= 'z') ? static_cast<unsigned char>(cb - 32U) : cb;
        if (ua != ub)
            return false;
    }
    return true;
}

[[nodiscard]] const asset::FrontendVisualNodeIR* FindVisualNodeByExactId(
    const asset::FrontendVisualNodeIR& root,
    const std::string_view identifier) noexcept
{
    if (root.identifier == identifier)
        return &root;
    for (const auto& child : root.children)
    {
        if (const auto* match = FindVisualNodeByExactId(child, identifier); match != nullptr)
            return match;
    }
    return nullptr;
}

[[nodiscard]] const asset::FrontendVisualNodeIR* FindVisualNodeCaseInsensitive(
    const asset::FrontendVisualNodeIR& root,
    const std::string_view identifier) noexcept
{
    if (AsciiEqualIgnoreCase(root.identifier, identifier))
        return &root;
    for (const auto& child : root.children)
    {
        if (const auto* match = FindVisualNodeCaseInsensitive(child, identifier); match != nullptr)
            return match;
    }
    return nullptr;
}

[[nodiscard]] const asset::FrontendWidgetIR* FindWidgetConst(
    const asset::FrontendWidgetIR& root,
    const std::string_view identifier) noexcept
{
    if (root.identifier == identifier)
        return &root;
    for (const auto& child : root.children)
    {
        if (const auto* match = FindWidgetConst(child, identifier); match != nullptr)
            return match;
    }
    return nullptr;
}

[[nodiscard]] asset::FrontendWidgetIR* FindWidgetMutable(
    asset::FrontendWidgetIR& root,
    const std::string_view identifier) noexcept
{
    if (root.identifier == identifier)
        return &root;
    for (auto& child : root.children)
    {
        if (auto* match = FindWidgetMutable(child, identifier); match != nullptr)
            return match;
    }
    return nullptr;
}

[[nodiscard]] const content::FrontEndTextureBinding* FindTextureInScope(
    const content::FrontEndVisualScope& scope,
    const std::string_view member) noexcept
{
    if (const auto* exact = scope.FindTexture(member); exact != nullptr)
        return exact;
    for (const auto& [name, tex] : scope.textures())
    {
        const std::size_t dot = name.rfind('.');
        if (dot != std::string::npos &&
            AsciiEqualIgnoreCase(std::string_view(name).substr(0U, dot), member))
        {
            return &tex;
        }
    }
    return nullptr;
}

[[nodiscard]] std::uint8_t FloatChannelToByte(const float value) noexcept
{
    const float clamped = std::clamp(value, 0.0F, 1.0F);
    return static_cast<std::uint8_t>(std::clamp(std::lround(clamped * 255.0F), 0L, 255L));
}

[[nodiscard]] RetailFrontEndFrameResult RasterizeOrderedTrianglesPorterDuff(
    const std::span<const RetailFrontEndRasterTriangle> triangles,
    const RgbaF clear_color) noexcept
{
    constexpr std::uint32_t kW = kCanonicalRasterWidth;
    constexpr std::uint32_t kH = kCanonicalRasterHeight;
    constexpr std::size_t kPixelCount = static_cast<std::size_t>(kW) * kH;

    std::vector<RgbaF> fb;
    std::vector<std::uint8_t> rgba8;
    try
    {
        fb.assign(kPixelCount, clear_color);
        rgba8.resize(kPixelCount * 4U);
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(RetailFrontEndFrameError::AllocationFailure);
    }

    std::map<const content::FrontEndTextureBinding*, RetailFrontEndValidatedTexture> tex_cache;
    const auto resolve_tex =
        [&tex_cache](const content::FrontEndTextureBinding* binding)
        -> const RetailFrontEndValidatedTexture* {
        if (binding == nullptr)
            return nullptr;
        if (const auto it = tex_cache.find(binding); it != tex_cache.end())
            return &it->second;
        auto validated = ValidateRetailFrontEndTexture(*binding);
        if (!validated)
            return nullptr;
        const auto [inserted, ok] = tex_cache.emplace(binding, std::move(*validated));
        (void)ok;
        return &inserted->second;
    };

    for (const auto& tri : triangles)
    {
        if (!IsRasterizableTriangle(tri))
            continue;
        const auto& v0 = tri.vertices[0U];
        const auto& v1 = tri.vertices[1U];
        const auto& v2 = tri.vertices[2U];
        const double area2 =
            (static_cast<double>(v1.x) - v0.x) * (static_cast<double>(v2.y) - v0.y) -
            (static_cast<double>(v1.y) - v0.y) * (static_cast<double>(v2.x) - v0.x);
        if (!std::isfinite(area2) || area2 == 0.0)
            continue;
        const double inv_area2 = 1.0 / area2;

        const float min_xf = std::floor(std::min({v0.x, v1.x, v2.x}));
        const float max_xf = std::ceil(std::max({v0.x, v1.x, v2.x}));
        const float min_yf = std::floor(std::min({v0.y, v1.y, v2.y}));
        const float max_yf = std::ceil(std::max({v0.y, v1.y, v2.y}));
        const std::int32_t x0 = std::max<std::int32_t>(0, static_cast<std::int32_t>(min_xf));
        const std::int32_t x1 = std::min<std::int32_t>(
            static_cast<std::int32_t>(kW) - 1, static_cast<std::int32_t>(max_xf));
        const std::int32_t y0 = std::max<std::int32_t>(0, static_cast<std::int32_t>(min_yf));
        const std::int32_t y1 = std::min<std::int32_t>(
            static_cast<std::int32_t>(kH) - 1, static_cast<std::int32_t>(max_yf));
        if (x0 > x1 || y0 > y1)
            continue;

        const RetailFrontEndValidatedTexture* const tex = resolve_tex(tri.texture);
        const bool positive = area2 > 0.0;

        for (std::int32_t py = y0; py <= y1; ++py)
        {
            const double sy = static_cast<double>(py) + 0.5;
            for (std::int32_t px = x0; px <= x1; ++px)
            {
                const double sx = static_cast<double>(px) + 0.5;
                const double e0 =
                    (static_cast<double>(v2.x) - v1.x) * (sy - v1.y) -
                    (static_cast<double>(v2.y) - v1.y) * (sx - v1.x);
                const double e1 =
                    (static_cast<double>(v0.x) - v2.x) * (sy - v2.y) -
                    (static_cast<double>(v0.y) - v2.y) * (sx - v2.x);
                const double e2 =
                    (static_cast<double>(v1.x) - v0.x) * (sy - v0.y) -
                    (static_cast<double>(v1.y) - v0.y) * (sx - v0.x);
                const bool inside = positive
                    ? (e0 >= 0.0 && e1 >= 0.0 && e2 >= 0.0)
                    : (e0 <= 0.0 && e1 <= 0.0 && e2 <= 0.0);
                if (!inside)
                    continue;

                const float w0 = static_cast<float>(e0 * inv_area2);
                const float w1 = static_cast<float>(e1 * inv_area2);
                const float w2 = static_cast<float>(e2 * inv_area2);

                RgbaF src{
                    .red = std::clamp(w0 * v0.modulation.red + w1 * v1.modulation.red +
                                          w2 * v2.modulation.red,
                                      0.0F, 1.0F),
                    .green = std::clamp(w0 * v0.modulation.green + w1 * v1.modulation.green +
                                            w2 * v2.modulation.green,
                                        0.0F, 1.0F),
                    .blue = std::clamp(w0 * v0.modulation.blue + w1 * v1.modulation.blue +
                                           w2 * v2.modulation.blue,
                                       0.0F, 1.0F),
                    .alpha = std::clamp(w0 * v0.modulation.alpha + w1 * v1.modulation.alpha +
                                            w2 * v2.modulation.alpha,
                                        0.0F, 1.0F),
                };
                if (tex != nullptr)
                {
                    const asset::FrontendUvIR st{
                        .u = w0 * v0.normalized_st.u + w1 * v1.normalized_st.u +
                             w2 * v2.normalized_st.u,
                        .v = w0 * v0.normalized_st.v + w1 * v1.normalized_st.v +
                             w2 * v2.normalized_st.v,
                    };
                    const auto sample = SampleRetailFrontEndTextureBilinearRepeat(*tex, st);
                    if (!sample)
                        continue;
                    src.red = std::clamp(src.red * sample->modulation.red, 0.0F, 1.0F);
                    src.green = std::clamp(src.green * sample->modulation.green, 0.0F, 1.0F);
                    src.blue = std::clamp(src.blue * sample->modulation.blue, 0.0F, 1.0F);
                    if (sample->alpha_contribution ==
                        RetailFrontEndTextureAlphaContribution::Palette)
                    {
                        src.alpha = std::clamp(src.alpha * sample->modulation.alpha, 0.0F, 1.0F);
                    }
                }
                if (src.alpha <= 0.002F)
                    continue;

                RgbaF& dst = fb[static_cast<std::size_t>(py) * kW + static_cast<std::size_t>(px)];
                const float one_minus_src = 1.0F - src.alpha;
                const float out_a = src.alpha + dst.alpha * one_minus_src;
                if (out_a > 1.0e-6F)
                {
                    const float dst_weight = dst.alpha * one_minus_src;
                    dst.red = (src.red * src.alpha + dst.red * dst_weight) / out_a;
                    dst.green = (src.green * src.alpha + dst.green * dst_weight) / out_a;
                    dst.blue = (src.blue * src.alpha + dst.blue * dst_weight) / out_a;
                    dst.alpha = out_a;
                }
            }
        }
    }

    for (std::size_t i = 0U; i < kPixelCount; ++i)
    {
        rgba8[i * 4U + 0U] = FloatChannelToByte(fb[i].red);
        rgba8[i * 4U + 1U] = FloatChannelToByte(fb[i].green);
        rgba8[i * 4U + 2U] = FloatChannelToByte(fb[i].blue);
        rgba8[i * 4U + 3U] = FloatChannelToByte(fb[i].alpha);
    }
    return OwnedRgba8Frame{
        .width = kW,
        .height = kH,
        .pixels = std::move(rgba8),
    };
}

void BlendStraightRgbaOverPixel(
    std::vector<std::uint8_t>& rgba8, const std::uint32_t width, const std::uint32_t height,
    const std::int32_t px, const std::int32_t py,
    const float sr, const float sg, const float sb, const float sa) noexcept
{
    if (px < 0 || py < 0 ||
        px >= static_cast<std::int32_t>(width) || py >= static_cast<std::int32_t>(height) ||
        sa <= 0.002F)
    {
        return;
    }
    const std::size_t off =
        (static_cast<std::size_t>(py) * width + static_cast<std::size_t>(px)) * 4U;
    const float dr = static_cast<float>(rgba8[off + 0U]) / 255.0F;
    const float dg = static_cast<float>(rgba8[off + 1U]) / 255.0F;
    const float db = static_cast<float>(rgba8[off + 2U]) / 255.0F;
    const float da = static_cast<float>(rgba8[off + 3U]) / 255.0F;
    const float inv_sa = 1.0F - std::clamp(sa, 0.0F, 1.0F);
    const float out_a = std::clamp(sa + da * inv_sa, 0.0F, 1.0F);
    if (out_a <= 1.0e-6F)
        return;
    const float dw = da * inv_sa;
    rgba8[off + 0U] = FloatChannelToByte((sr * sa + dr * dw) / out_a);
    rgba8[off + 1U] = FloatChannelToByte((sg * sa + dg * dw) / out_a);
    rgba8[off + 2U] = FloatChannelToByte((sb * sa + db * dw) / out_a);
    rgba8[off + 3U] = FloatChannelToByte(out_a);
}

void BlendFillBox(
    std::vector<std::uint8_t>& rgba8, const std::uint32_t width, const std::uint32_t height,
    const float cx, const float cy, const float radius,
    const float r, const float g, const float b, const float a) noexcept
{
    const std::int32_t x0 = static_cast<std::int32_t>(std::floor(cx - radius));
    const std::int32_t x1 = static_cast<std::int32_t>(std::ceil(cx + radius));
    const std::int32_t y0 = static_cast<std::int32_t>(std::floor(cy - radius));
    const std::int32_t y1 = static_cast<std::int32_t>(std::ceil(cy + radius));
    const float r2 = radius * radius;
    for (std::int32_t y = y0; y <= y1; ++y)
    {
        for (std::int32_t x = x0; x <= x1; ++x)
        {
            const float dx = (static_cast<float>(x) + 0.5F) - cx;
            const float dy = (static_cast<float>(y) + 0.5F) - cy;
            const float d2 = dx * dx + dy * dy;
            if (d2 <= r2)
            {
                const float falloff =
                    radius > 1.0F ? std::clamp((radius - std::sqrt(d2)) * 1.35F, 0.0F, 1.0F) : 1.0F;
                BlendStraightRgbaOverPixel(rgba8, width, height, x, y, r, g, b, a * falloff);
            }
        }
    }
}

void BlendExteriorBackdrop(
    OwnedRgba8Frame& frame,
    const std::uint8_t r, const std::uint8_t g, const std::uint8_t b, const std::uint8_t a) noexcept
{
    const std::size_t pixels = static_cast<std::size_t>(frame.width) * frame.height;
    const float br = static_cast<float>(r) / 255.0F;
    const float bg = static_cast<float>(g) / 255.0F;
    const float bb = static_cast<float>(b) / 255.0F;
    const float ba = static_cast<float>(a) / 255.0F;
    for (std::size_t i = 0U; i < pixels; ++i)
    {
        const std::size_t off = i * 4U;
        const float fa = static_cast<float>(frame.pixels[off + 3U]) / 255.0F;
        if (fa >= 0.996F)
            continue;
        const float fr = static_cast<float>(frame.pixels[off + 0U]) / 255.0F;
        const float fg = static_cast<float>(frame.pixels[off + 1U]) / 255.0F;
        const float fb = static_cast<float>(frame.pixels[off + 2U]) / 255.0F;
        const float inv_fa = 1.0F - fa;
        const float out_a = fa + ba * inv_fa;
        if (out_a > 1.0e-6F)
        {
            const float bw = ba * inv_fa;
            frame.pixels[off + 0U] = FloatChannelToByte((fr * fa + br * bw) / out_a);
            frame.pixels[off + 1U] = FloatChannelToByte((fg * fa + bg * bw) / out_a);
            frame.pixels[off + 2U] = FloatChannelToByte((fb * fa + bb * bw) / out_a);
            frame.pixels[off + 3U] = FloatChannelToByte(out_a);
        }
    }
}

void EmitUnclaimedSubtreeTriangles(
    const content::FrontEndVisualScope& scope,
    const asset::FrontendVisualNodeIR& node,
    const AffineTransform12& parent_world,
    const std::uint32_t depth,
    const std::uint32_t animation_tick,
    const bool mirror_x_around_center,
    const bool force_visible_colors,
    TriangleAppendBudget& budget,
    std::vector<RetailFrontEndRasterTriangle>& out,
    const RgbaF* override_tint = nullptr)
{
    VisualNodeClaimMap empty_claims;
    const std::size_t start_tri = out.size();
    AppendVisualNodeTriangles(scope, node, parent_world, depth, nullptr,
        animation_tick, empty_claims, budget, nullptr, out);
    if (mirror_x_around_center || override_tint != nullptr || force_visible_colors)
    {
        for (std::size_t idx = start_tri; idx < out.size(); ++idx)
        {
            for (auto& v : out[idx].vertices)
            {
                if (mirror_x_around_center)
                    v.x = static_cast<float>(kCanonicalRasterWidth) - v.x;
                if (override_tint != nullptr)
                {
                    v.modulation = *override_tint;
                }
                else if (force_visible_colors && v.modulation.alpha < 0.05F)
                {
                    v.modulation.alpha = 1.0F;
                }
            }
        }
    }
}

[[nodiscard]] bool AppendFontTextInRect(
    const retail::FntV3IR* const font,
    const content::FrontEndTextureBinding* const atlas,
    const std::string_view text,
    const asset::FrontendWidgetRectangleIR& gui_rect,
    const frontend::HorizontalTextAlignment halign,
    const frontend::VerticalTextAlignment valign,
    const frontend::TextWrapMode wrap_mode,
    const RgbaF color,
    TriangleAppendBudget& budget,
    std::vector<RetailFrontEndRasterTriangle>& out)
{
    if (font == nullptr || atlas == nullptr || text.empty())
        return true;
    std::u32string codepoints;
    try
    {
        codepoints.reserve(text.size());
        for (const unsigned char b : text)
            codepoints.push_back(static_cast<char32_t>(b));
    }
    catch (const std::bad_alloc&)
    {
        return false;
    }

    const float line_step =
        font->LineCellHeight(static_cast<float>(atlas->image().height))
            .value_or(gui_rect.height > 0.0F ? gui_rect.height : 16.0F);
    auto clamped_rect = gui_rect;
    const float max_gui_right = static_cast<float>(kCanonicalRasterWidth) * 0.5F - 6.0F;
    if (clamped_rect.left + clamped_rect.width > max_gui_right &&
        clamped_rect.left < max_gui_right)
    {
        clamped_rect.width = std::max(32.0F, max_gui_right - clamped_rect.left);
    }

    const frontend::TextLayoutOptions options{
        .rectangle = {.left = clamped_rect.left,
            .top = clamped_rect.top,
            .width = clamped_rect.width,
            .height = clamped_rect.height},
        .atlas_extent = {.width = static_cast<float>(atlas->image().width),
            .height = static_cast<float>(atlas->image().height)},
        .line_origin_step = line_step,
        .horizontal_alignment = halign,
        .vertical_alignment = valign,
        .wrap_mode = wrap_mode,
        .ellipsis_mode = wrap_mode == frontend::TextWrapMode::SpacesAndExplicitNewlines
            ? frontend::TextEllipsisMode::Disabled
            : frontend::TextEllipsisMode::LiteralThreeDots,
        .pair_adjustments = {},
        .limits = {.maximum_codepoints = frontend::kMaximumTextLayoutCodepoints,
            .maximum_lines = frontend::kMaximumTextLayoutLines,
            .maximum_glyphs = frontend::kMaximumTextLayoutGlyphs,
            .maximum_pair_adjustments = frontend::kMaximumTextLayoutPairAdjustments,
            .maximum_output_bytes = frontend::kMaximumTextLayoutOutputBytes},
        .glyph_tracking = kRetailGlyphTracking,
        .vertical_origin = frontend::GlyphVerticalOrigin::LineOrigin,
    };
    const auto layout = frontend::LayoutRetailText(*font, std::u32string_view(codepoints), options);
    if (!layout)
        return true;
    for (const auto& glyph : layout->glyphs)
    {
        if (!AppendGlyphQuad(glyph, atlas, color, budget, out))
            return false;
    }
    return true;
}

void EmitWidgetSubtreeBoundVisuals(
    const content::FrontEndScreenBundle& bundle,
    const asset::FrontendWidgetIR& widget,
    const AffineTransform12& parent_world,
    const std::uint32_t animation_tick,
    VisualNodeClaimMap& claims,
    TriangleAppendBudget& budget,
    std::vector<RetailFrontEndRasterTriangle>& out)
{
    if (!widget.visible || budget.exceeded)
        return;
    AffineTransform12 node_world = parent_world;
    if (widget.binding)
    {
        if (const auto composed = ComposeAffineTransforms(
                parent_world, AffineTransform12{.column_vectors = widget.binding->transform_values});
            composed)
        {
            node_world = *composed;
        }
        else
        {
            return;
        }
        if (const auto* const scope = bundle.FindVisualScope(widget.binding->scope_reference);
            scope != nullptr)
        {
            const std::string_view res = widget.binding->resource_reference.empty()
                ? std::string_view(widget.identifier)
                : std::string_view(widget.binding->resource_reference);
            const auto* visual = scope->FindResource(res);
            if (visual == nullptr)
                visual = FindVisualNodeByExactId(scope->document().root, res);
            if (visual != nullptr)
            {
                const auto parent_tx = FindVisualParentTransform(
                    scope->document().root, *visual, kIdentityAffineTransform12, true, 0U);
                AffineTransform12 node_parent = node_world;
                if (parent_tx && parent_tx->valid)
                {
                    if (const auto merged = ComposeAffineTransforms(node_world, parent_tx->world); merged)
                        node_parent = *merged;
                }
                AppendVisualNodeTriangles(*scope, *visual, node_parent, 0U, &widget,
                    animation_tick, claims, budget, nullptr, out);
            }
        }
    }
    for (const auto& child : widget.children)
    {
        EmitWidgetSubtreeBoundVisuals(
            bundle, child, parent_world, animation_tick, claims, budget, out);
    }
}

void EmitWidgetSubtreeText(
    const content::FrontEndScreenBundle& bundle,
    const asset::FrontendWidgetIR& widget,
    const std::string_view selected_identifier,
    const std::map<std::string_view, std::string_view>& text_overrides,
    const bool adapt_ps2_text_for_pc,
    TriangleAppendBudget& budget,
    std::vector<RetailFrontEndRasterTriangle>& out)
{
    if (!widget.visible || budget.exceeded)
        return;

    const bool has_text_kind = widget.kind == asset::FrontendWidgetKind::Text ||
        widget.kind == asset::FrontendWidgetKind::Button;
    if (has_text_kind)
    {
        std::string_view resolved_text;
        std::string adapted;
        if (const auto ov = text_overrides.find(widget.identifier); ov != text_overrides.end())
        {
            resolved_text = ov->second;
        }
        else if (widget.text_reference && !widget.text_reference->empty())
        {
            if (widget.text_reference->front() != '$')
            {
                resolved_text = *widget.text_reference;
            }
            else if (const auto* entry =
                         bundle.strings().Find(std::string_view(*widget.text_reference).substr(1U));
                     entry != nullptr)
            {
                if (adapt_ps2_text_for_pc)
                {
                    adapted = AdaptPs2TextForPc(entry->value);
                    resolved_text = adapted;
                }
                else
                {
                    resolved_text = entry->value;
                }
            }
        }

        if (!resolved_text.empty())
        {
            const retail::FntV3IR* font = bundle.ResolveFontReference(widget.font_reference);
            if (font == nullptr)
                font = bundle.ResolveFont("");
            const content::FrontEndTextureBinding* atlas =
                font != nullptr ? bundle.ResolveFontAtlas(*font) : nullptr;
            const bool selected =
                !selected_identifier.empty() && widget.identifier == selected_identifier;
            const RgbaF color = selected
                ? kRetailSelectionHighlightColor
                : (widget.text_color
                          ? RgbaF{widget.text_color->red, widget.text_color->green,
                                widget.text_color->blue, widget.text_color->alpha}
                          : RgbaF{1.0F, 1.0F, 1.0F, 1.0F});
            if (!AppendFontTextInRect(font, atlas, resolved_text, widget.rectangle,
                    MapHorizontalAlignment(widget.text_alignment),
                    frontend::VerticalTextAlignment::Center,
                    frontend::TextWrapMode::ExplicitNewlinesOnly, color, budget, out))
            {
                return;
            }
        }
    }

    for (const auto& child : widget.children)
    {
        EmitWidgetSubtreeText(bundle, child, selected_identifier, text_overrides,
            adapt_ps2_text_for_pc, budget, out);
    }
}

[[nodiscard]] std::string_view CommandCenterBandTextureMember(
    const std::string_view level_code) noexcept
{
    struct Mapping { std::string_view code; std::string_view tdx; };
    static constexpr std::array<Mapping, 18U> kTable{{
        {"BELARUS1", "BELARUS1.TDX"},
        {"BELARUS2", "BELARUS2.TDX"},
        {"CHECHNYA", "CHENYA.TDX"},
        {"ITALY", "ITALY.TDX"},
        {"KYRGSTAN", "KRYGYSTAN.TDX"},
        {"LORELEI", "LORELEI.TDX"},
        {"MINSK", "MINSK.TDX"},
        {"MNTNEGR1", "MONTENEGRO.TDX"},
        {"MYANMAR", "MYANMAR.TDX"},
        {"TOKYO", "TOKYO.TDX"},
        {"TORONTO1", "TORONTO1.TDX"},
        {"TORONTO2", "TORONTO2.TDX"},
        {"TORONTO3", "TORONTO3.TDX"},
        {"TRAINING", "TRAINING.TDX"},
        {"UKRAINE", "UKRAINE.TDX"},
        {"YEMEN1", "YEMEN1.TDX"},
        {"YEMEN2", "YEMEN2.TDX"},
        {"ZURICH", "ZURICH.TDX"},
    }};
    for (const auto& m : kTable)
    {
        if (AsciiEqualIgnoreCase(level_code, m.code))
            return m.tdx;
    }
    return "IPCACENTER1_UNLOCKED.TDX";
}

[[nodiscard]] std::size_t ResolveCommandCenterRingMarkerIndex(
    const std::size_t selected_mission_index,
    const std::size_t mission_count) noexcept
{
    constexpr std::size_t kRingDotCount = 18U;
    const std::size_t clamped_count = std::clamp<std::size_t>(mission_count, 1U, kRingDotCount);
    const std::size_t slot = selected_mission_index % clamped_count;
    // Slot 0 anchors at measured marker 2 (observed MissionSelect default);
    // slots 1..17 advance monotonically around the 18 ring dot markers (3..18, 1).
    return 1U + ((slot + 1U) % kRingDotCount);
}

void AppendCommandCenterRingQuad(const float min_x, const float min_y,
    const float max_x, const float max_y, const RgbaF color,
    const content::FrontEndTextureBinding* const texture,
    TriangleAppendBudget& budget,
    std::vector<RetailFrontEndRasterTriangle>& out)
{
    const auto make_v = [&](const float x, const float y, const float u, const float v) noexcept {
        return RetailFrontEndRasterVertex{
            .x = x,
            .y = y,
            .depth_rank = 0.0F,
            .normalized_st = asset::FrontendUvIR{.u = u, .v = v},
            .modulation = color,
        };
    };
    RetailFrontEndRasterTriangle tri_a{
        .vertices = {make_v(min_x, min_y, 0.0F, 0.0F),
            make_v(max_x, min_y, 1.0F, 0.0F),
            make_v(max_x, max_y, 1.0F, 1.0F)},
        .texture = texture,
    };
    RetailFrontEndRasterTriangle tri_b{
        .vertices = {make_v(min_x, min_y, 0.0F, 0.0F),
            make_v(max_x, max_y, 1.0F, 1.0F),
            make_v(min_x, max_y, 0.0F, 1.0F)},
        .texture = texture,
    };
    if (IsRasterizableTriangle(tri_a))
        (void)budget.TryAppend(out, std::move(tri_a));
    if (IsRasterizableTriangle(tri_b))
        (void)budget.TryAppend(out, std::move(tri_b));
}

void AppendCommandCenterRadialStandIn(const float center_x, const float center_y,
    const float width, const float height, const RgbaF center_color,
    TriangleAppendBudget& budget,
    std::vector<RetailFrontEndRasterTriangle>& out)
{
    if (!std::isfinite(center_x) || !std::isfinite(center_y) ||
        !std::isfinite(width) || !std::isfinite(height) || width <= 0.0F || height <= 0.0F)
    {
        return;
    }
    constexpr std::uint32_t kSteps = 16U;
    constexpr float kTwoPi = 6.2831853071795864769F;
    const float hw = width * 0.5F;
    const float hh = height * 0.5F;
    const RgbaF rim_col{
        .red = center_color.red, .green = center_color.green, .blue = center_color.blue, .alpha = 0.0F};
    const RetailFrontEndRasterVertex c_v{
        .x = center_x, .y = center_y, .depth_rank = 0.0F,
        .normalized_st = {.u = 0.5F, .v = 0.5F}, .modulation = center_color};
    const auto rim_v = [&](const std::uint32_t step) noexcept {
        const float angle = (kTwoPi * static_cast<float>(step % kSteps)) / static_cast<float>(kSteps);
        const float co = std::cos(angle);
        const float si = std::sin(angle);
        return RetailFrontEndRasterVertex{
            .x = center_x + hw * co, .y = center_y + hh * si, .depth_rank = 0.0F,
            .normalized_st = {.u = 0.5F + 0.5F * co, .v = 0.5F + 0.5F * si},
            .modulation = rim_col};
    };
    for (std::uint32_t step = 0U; step < kSteps && !budget.exceeded; ++step)
    {
        RetailFrontEndRasterTriangle wedge{
            .vertices = {c_v, rim_v(step), rim_v(step + 1U)}, .texture = nullptr};
        if (IsRasterizableTriangle(wedge))
            (void)budget.TryAppend(out, std::move(wedge));
    }
}

void AppendDynamicCommandCenterRingTriangles(
    const RetailMissionRingTextures& textures,
    const std::size_t selected_marker_index,
    const std::uint32_t completed_mission_mask,
    TriangleAppendBudget& budget,
    std::vector<RetailFrontEndRasterTriangle>& out)
{
    if (selected_marker_index == kRetailMissionRingMissionSelectMarkerIndex &&
        (completed_mission_mask & 0x3FFFFU) == 0U)
    {
        const std::size_t before = out.size();
        AppendRetailMissionRingTriangles(
            textures, out, RetailMissionRingObservedForm::MissionSelect);
        const std::size_t added = out.size() - before;
        if (added >= budget.remaining)
        {
            out.resize(before + budget.remaining);
            budget.remaining = 0U;
            budget.exceeded = true;
        }
        else
        {
            budget.remaining -= static_cast<std::uint32_t>(added);
        }
        return;
    }

    constexpr RgbaF kUnity{1.0F, 1.0F, 1.0F, 127.0F / 128.0F};
    constexpr RgbaF kCursorStandIn{0.42F, 0.86F, 1.0F, 0.96F};
    constexpr RgbaF kClearedHaloColor{0.18F, 0.94F, 0.62F, 0.86F};
    constexpr RgbaF kClearedActiveHalo{0.20F, 0.94F, 0.62F, 0.56F};
    constexpr RgbaF kClearedDotTint{0.58F, 1.0F, 0.80F, 127.0F / 128.0F};
    if (textures.band != nullptr)
    {
        AppendCommandCenterRingQuad(kRetailMissionRingBandMinimumX, kRetailMissionRingBandMinimumY,
            kRetailMissionRingBandMaximumX, kRetailMissionRingBandMaximumY,
            kUnity, textures.band, budget, out);
    }

    const auto markers = RetailMissionRingMarkers();
    const auto emit_marker = [&](const float cx, const float cy, const float w, const float h,
                                 const content::FrontEndTextureBinding* const tex,
                                 const RgbaF quad_col,
                                 const RgbaF stand_in_col) {
        if (tex != nullptr)
        {
            AppendCommandCenterRingQuad(cx - w * 0.5F, cy - h * 0.5F,
                cx + w * 0.5F, cy + h * 0.5F, quad_col, tex, budget, out);
        }
        else
        {
            AppendCommandCenterRadialStandIn(cx, cy, w, h, stand_in_col, budget, out);
        }
    };

    for (std::size_t idx = 0U; idx < markers.size() && !budget.exceeded; ++idx)
    {
        if (idx == 0U)
            continue;
        const auto& m = markers[idx];
        const bool is_mission_dot = (idx >= 1U && idx <= 18U);
        const std::size_t mission_slot = is_mission_dot ? ((idx + 16U) % 18U) : 0U;
        const bool is_cleared = is_mission_dot &&
            ((completed_mission_mask & (1U << static_cast<std::uint32_t>(mission_slot))) != 0U);

        if (idx == selected_marker_index)
        {
            if (is_cleared)
            {
                // Soft emerald-cyan cleared ring aura behind the active cursor halo.
                AppendCommandCenterRadialStandIn(m.center_x, m.center_y,
                    kRetailMissionRingHighlightWidth * 1.18F,
                    kRetailMissionRingHighlightHeight * 1.18F,
                    kClearedActiveHalo, budget, out);
            }
            // Dynamic selected mission node: emit cursor halo + icon + highlighted dot at active node.
            emit_marker(m.center_x, m.center_y,
                kRetailMissionRingHighlightWidth, kRetailMissionRingHighlightHeight,
                textures.For(RetailMissionRingTextureRole::SelectedHalo), kUnity, kCursorStandIn);
            emit_marker(m.center_x + kRetailMissionRingSelectedIconOffsetX,
                m.center_y + kRetailMissionRingSelectedIconOffsetY,
                kRetailMissionRingHighlightWidth, kRetailMissionRingHighlightHeight,
                textures.For(RetailMissionRingTextureRole::SelectedIcon), kUnity, kCursorStandIn);
            if (textures.highlighted_dot != nullptr)
            {
                emit_marker(m.center_x, m.center_y, m.width, m.height,
                    textures.highlighted_dot, is_cleared ? kClearedDotTint : kUnity, kCursorStandIn);
            }
            continue;
        }
        if (is_cleared)
        {
            // Distinct emerald-cyan cleared ring-node halo + luminous tinted dot.
            AppendCommandCenterRadialStandIn(m.center_x, m.center_y,
                m.width * 1.34F, m.height * 1.34F, kClearedHaloColor, budget, out);
            const content::FrontEndTextureBinding* const cleared_tex =
                textures.highlighted_dot != nullptr
                    ? textures.highlighted_dot
                    : textures.For(RetailMissionRingTextureRole::PlainDot);
            emit_marker(m.center_x, m.center_y, m.width, m.height,
                cleared_tex, kClearedDotTint, kClearedHaloColor);
            continue;
        }
        if (idx == kRetailMissionRingMissionSelectMarkerIndex)
        {
            // Restore unselected plain dot on marker 2 when cursor has moved to another mission node.
            emit_marker(m.center_x, m.center_y, m.width, m.height,
                textures.For(RetailMissionRingTextureRole::PlainDot), kUnity, kUnity);
            continue;
        }
        if (!m.emits_opaque_pass)
            continue;
        emit_marker(m.center_x, m.center_y, m.width, m.height,
            textures.For(m.opaque_role), kUnity, kUnity);
    }
}

void DrawArcadeTargetLockArcs(
    std::vector<std::uint8_t>& rgba8, const std::uint32_t width, const std::uint32_t height,
    const float cx, const float cy, const float radius, const bool draw_arcs) noexcept
{
    constexpr float kTwoPi = 6.2831853071795864769F;
    if (draw_arcs)
    {
        // Four tactical green corner arcs around (cx, cy) with dark contrast backing.
        constexpr std::array<float, 4U> kArcStarts{0.18F, 1.75F, 3.32F, 4.89F};
        constexpr float kArcSpan = 1.21F;
        constexpr int kSteps = 22;
        for (const float a0 : kArcStarts)
        {
            for (int step = 0; step <= kSteps; ++step)
            {
                const float angle = a0 + (kArcSpan * static_cast<float>(step)) / static_cast<float>(kSteps);
                const float px = cx + std::cos(angle) * radius;
                const float py = cy + std::sin(angle) * radius;
                BlendFillBox(rgba8, width, height, px, py, 2.3F, 0.02F, 0.09F, 0.04F, 0.78F);
            }
        }
        for (const float a0 : kArcStarts)
        {
            for (int step = 0; step <= kSteps; ++step)
            {
                const float angle = a0 + (kArcSpan * static_cast<float>(step)) / static_cast<float>(kSteps);
                const float px = cx + std::cos(angle) * radius;
                const float py = cy + std::sin(angle) * radius;
                BlendFillBox(rgba8, width, height, px, py, 1.45F, 0.22F, 0.98F, 0.36F, 0.96F);
            }
        }
    }
    // Crisp dark-backed green center pip so exact lock center reads cleanly at 1280x896.
    (void)kTwoPi;
    BlendFillBox(rgba8, width, height, cx, cy, 3.1F, 0.02F, 0.09F, 0.04F, 0.80F);
    BlendFillBox(rgba8, width, height, cx, cy, 1.9F, 0.24F, 1.0F, 0.38F, 0.98F);
}

void DrawArcadeAimCrosshairOverlay(
    std::vector<std::uint8_t>& rgba8, const std::uint32_t width, const std::uint32_t height,
    const float cx, const float cy, const bool draw_ticks) noexcept
{
    if (draw_ticks)
    {
        for (int d = 6; d <= 14; ++d)
        {
            const float fd = static_cast<float>(d);
            BlendFillBox(rgba8, width, height, cx - fd, cy, 1.9F, 0.02F, 0.08F, 0.04F, 0.72F);
            BlendFillBox(rgba8, width, height, cx + fd, cy, 1.9F, 0.02F, 0.08F, 0.04F, 0.72F);
            BlendFillBox(rgba8, width, height, cx, cy - fd, 1.9F, 0.02F, 0.08F, 0.04F, 0.72F);
            BlendFillBox(rgba8, width, height, cx, cy + fd, 1.9F, 0.02F, 0.08F, 0.04F, 0.72F);
        }
        for (int d = 6; d <= 14; ++d)
        {
            const float fd = static_cast<float>(d);
            BlendFillBox(rgba8, width, height, cx - fd, cy, 1.15F, 0.24F, 0.98F, 0.38F, 0.96F);
            BlendFillBox(rgba8, width, height, cx + fd, cy, 1.15F, 0.24F, 0.98F, 0.38F, 0.96F);
            BlendFillBox(rgba8, width, height, cx, cy - fd, 1.15F, 0.24F, 0.98F, 0.38F, 0.96F);
            BlendFillBox(rgba8, width, height, cx, cy + fd, 1.15F, 0.24F, 0.98F, 0.38F, 0.96F);
        }
    }
    BlendFillBox(rgba8, width, height, cx, cy, 2.5F, 0.02F, 0.08F, 0.04F, 0.78F);
    BlendFillBox(rgba8, width, height, cx, cy, 1.45F, 0.28F, 1.0F, 0.42F, 0.98F);
}

[[nodiscard]] std::optional<Point2F> ProjectArcadeWorldPoint(const asset::Float3IR& pt) noexcept
{
    const float sx = 320.0F + pt.x;
    const float sy = (240.0F - pt.z) * (static_cast<float>(kCanonicalRasterHeight) / 480.0F);
    if (!std::isfinite(sx) || !std::isfinite(sy))
        return std::nullopt;
    return Point2F{sx, sy};
}

[[nodiscard]] float FindArcadeVertexTrackMaxTick(
    const asset::FrontendVisualNodeIR& node) noexcept
{
    for (const auto& track_var : node.animation_tracks)
    {
        if (const auto* vt = std::get_if<asset::FrontendVertexAnimationTrackIR>(&track_var);
            vt != nullptr && vt->position_subtracks.size() == node.positions.size())
        {
            float max_tick = 0.0F;
            for (const auto& sub : vt->position_subtracks)
            {
                if (!sub.keys.empty() && std::isfinite(sub.keys.back().timeline_tick))
                    max_tick = std::max(max_tick, sub.keys.back().timeline_tick);
            }
            return max_tick;
        }
    }
    return 0.0F;
}

[[nodiscard]] asset::Float3IR EvaluateArcadeNodePosition(
    const asset::FrontendVisualNodeIR& node, const std::size_t pos_idx,
    const float vertex_anim_tick) noexcept
{
    if (vertex_anim_tick >= 0.0F && std::isfinite(vertex_anim_tick))
    {
        for (const auto& track_var : node.animation_tracks)
        {
            if (const auto* vt = std::get_if<asset::FrontendVertexAnimationTrackIR>(&track_var);
                vt != nullptr && vt->position_subtracks.size() == node.positions.size())
            {
                const auto& keys = vt->position_subtracks[pos_idx].keys;
                if (keys.empty())
                    break;
                if (vertex_anim_tick <= keys.front().timeline_tick || keys.size() == 1U)
                    return keys.front().position;
                if (vertex_anim_tick >= keys.back().timeline_tick)
                    return keys.back().position;
                for (std::size_t k = 0U; k + 1U < keys.size(); ++k)
                {
                    const auto& a = keys[k];
                    const auto& b = keys[k + 1U];
                    if (vertex_anim_tick >= a.timeline_tick && vertex_anim_tick <= b.timeline_tick)
                    {
                        const float span = b.timeline_tick - a.timeline_tick;
                        const float t = span > 1.0e-5F
                            ? std::clamp((vertex_anim_tick - a.timeline_tick) / span, 0.0F, 1.0F)
                            : 0.0F;
                        return asset::Float3IR{
                            .x = a.position.x + (b.position.x - a.position.x) * t,
                            .y = a.position.y + (b.position.y - a.position.y) * t,
                            .z = a.position.z + (b.position.z - a.position.z) * t,
                        };
                    }
                }
                return keys.back().position;
            }
        }
    }
    return node.positions[pos_idx];
}

void AppendArcadeVisualNode(
    const content::RetailArcadeHudBundle& bundle,
    const asset::FrontendVisualNodeIR& node,
    const AffineTransform12& parent_world,
    const bool recurse_children,
    const std::optional<RgbaF>& color_override,
    const float clip_right_fraction,
    TriangleAppendBudget& budget,
    std::vector<RetailFrontEndRasterTriangle>& out,
    const float vertex_anim_tick = -1.0F)
{
    if (budget.exceeded)
        return;
    const auto world_opt = ComposeAffineTransforms(
        parent_world, AffineTransform12{.column_vectors = node.transform_values});
    if (!world_opt)
        return;
    const AffineTransform12& world = *world_opt;

    const content::FrontEndTextureBinding* texture = nullptr;
    if (node.texture_member)
        texture = bundle.FindTexture(*node.texture_member);
    const bool missing_required_texture =
        node.texture_member.has_value() && !node.texture_member->empty() &&
        texture == nullptr && !color_override.has_value();

    if (!node.triangles.empty() && !missing_required_texture)
    {
        float min_wx = 0.0F;
        float max_wx = 0.0F;
        bool have_bounds = false;
        std::vector<Point2F> transformed_screen(node.positions.size());
        std::vector<bool> transformed_valid(node.positions.size(), false);
        for (std::size_t i = 0U; i < node.positions.size(); ++i)
        {
            const asset::Float3IR local_pos =
                EvaluateArcadeNodePosition(node, i, vertex_anim_tick);
            if (const auto wpt = TransformPoint(world, local_pos); wpt)
            {
                if (const auto spt = ProjectArcadeWorldPoint(*wpt); spt)
                {
                    transformed_screen[i] = *spt;
                    transformed_valid[i] = true;
                    if (!have_bounds)
                    {
                        min_wx = spt->x;
                        max_wx = spt->x;
                        have_bounds = true;
                    }
                    else
                    {
                        min_wx = std::min(min_wx, spt->x);
                        max_wx = std::max(max_wx, spt->x);
                    }
                }
            }
        }

        const float frac = std::clamp(clip_right_fraction, 0.0F, 1.0F);
        const float clip_x = min_wx + (max_wx - min_wx) * frac;
        const bool do_clip = frac < 0.999F && have_bounds && (max_wx > min_wx);

        if (!(do_clip && frac <= 0.005F))
        {
            for (const auto& src_tri : node.triangles)
            {
                RetailFrontEndRasterTriangle tri{.texture = texture};
                bool ok = true;
                for (std::size_t vi = 0U; vi < 3U; ++vi)
                {
                    const auto pi = src_tri.position_indices[vi];
                    const auto ui = src_tri.uv_indices[vi];
                    const auto ci = src_tri.color_indices[vi];
                    if (pi >= node.positions.size() || !transformed_valid[pi] ||
                        ui >= node.uvs.size() || ci >= node.colors.size())
                    {
                        ok = false;
                        break;
                    }
                    Point2F pt = transformed_screen[pi];
                    if (do_clip && pt.x > clip_x)
                        pt.x = clip_x;

                    RgbaF mod = color_override
                        ? *color_override
                        : RgbaF{
                              static_cast<float>(node.colors[ci].red) / 255.0F,
                              static_cast<float>(node.colors[ci].green) / 255.0F,
                              static_cast<float>(node.colors[ci].blue) / 255.0F,
                              static_cast<float>(node.colors[ci].alpha) / 255.0F,
                          };
                    tri.vertices[vi] = RetailFrontEndRasterVertex{
                        .x = pt.x,
                        .y = pt.y,
                        .depth_rank = 0.0F,
                        .normalized_st = node.uvs[ui],
                        .modulation = mod,
                    };
                }
                if (ok && IsRasterizableTriangle(tri) && !budget.TryAppend(out, std::move(tri)))
                    return;
            }
        }
    }

    if (recurse_children)
    {
        for (const auto& child : node.children)
        {
            AppendArcadeVisualNode(bundle, child, world, true, color_override,
                clip_right_fraction, budget, out, vertex_anim_tick);
        }
    }
}

void RasterizeHudWeaponPreview3D(
    OwnedRgba8Frame& frame,
    const content::LoadedWeaponMesh& weapon) noexcept
{
    const auto& positions = weapon.model.mesh.positions;
    const auto& indices = weapon.model.mesh.triangle_indices;
    if (positions.empty() || indices.size() < 3U)
        return;

    float min_x = positions[0].x, max_x = positions[0].x;
    float min_y = positions[0].y, max_y = positions[0].y;
    float min_z = positions[0].z, max_z = positions[0].z;
    for (const auto& p : positions)
    {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
            return;
        min_x = std::min(min_x, p.x); max_x = std::max(max_x, p.x);
        min_y = std::min(min_y, p.y); max_y = std::max(max_y, p.y);
        min_z = std::min(min_z, p.z); max_z = std::max(max_z, p.z);
    }
    const float cx = 0.5F * (min_x + max_x);
    const float cy = 0.5F * (min_y + max_y);
    const float cz = 0.5F * (min_z + max_z);
    const float sx = std::max(1.0e-4F, max_x - min_x);
    const float sy = std::max(1.0e-4F, max_y - min_y);
    const float sz = std::max(1.0e-4F, max_z - min_z);
    if (std::max({max_x - min_x, max_y - min_y, max_z - min_z}) < 1.0e-4F)
        return;

    // Choose longest horizontal axis as gun barrel length -> screen X,
    // tallest vertical axis (typically Y) -> screen -Y, thinnest -> Z.
    enum Axis { AxX = 0, AxY = 1, AxZ = 2 };
    Axis ax_long = AxZ;
    Axis ax_tall = AxY;
    Axis ax_thin = AxX;
    if (sx >= sy && sx >= sz)
    {
        ax_long = AxX;
        ax_tall = (sy >= sz) ? AxY : AxZ;
        ax_thin = (sy >= sz) ? AxZ : AxY;
    }
    else if (sz >= sx && sz >= sy)
    {
        ax_long = AxZ;
        ax_tall = (sy >= sx) ? AxY : AxX;
        ax_thin = (sy >= sx) ? AxX : AxY;
    }
    else
    {
        ax_long = AxY;
        ax_tall = (sz >= sx) ? AxZ : AxX;
        ax_thin = (sz >= sx) ? AxX : AxZ;
    }
    const auto comp = [](const asset::Float3IR& v, const Axis a) noexcept -> float {
        return a == AxX ? v.x : (a == AxY ? v.y : v.z);
    };

    // Apply slight 3/4 view angle matching PCSX2 weapon icon tilt inside
    // (532.8, 337.8)-(607.4, 380.3).
    constexpr float kYaw = 0.24F;
    constexpr float kPitch = -0.14F;
    const float cyaw = std::cos(kYaw), syaw = std::sin(kYaw);
    const float cpch = std::cos(kPitch), spch = std::sin(kPitch);

    std::vector<asset::Float3IR> view_pts(positions.size());
    float vx_min = 1e9F, vx_max = -1e9F, vy_min = 1e9F, vy_max = -1e9F;
    for (std::size_t i = 0U; i < positions.size(); ++i)
    {
        const asset::Float3IR d{positions[i].x - cx, positions[i].y - cy, positions[i].z - cz};
        const float lx = comp(d, ax_long);
        const float ly = comp(d, ax_tall);
        const float lz = comp(d, ax_thin);
        const float x1 = lx * cyaw + lz * syaw;
        const float z1 = -lx * syaw + lz * cyaw;
        const float y2 = ly * cpch - z1 * spch;
        const float z2 = ly * spch + z1 * cpch;
        view_pts[i] = {x1, y2, z2};
        vx_min = std::min(vx_min, x1); vx_max = std::max(vx_max, x1);
        vy_min = std::min(vy_min, y2); vy_max = std::max(vy_max, y2);
    }

    constexpr float kBoxLeft = 533.0F;
    constexpr float kBoxTop = 337.5F;
    constexpr float kBoxW = 73.0F;
    constexpr float kBoxH = 38.0F;
    const float scale = std::min(
        kBoxW / std::max(1.0e-4F, vx_max - vx_min),
        kBoxH / std::max(1.0e-4F, vy_max - vy_min));
    const float mid_vx = 0.5F * (vx_min + vx_max);
    const float mid_vy = 0.5F * (vy_min + vy_max);
    const float box_cx = kBoxLeft + kBoxW * 0.5F;
    const float box_cy = kBoxTop + kBoxH * 0.5F;

    constexpr std::int32_t kRx0 = 524, kRx1 = 618, kRy0 = 330, kRy1 = 386;
    constexpr std::size_t kRw = static_cast<std::size_t>(kRx1 - kRx0 + 1);
    constexpr std::size_t kRh = static_cast<std::size_t>(kRy1 - kRy0 + 1);
    std::vector<float> zbuf(kRw * kRh, -1.0e9F);
    std::vector<std::array<float, 4U>> colbuf(kRw * kRh, {0.0F, 0.0F, 0.0F, 0.0F});

    const bool has_uvs = weapon.uvs.size() == positions.size();
    const bool has_normals = weapon.normals.size() == positions.size();
    const bool has_tex = weapon.texture && !weapon.texture->rgba8_pixels.empty() &&
        weapon.texture->width > 0U && weapon.texture->height > 0U &&
        weapon.texture->rgba8_pixels.size() >=
            static_cast<std::size_t>(weapon.texture->width) * weapon.texture->height * 4U;

    const std::size_t tri_count = indices.size() / 3U;
    for (std::size_t t = 0U; t < tri_count; ++t)
    {
        const std::uint32_t i0 = indices[t * 3U + 0U];
        const std::uint32_t i1 = indices[t * 3U + 1U];
        const std::uint32_t i2 = indices[t * 3U + 2U];
        if (i0 >= positions.size() || i1 >= positions.size() || i2 >= positions.size())
            continue;

        const auto proj = [&](const asset::Float3IR& vp) {
            return Point2F{box_cx + (vp.x - mid_vx) * scale, box_cy - (vp.y - mid_vy) * scale};
        };
        const Point2F p0 = proj(view_pts[i0]);
        const Point2F p1 = proj(view_pts[i1]);
        const Point2F p2 = proj(view_pts[i2]);
        const double area2 =
            (static_cast<double>(p1.x) - p0.x) * (static_cast<double>(p2.y) - p0.y) -
            (static_cast<double>(p1.y) - p0.y) * (static_cast<double>(p2.x) - p0.x);
        if (!std::isfinite(area2) || std::abs(area2) < 1.0e-5)
            continue;
        const double inv_a = 1.0 / area2;
        const bool pos = area2 > 0.0;

        // Compute light shading per triangle/vertex.
        float nl = 0.72F;
        if (has_normals)
        {
            const auto& n0 = weapon.normals[i0];
            const auto& n1 = weapon.normals[i1];
            const auto& n2 = weapon.normals[i2];
            const float ax = n0.x + n1.x + n2.x;
            const float ay = n0.y + n1.y + n2.y;
            const float az = n0.z + n1.z + n2.z;
            const float len = std::sqrt(ax * ax + ay * ay + az * az);
            if (len > 1.0e-4F)
            {
                const float nx = ax / len, ny = ay / len, nz = az / len;
                nl = std::abs(nx * 0.42F + ny * 0.74F + nz * 0.52F);
            }
        }
        else
        {
            const float ux = view_pts[i1].x - view_pts[i0].x;
            const float uy = view_pts[i1].y - view_pts[i0].y;
            const float uz = view_pts[i1].z - view_pts[i0].z;
            const float wx = view_pts[i2].x - view_pts[i0].x;
            const float wy = view_pts[i2].y - view_pts[i0].y;
            const float wz = view_pts[i2].z - view_pts[i0].z;
            const float nx = uy * wz - uz * wy;
            const float ny = uz * wx - ux * wz;
            const float nz = ux * wy - uy * wx;
            const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (len > 1.0e-5F)
                nl = std::abs((nx / len) * 0.35F + (ny / len) * 0.72F + (nz / len) * 0.59F);
        }
        const float shade = std::clamp(0.46F + 0.62F * nl, 0.38F, 1.08F);

        const std::int32_t tx0 = std::max(kRx0, static_cast<std::int32_t>(std::floor(std::min({p0.x, p1.x, p2.x}))));
        const std::int32_t tx1 = std::min(kRx1, static_cast<std::int32_t>(std::ceil(std::max({p0.x, p1.x, p2.x}))));
        const std::int32_t ty0 = std::max(kRy0, static_cast<std::int32_t>(std::floor(std::min({p0.y, p1.y, p2.y}))));
        const std::int32_t ty1 = std::min(kRy1, static_cast<std::int32_t>(std::ceil(std::max({p0.y, p1.y, p2.y}))));

        for (std::int32_t py = ty0; py <= ty1; ++py)
        {
            const double sy_px = static_cast<double>(py) + 0.5;
            for (std::int32_t px = tx0; px <= tx1; ++px)
            {
                const double sx_px = static_cast<double>(px) + 0.5;
                const double e0 =
                    (static_cast<double>(p2.x) - p1.x) * (sy_px - p1.y) -
                    (static_cast<double>(p2.y) - p1.y) * (sx_px - p1.x);
                const double e1 =
                    (static_cast<double>(p0.x) - p2.x) * (sy_px - p2.y) -
                    (static_cast<double>(p0.y) - p2.y) * (sx_px - p2.x);
                const double e2 =
                    (static_cast<double>(p1.x) - p0.x) * (sy_px - p0.y) -
                    (static_cast<double>(p1.y) - p0.y) * (sx_px - p0.x);
                if (pos ? (e0 < 0.0 || e1 < 0.0 || e2 < 0.0) : (e0 > 0.0 || e1 > 0.0 || e2 > 0.0))
                    continue;
                const float w0 = static_cast<float>(e0 * inv_a);
                const float w1 = static_cast<float>(e1 * inv_a);
                const float w2 = static_cast<float>(e2 * inv_a);
                const float z = w0 * view_pts[i0].z + w1 * view_pts[i1].z + w2 * view_pts[i2].z;
                const std::size_t cell =
                    static_cast<std::size_t>(py - kRy0) * kRw + static_cast<std::size_t>(px - kRx0);
                if (z < zbuf[cell])
                    continue;
                zbuf[cell] = z;

                float r = 0.62F * shade;
                float g = 0.68F * shade;
                float b = 0.74F * shade;
                if (has_tex && has_uvs)
                {
                    float u = w0 * weapon.uvs[i0][0U] + w1 * weapon.uvs[i1][0U] + w2 * weapon.uvs[i2][0U];
                    float v = w0 * weapon.uvs[i0][1U] + w1 * weapon.uvs[i1][1U] + w2 * weapon.uvs[i2][1U];
                    if (std::isfinite(u) && std::isfinite(v))
                    {
                        u = std::clamp(u - std::floor(u), 0.0F, 0.999999F);
                        v = std::clamp(v - std::floor(v), 0.0F, 0.999999F);
                        const std::uint32_t tx = std::min(weapon.texture->width - 1U,
                            static_cast<std::uint32_t>(u * static_cast<float>(weapon.texture->width)));
                        const std::uint32_t ty = std::min(weapon.texture->height - 1U,
                            static_cast<std::uint32_t>(v * static_cast<float>(weapon.texture->height)));
                        const std::size_t toff =
                            (static_cast<std::size_t>(ty) * weapon.texture->width + tx) * 4U;
                        // Lift dark metal albedo slightly so dark guns remain readable like PCSX2.
                        r = (0.16F + 0.84F * (static_cast<float>(weapon.texture->rgba8_pixels[toff + 0U]) / 255.0F)) * shade;
                        g = (0.18F + 0.82F * (static_cast<float>(weapon.texture->rgba8_pixels[toff + 1U]) / 255.0F)) * shade;
                        b = (0.20F + 0.80F * (static_cast<float>(weapon.texture->rgba8_pixels[toff + 2U]) / 255.0F)) * shade;
                    }
                }
                colbuf[cell] = {std::clamp(r, 0.0F, 1.0F), std::clamp(g, 0.0F, 1.0F),
                    std::clamp(b, 0.0F, 1.0F), 0.96F};
            }
        }
    }

    for (std::int32_t py = kRy0; py <= kRy1; ++py)
    {
        for (std::int32_t px = kRx0; px <= kRx1; ++px)
        {
            const std::size_t cell =
                static_cast<std::size_t>(py - kRy0) * kRw + static_cast<std::size_t>(px - kRx0);
            const auto& c = colbuf[cell];
            if (c[3U] > 0.01F)
                BlendStraightRgbaOverPixel(frame.pixels, frame.width, frame.height, px, py,
                    c[0U], c[1U], c[2U], c[3U]);
        }
    }
}
[[nodiscard]] std::string FormatCompactCommandCenterMedalsText(
    const std::string_view raw_medals_line)
{
    if (raw_medals_line.find('\n') != std::string_view::npos)
        return std::string(raw_medals_line);
    const std::size_t split = raw_medals_line.find("  [");
    if (split == std::string_view::npos)
        return std::string(raw_medals_line);

    const std::string_view header = raw_medals_line.substr(0U, split);
    const std::string_view bracketed = raw_medals_line.substr(split + 2U);
    if (bracketed.size() <= 16U)
    {
        std::string out;
        out.reserve(header.size() + 1U + bracketed.size());
        out.append(header);
        out.push_back('\n');
        out.append(bracketed);
        return out;
    }

    std::string_view second_line = "VIEW: MEDALS TAB";
    if (bracketed.find("NONE EARNED") != std::string_view::npos)
    {
        second_line = "NONE EARNED";
    }
    else if (const std::size_t slash = header.find('/');
             slash != std::string_view::npos && slash > 0U)
    {
        std::size_t lhs_start = slash;
        while (lhs_start > 0U &&
               header[lhs_start - 1U] >= '0' && header[lhs_start - 1U] <= '9')
        {
            --lhs_start;
        }
        std::size_t rhs_end = slash + 1U;
        while (rhs_end < header.size() &&
               header[rhs_end] >= '0' && header[rhs_end] <= '9')
        {
            ++rhs_end;
        }
        const std::string_view lhs = header.substr(lhs_start, slash - lhs_start);
        const std::string_view rhs = header.substr(slash + 1U, rhs_end - (slash + 1U));
        if (!lhs.empty() && lhs == rhs && lhs != "0")
            second_line = "ALL EARNED";
    }

    std::string out;
    out.reserve(header.size() + 1U + second_line.size());
    out.append(header);
    out.push_back('\n');
    out.append(second_line);
    return out;
}
} // namespace

RetailFrontEndFrameResult ComposeRetailCommandCenterFrame(
    const content::FrontEndScreenBundle& command_center_bundle,
    const RetailCommandCenterFrameParams& params,
    const RetailFrontEndRasterLimits limits) noexcept
{
    if (!command_center_bundle.presentation_capability().valid())
        return std::unexpected(RetailFrontEndFrameError::InvalidRetailCapability);
    if (limits.maximum_triangles == 0U ||
        limits.maximum_triangles > kRetailFrontEndRasterMaximumTriangles)
    {
        return std::unexpected(RetailFrontEndFrameError::LimitExceeded);
    }

    asset::FrontendWidgetIR root_widget = command_center_bundle.widget_document().root;
    constexpr std::array<std::string_view, 12U> kHiddenHubWidgets{
        "buttons_grp", "bonusmissions", "label_region", "value_region",
        "online_grp", "mission_grp", "personnel_grp", "zeus_grp",
        "media_files_grp", "movie_grp", "onlinebutton_grp", "personnel_online_unlocked",
    };
    for (const std::string_view id : kHiddenHubWidgets)
    {
        if (auto* w = FindWidgetMutable(root_widget, id); w != nullptr)
            w->visible = false;
    }
    if (auto* offline_grp = FindWidgetMutable(root_widget, "offlinebutton_grp");
        offline_grp != nullptr)
    {
        offline_grp->visible = true;
        if (auto* nav = FindWidgetMutable(*offline_grp, "navigatea"); nav != nullptr)
            nav->visible = false;
    }

    std::vector<RetailFrontEndRasterTriangle> triangles;
    TriangleAppendBudget budget{.remaining = limits.maximum_triangles, .exceeded = false};
    try
    {
        VisualNodeClaimMap claims;
        if (!CollectVisualNodeClaims(command_center_bundle, root_widget, 0U, true,
                kInterfaceElementAxisBridge, true, true, nullptr, claims))
        {
            return std::unexpected(RetailFrontEndFrameError::LimitExceeded);
        }
        EmitWidgetSubtreeBoundVisuals(command_center_bundle, root_widget,
            kInterfaceElementAxisBridge, params.animation_tick, claims, budget, triangles);

        if (const auto* cmd_scope = command_center_bundle.FindVisualScope("CMDCENTR");
            cmd_scope != nullptr)
        {
            if (const auto* bg_circle =
                    FindVisualNodeByExactId(cmd_scope->document().root, "backgroundcircle");
                bg_circle != nullptr)
            {
                EmitUnclaimedSubtreeTriangles(*cmd_scope, *bg_circle, kInterfaceElementAxisBridge,
                    0U, params.animation_tick, false, false, budget, triangles);
            }
            if (const auto* arrows_node =
                    FindVisualNodeByExactId(cmd_scope->document().root, "arrows");
                arrows_node != nullptr)
            {
                AffineTransform12 arrows_xf = kIdentityAffineTransform12;
                if (const auto* arrows_w = FindWidgetConst(root_widget, "arrows");
                    arrows_w != nullptr)
                {
                    arrows_xf.column_vectors[9U] =
                        arrows_w->rectangle.left + arrows_w->rectangle.width * 0.5F;
                    arrows_xf.column_vectors[10U] =
                        arrows_w->rectangle.top - arrows_w->rectangle.height * 0.5F;
                }
                if (const auto bridged = ComposeAffineTransforms(kInterfaceElementAxisBridge, arrows_xf);
                    bridged)
                {
                    if (const auto arrows_base = ComposeAffineTransforms(
                            *bridged, AffineTransform12{.column_vectors = arrows_node->transform_values});
                        arrows_base)
                    {
                        for (const auto& ch : arrows_node->children)
                        {
                            AffineTransform12 ch_base = *arrows_base;
                            if (AsciiEqualIgnoreCase(ch.identifier, "l02"))
                                ch_base.column_vectors[9U] -= 6.0F;
                            else if (AsciiEqualIgnoreCase(ch.identifier, "l03"))
                                ch_base.column_vectors[9U] += 6.0F;
                            EmitUnclaimedSubtreeTriangles(*cmd_scope, ch, ch_base,
                                0U, params.animation_tick, false, false, budget, triangles);
                        }
                    }
                }
            }

            const std::string_view band_name = CommandCenterBandTextureMember(params.level_code);
            const content::FrontEndTextureBinding* band_tex =
                FindTextureInScope(*cmd_scope, band_name);
            if (band_tex == nullptr)
                band_tex = FindTextureInScope(*cmd_scope, "IPCACENTER1_UNLOCKED.TDX");
            const RetailMissionRingTextures ring_tex{
                .band = band_tex,
                .plain_dot = cmd_scope->FindTexture(kRetailMissionRingPlainDotMember),
                .highlighted_dot = cmd_scope->FindTexture(kRetailMissionRingHighlightedDotMember),
                .selected_halo = cmd_scope->FindTexture(kRetailMissionRingSelectedHaloMember),
                .selected_icon = cmd_scope->FindTexture(kRetailMissionRingSelectedIconMember),
                .unlocked_icon = cmd_scope->FindTexture(kRetailMissionRingUnlockedIconMember),
                .online_icon = cmd_scope->FindTexture(kRetailMissionRingOnlineIconMember),
                .personnel_icon = cmd_scope->FindTexture(kRetailMissionRingPersonnelIconMember),
                .personnel_selected_observed_draw = nullptr,
            };
            const std::size_t active_marker = ResolveCommandCenterRingMarkerIndex(
                params.selected_mission_index, params.mission_count);
            AppendDynamicCommandCenterRingTriangles(
                ring_tex, active_marker, params.completed_mission_mask, budget, triangles);
        }

        const std::string_view effective_rank = !params.agency_rank_label.empty()
            ? params.agency_rank_label
            : params.rank_label;
        if (auto* rank_w = FindWidgetMutable(root_widget, "value_rank");
            rank_w != nullptr && !effective_rank.empty())
        {
            rank_w->rectangle.width = std::max(rank_w->rectangle.width, 224.0F);
        }

        const std::map<std::string_view, std::string_view> overrides{
            {"value_agent", params.agent_callsign},
            {"value_rank", effective_rank},
            {"levelname1", params.primary_title},
            {"levelname2", params.secondary_title},
        };
        EmitWidgetSubtreeText(command_center_bundle, root_widget, {}, overrides,
            params.adapt_ps2_text_for_pc, budget, triangles);

        if (!params.campaign_stats_line.empty() ||
            !params.agency_medals_line.empty() ||
            (!effective_rank.empty() && FindWidgetConst(root_widget, "value_rank") == nullptr))
        {
            const retail::FntV3IR* const font = command_center_bundle.ResolveFont("");
            const content::FrontEndTextureBinding* const atlas =
                font != nullptr ? command_center_bundle.ResolveFontAtlas(*font) : nullptr;
            if (!params.campaign_stats_line.empty())
            {
                // Place campaign stats in the left column below Rank: (screen x=22..166,
                // y=120..176) clear of Marker 11's halo and top-right mission titles.
                (void)AppendFontTextInRect(font, atlas, params.campaign_stats_line,
                    {.left = -298.0F, .top = 104.0F, .width = 144.0F, .height = 44.0F},
                    frontend::HorizontalTextAlignment::Left,
                    frontend::VerticalTextAlignment::Top,
                    frontend::TextWrapMode::SpacesAndExplicitNewlines,
                    RgbaF{0.78F, 0.92F, 1.0F, 1.0F}, budget, triangles);
            }
            if (!effective_rank.empty() && FindWidgetConst(root_widget, "value_rank") == nullptr)
            {
                (void)AppendFontTextInRect(font, atlas, effective_rank,
                    {.left = -298.0F, .top = 126.0F, .width = 224.0F, .height = 18.0F},
                    frontend::HorizontalTextAlignment::Left,
                    frontend::VerticalTextAlignment::Top,
                    frontend::TextWrapMode::SpacesAndExplicitNewlines,
                    RgbaF{0.96F, 0.86F, 0.44F, 1.0F}, budget, triangles);
            }
            if (!params.agency_medals_line.empty())
            {
                // Render earned agency medals in the wide-open lower-left strip (screen x=22..204,
                // y=348..398), strictly below Marker 6 (y<=347), left of Marker 4 (x>=207), and
                // above the bottom-left [L1 R1] rotate arrows (y>=398) with compact multi-medal
                // summary lines so zero ellipsis clipping occurs on Hub.
                const std::string compact_medals =
                    FormatCompactCommandCenterMedalsText(params.agency_medals_line);
                (void)AppendFontTextInRect(font, atlas, compact_medals,
                    {.left = -298.0F, .top = -124.0F, .width = 182.0F, .height = 50.0F},
                    frontend::HorizontalTextAlignment::Left,
                    frontend::VerticalTextAlignment::Top,
                    frontend::TextWrapMode::SpacesAndExplicitNewlines,
                    RgbaF{0.96F, 0.86F, 0.44F, 1.0F}, budget, triangles);
            }
        }
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(RetailFrontEndFrameError::AllocationFailure);
    }
    if (triangles.empty())
        return std::unexpected(RetailFrontEndFrameError::MissingRootVisualBinding);
    return RasterizeOrderedTrianglesPorterDuff(triangles, RgbaF{0.02F, 0.05F, 0.11F, 1.0F});
}

RetailFrontEndFrameResult ComposeRetailInGamePauseFrame(
    const content::FrontEndScreenBundle& pause_bundle,
    const content::FrontEndScreenBundle& base_shell_bundle,
    const RetailInGamePauseFrameParams& params,
    const RetailFrontEndRasterLimits limits) noexcept
{
    if (!pause_bundle.presentation_capability().valid() ||
        !base_shell_bundle.presentation_capability().valid())
    {
        return std::unexpected(RetailFrontEndFrameError::InvalidRetailCapability);
    }
    if (limits.maximum_triangles == 0U ||
        limits.maximum_triangles > kRetailFrontEndRasterMaximumTriangles)
    {
        return std::unexpected(RetailFrontEndFrameError::LimitExceeded);
    }

    asset::FrontendWidgetIR root_widget = pause_bundle.widget_document().root;
    constexpr std::array<std::string_view, 7U> kMenuIds{
        "01", "02", "03", "04", "05", "06", "07"};
    std::map<std::string_view, std::string_view> overrides{
        {"value_completed", params.completed_value},
        {"value_time", params.time_value},
        {"value_par", params.par_value},
        {"label_to_map", params.footer_prompt},
    };
    if (!params.panel_heading_primary.empty())
        overrides.emplace("label_current_obj", params.panel_heading_primary);
    if (!params.panel_heading_secondary.empty())
        overrides.emplace("label_parameters", params.panel_heading_secondary);

    const std::size_t active_row = params.selected_item_index % kMenuIds.size();
    for (std::size_t i = 0U; i < kMenuIds.size(); ++i)
    {
        if (auto* btn = FindWidgetMutable(root_widget, kMenuIds[i]); btn != nullptr)
        {
            if (i != active_row)
                btn->binding.reset();
            if (!params.menu_labels_override[i].empty())
                overrides.emplace(kMenuIds[i], params.menu_labels_override[i]);
        }
    }
    if (auto* scs = FindWidgetMutable(root_widget, "select_config_select"); scs != nullptr)
        scs->visible = false;
    if (auto* ltm = FindWidgetMutable(root_widget, "label_to_map"); ltm != nullptr)
        ltm->rectangle.width = 295.0F;

    std::vector<RetailFrontEndRasterTriangle> triangles;
    TriangleAppendBudget budget{.remaining = limits.maximum_triangles, .exceeded = false};
    try
    {
        if (const auto* game_scope = base_shell_bundle.FindVisualScope("GAME");
            game_scope != nullptr)
        {
            if (const auto* bg_node =
                    FindVisualNodeByExactId(game_scope->document().root, "background1");
                bg_node != nullptr)
            {
                if (const auto* bg_left = FindVisualNodeByExactId(*bg_node, "backgroundleft");
                    bg_left != nullptr)
                {
                    EmitUnclaimedSubtreeTriangles(*game_scope, *bg_left, kInterfaceElementAxisBridge,
                        0U, 0U, false, false, budget, triangles);
                    EmitUnclaimedSubtreeTriangles(*game_scope, *bg_left, kInterfaceElementAxisBridge,
                        0U, 0U, true, false, budget, triangles);
                }
                if (const auto* topbar = FindVisualNodeByExactId(*bg_node, "topbar");
                    topbar != nullptr)
                {
                    EmitUnclaimedSubtreeTriangles(*game_scope, *topbar, kInterfaceElementAxisBridge,
                        0U, 0U, false, false, budget, triangles);
                }
            }
        }

        VisualNodeClaimMap claims;
        if (!CollectVisualNodeClaims(pause_bundle, root_widget, 0U, true,
                kInterfaceElementAxisBridge, true, true, nullptr, claims))
        {
            return std::unexpected(RetailFrontEndFrameError::LimitExceeded);
        }
        EmitWidgetSubtreeBoundVisuals(
            pause_bundle, root_widget, kInterfaceElementAxisBridge, 5U, claims, budget, triangles);

        if (const auto* ing_scope = pause_bundle.FindVisualScope("INGAMENU");
            ing_scope != nullptr)
        {
            if (const auto* paused_node =
                    FindVisualNodeByExactId(ing_scope->document().root, "label_paused");
                paused_node != nullptr)
            {
                if (const auto* paused_w = FindWidgetConst(root_widget, "label_paused");
                    paused_w != nullptr)
                {
                    AffineTransform12 xf = kIdentityAffineTransform12;
                    xf.column_vectors[9U] =
                        paused_w->rectangle.left + paused_w->rectangle.width * 0.5F;
                    xf.column_vectors[10U] =
                        paused_w->rectangle.top - paused_w->rectangle.height * 0.5F;
                    if (const auto bridged = ComposeAffineTransforms(kInterfaceElementAxisBridge, xf);
                        bridged)
                    {
                        EmitUnclaimedSubtreeTriangles(*ing_scope, *paused_node, *bridged,
                            0U, 0U, false, false, budget, triangles);
                    }
                }
            }
        }

        EmitWidgetSubtreeText(pause_bundle, root_widget, kMenuIds[active_row], overrides,
            params.adapt_ps2_text_for_pc, budget, triangles);

        const retail::FntV3IR* const font = pause_bundle.ResolveFont("");
        const content::FrontEndTextureBinding* const atlas =
            font != nullptr ? pause_bundle.ResolveFontAtlas(*font) : nullptr;
        if (!params.header_callsign.empty())
        {
            (void)AppendFontTextInRect(font, atlas, params.header_callsign,
                {.left = -296.0F, .top = 205.0F, .width = 240.0F, .height = 20.0F},
                frontend::HorizontalTextAlignment::Left, frontend::VerticalTextAlignment::Center,
                frontend::TextWrapMode::ExplicitNewlinesOnly,
                RgbaF{0.78F, 0.90F, 1.0F, 1.0F}, budget, triangles);
        }

        if (const auto* list0 = FindWidgetConst(root_widget, "objective_list0");
            list0 != nullptr && !params.primary_list_lines.empty())
        {
            float y = list0->rectangle.top;
            const float step = 17.5F;
            const float bottom = list0->rectangle.top - list0->rectangle.height;
            for (const std::string_view line : params.primary_list_lines)
            {
                if (y - step < bottom)
                    break;
                const bool hilite = line.starts_with("> ");
                const RgbaF col = hilite
                    ? kRetailSelectionHighlightColor
                    : RgbaF{0.82F, 0.93F, 1.0F, 1.0F};
                (void)AppendFontTextInRect(font, atlas, line,
                    {.left = list0->rectangle.left, .top = y, .width = list0->rectangle.width,
                        .height = step},
                    frontend::HorizontalTextAlignment::Left,
                    frontend::VerticalTextAlignment::Top,
                    frontend::TextWrapMode::ExplicitNewlinesOnly, col, budget, triangles);
                y -= step;
            }
        }
        if (const auto* list1 = FindWidgetConst(root_widget, "objective_list1");
            list1 != nullptr && !params.secondary_list_lines.empty())
        {
            float y = list1->rectangle.top;
            const float step = 16.0F;
            const float bottom = list1->rectangle.top - list1->rectangle.height;
            for (const std::string_view line : params.secondary_list_lines)
            {
                if (y - step < bottom)
                    break;
                (void)AppendFontTextInRect(font, atlas, line,
                    {.left = list1->rectangle.left, .top = y, .width = list1->rectangle.width,
                        .height = step},
                    frontend::HorizontalTextAlignment::Left,
                    frontend::VerticalTextAlignment::Top,
                    frontend::TextWrapMode::ExplicitNewlinesOnly,
                    RgbaF{0.76F, 0.88F, 0.96F, 1.0F}, budget, triangles);
                y -= step;
            }
        }
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(RetailFrontEndFrameError::AllocationFailure);
    }

    auto frame = RasterizeOrderedTrianglesPorterDuff(triangles, RgbaF{0.0F, 0.0F, 0.0F, 0.0F});
    if (!frame)
        return frame;
    BlendExteriorBackdrop(*frame, 3U, 9U, 16U, 172U);
    return frame;
}

RetailFrontEndFrameResult ComposeRetailMissionSummaryFrame(
    const content::FrontEndScreenBundle& summary_bundle,
    const content::FrontEndScreenBundle& base_shell_bundle,
    const RetailMissionSummaryFrameParams& params,
    const RetailFrontEndRasterLimits limits) noexcept
{
    if (!summary_bundle.presentation_capability().valid() ||
        !base_shell_bundle.presentation_capability().valid())
    {
        return std::unexpected(RetailFrontEndFrameError::InvalidRetailCapability);
    }
    if (limits.maximum_triangles == 0U ||
        limits.maximum_triangles > kRetailFrontEndRasterMaximumTriangles)
    {
        return std::unexpected(RetailFrontEndFrameError::LimitExceeded);
    }

    asset::FrontendWidgetIR root_widget = summary_bundle.widget_document().root;
    if (auto* tab1 = FindWidgetMutable(root_widget, "01"); tab1 != nullptr && params.show_failed_tab)
        tab1->binding.reset();
    if (auto* tab2 = FindWidgetMutable(root_widget, "02"); tab2 != nullptr && !params.show_failed_tab)
        tab2->binding.reset();
    if (auto* grp_fail = FindWidgetMutable(root_widget, "complete_failed_grp"); grp_fail != nullptr)
        grp_fail->visible = params.show_failed_tab;
    if (auto* grp_comp = FindWidgetMutable(root_widget, "current_parameters_grp");
        grp_comp != nullptr)
        grp_comp->visible = !params.show_failed_tab;
    if (auto* missed = FindWidgetMutable(root_widget, "label_objectives_missed");
        missed != nullptr)
    {
        if (params.missed_notice.empty())
        {
            missed->visible = false;
        }
        else
        {
            missed->rectangle.left = -140.0F;
            missed->rectangle.width = 280.0F;
        }
    }
    if (auto* sel = FindWidgetMutable(root_widget, "select"); sel != nullptr)
    {
        sel->binding.reset();
        sel->rectangle.width = params.continue_prompt.empty()
            ? 290.0F
            : std::max(290.0F, 312.0F - sel->rectangle.left);
    }

    std::map<std::string_view, std::string_view> overrides{
        {"value_completed", params.completed_value},
        {"value_time", params.time_value},
        {"value_par", params.par_value},
    };
    if (!params.heading_override.empty())
        overrides.emplace("menutitle", params.heading_override);
    if (!params.missed_notice.empty())
        overrides.emplace("label_objectives_missed", params.missed_notice);
    if (!params.continue_prompt.empty())
        overrides.emplace("select", params.continue_prompt);

    std::vector<RetailFrontEndRasterTriangle> triangles;
    TriangleAppendBudget budget{.remaining = limits.maximum_triangles, .exceeded = false};
    try
    {
        // Symmetric mirrored backdrop + topbar from GAME.HOG.
        if (const auto* game_scope = base_shell_bundle.FindVisualScope("GAME");
            game_scope != nullptr)
        {
            if (const auto* bg_node =
                    FindVisualNodeByExactId(game_scope->document().root, "background1");
                bg_node != nullptr)
            {
                if (const auto* bg_left = FindVisualNodeByExactId(*bg_node, "backgroundleft");
                    bg_left != nullptr)
                {
                    EmitUnclaimedSubtreeTriangles(*game_scope, *bg_left, kInterfaceElementAxisBridge,
                        0U, 0U, false, false, budget, triangles);
                    EmitUnclaimedSubtreeTriangles(*game_scope, *bg_left, kInterfaceElementAxisBridge,
                        0U, 0U, true, false, budget, triangles);
                }
                if (const auto* topbar = FindVisualNodeByExactId(*bg_node, "topbar");
                    topbar != nullptr)
                {
                    EmitUnclaimedSubtreeTriangles(*game_scope, *topbar, kInterfaceElementAxisBridge,
                        0U, 0U, false, false, budget, triangles);
                }
            }
        }

        // Hide GUI background1 duplicate single-half after symmetric emit above.
        if (auto* sum_bg = FindWidgetMutable(root_widget, "background1"); sum_bg != nullptr)
            sum_bg->visible = false;

        VisualNodeClaimMap claims;
        if (!CollectVisualNodeClaims(summary_bundle, root_widget, 0U, true,
                kInterfaceElementAxisBridge, true, true, nullptr, claims))
        {
            return std::unexpected(RetailFrontEndFrameError::LimitExceeded);
        }
        EmitWidgetSubtreeBoundVisuals(summary_bundle, root_widget,
            kInterfaceElementAxisBridge, 5U, claims, budget, triangles);

        const std::string_view active_tab = params.show_failed_tab ? "02" : "01";
        EmitWidgetSubtreeText(summary_bundle, root_widget, active_tab, overrides,
            params.adapt_ps2_text_for_pc, budget, triangles);

        const retail::FntV3IR* const font = summary_bundle.ResolveFont("");
        const content::FrontEndTextureBinding* const atlas =
            font != nullptr ? summary_bundle.ResolveFontAtlas(*font) : nullptr;
        const auto* list = FindWidgetConst(
            root_widget, params.show_failed_tab ? "objective_list3" : "objective_list2");
        const std::span<const std::string_view> active_lines =
            params.show_failed_tab ? params.failed_lines : params.summary_lines;
        if (list != nullptr)
        {
            if (!active_lines.empty())
            {
                float y = list->rectangle.top;
                const float step = 18.0F;
                const float bottom = list->rectangle.top - list->rectangle.height;
                const RgbaF line_col = params.show_failed_tab
                    ? RgbaF{1.0F, 0.72F, 0.56F, 1.0F}
                    : RgbaF{0.85F, 0.94F, 1.0F, 1.0F};
                for (const std::string_view line : active_lines)
                {
                    if (y - step < bottom)
                        break;
                    (void)AppendFontTextInRect(font, atlas, line,
                        {.left = list->rectangle.left, .top = y, .width = list->rectangle.width,
                            .height = step},
                        frontend::HorizontalTextAlignment::Left,
                        frontend::VerticalTextAlignment::Top,
                        frontend::TextWrapMode::SpacesAndExplicitNewlines,
                        line_col, budget, triangles);
                    y -= step;
                }
            }
            else if (params.show_failed_tab)
            {
                (void)AppendFontTextInRect(font, atlas, "NO FAILED OBJECTIVES",
                    {.left = list->rectangle.left, .top = list->rectangle.top,
                        .width = std::max(list->rectangle.width, 220.0F), .height = 20.0F},
                    frontend::HorizontalTextAlignment::Left,
                    frontend::VerticalTextAlignment::Top,
                    frontend::TextWrapMode::SpacesAndExplicitNewlines,
                    RgbaF{0.58F, 0.94F, 0.68F, 1.0F}, budget, triangles);
            }
        }
        // Place persistent agency rank & campaign summary in the open lower band inside the
        // summary panel (screen x=108..532), lifting rank/progress when medals are present so
        // 3-row wrapped 6/6 medal summaries (screen y=304..356) sit cleanly inside the box.
        const bool has_medals_line = !params.agency_medals_line.empty();
        if (!params.agency_rank_label.empty())
        {
            (void)AppendFontTextInRect(font, atlas, params.agency_rank_label,
                {.left = -212.0F, .top = has_medals_line ? -44.0F : -76.0F,
                    .width = 424.0F, .height = 18.0F},
                frontend::HorizontalTextAlignment::Left,
                frontend::VerticalTextAlignment::Center,
                frontend::TextWrapMode::SpacesAndExplicitNewlines,
                RgbaF{0.96F, 0.86F, 0.44F, 1.0F}, budget, triangles);
        }
        if (!params.campaign_progress_line.empty())
        {
            (void)AppendFontTextInRect(font, atlas, params.campaign_progress_line,
                {.left = -212.0F, .top = has_medals_line ? -62.0F : -96.0F,
                    .width = 424.0F, .height = 18.0F},
                frontend::HorizontalTextAlignment::Left,
                frontend::VerticalTextAlignment::Center,
                frontend::TextWrapMode::SpacesAndExplicitNewlines,
                RgbaF{0.76F, 0.90F, 1.0F, 1.0F}, budget, triangles);
        }
        if (has_medals_line)
        {
            (void)AppendFontTextInRect(font, atlas, params.agency_medals_line,
                {.left = -212.0F, .top = -80.0F, .width = 424.0F, .height = 52.0F},
                frontend::HorizontalTextAlignment::Left,
                frontend::VerticalTextAlignment::Top,
                frontend::TextWrapMode::SpacesAndExplicitNewlines,
                RgbaF{0.92F, 0.90F, 0.62F, 1.0F}, budget, triangles);
        }
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(RetailFrontEndFrameError::AllocationFailure);
    }

    auto frame = RasterizeOrderedTrianglesPorterDuff(triangles, RgbaF{0.0F, 0.0F, 0.0F, 0.0F});
    if (!frame)
        return frame;
    BlendExteriorBackdrop(*frame, 3U, 9U, 16U, 180U);
    return frame;
}

RetailFrontEndFrameResult ComposeRetailArcadeHudFrame(
    const content::RetailArcadeHudBundle& hud_bundle,
    const RetailArcadeHudFrameParams& params,
    const RetailFrontEndRasterLimits limits) noexcept
{
    if (limits.maximum_triangles == 0U ||
        limits.maximum_triangles > kRetailFrontEndRasterMaximumTriangles)
    {
        return std::unexpected(RetailFrontEndFrameError::LimitExceeded);
    }

    std::vector<RetailFrontEndRasterTriangle> pre_weapon_tris;
    std::vector<RetailFrontEndRasterTriangle> post_weapon_tris;
    TriangleAppendBudget budget{.remaining = limits.maximum_triangles, .exceeded = false};
    const auto& root = hud_bundle.visuals.root;
    bool emitted_aim_reticle_tris = false;
    bool emitted_world_target_lock_tris = false;
    const bool valid_world_target_lock =
        params.has_target_lock_screen_pos &&
        std::isfinite(params.target_lock_screen_x) &&
        std::isfinite(params.target_lock_screen_y);
    const float clamped_lock_x = valid_world_target_lock
        ? std::clamp(params.target_lock_screen_x, 24.0F, 616.0F)
        : 320.0F;
    const float clamped_lock_y = valid_world_target_lock
        ? std::clamp(params.target_lock_screen_y, 24.0F, 424.0F)
        : 224.0F;

    try
    {
        // 1. Bottom-Left Radar Cluster.
        if (const auto* rg = FindVisualNodeCaseInsensitive(root, "radargroup"); rg != nullptr)
        {
            const auto rg_world = AffineTransform12{.column_vectors = rg->transform_values};
            if (const auto* radar_n = FindVisualNodeCaseInsensitive(*rg, "radar");
                radar_n != nullptr)
            {
                if (const auto* p07 = FindVisualNodeCaseInsensitive(*radar_n, "panel07");
                    p07 != nullptr)
                {
                    if (const auto rw = ComposeAffineTransforms(
                            rg_world, AffineTransform12{.column_vectors = radar_n->transform_values});
                        rw)
                    {
                        AppendArcadeVisualNode(hud_bundle, *p07, *rw, false, std::nullopt,
                            1.0F, budget, pre_weapon_tris);
                    }
                }
                AppendArcadeVisualNode(hud_bundle, *radar_n, rg_world, false, std::nullopt,
                    1.0F, budget, pre_weapon_tris);
            }
            if (const auto* pm = FindVisualNodeCaseInsensitive(*rg, "playermarker");
                pm != nullptr)
            {
                AppendArcadeVisualNode(hud_bundle, *pm, rg_world, false, std::nullopt,
                    1.0F, budget, pre_weapon_tris);
            }
            if (std::isfinite(params.danger_level) && params.danger_level > 0.02F)
            {
                if (const auto* dm = FindVisualNodeCaseInsensitive(*rg, "dangermeter");
                    dm != nullptr)
                {
                    const float clamped_danger = std::clamp(params.danger_level, 0.0F, 1.0F);
                    const float max_tick = FindArcadeVertexTrackMaxTick(*dm);
                    const float anim_tick = max_tick > 0.0F ? (clamped_danger * max_tick) : -1.0F;
                    const RgbaF danger_col{0.94F, 0.14F, 0.14F,
                        std::clamp(0.65F + 0.30F * clamped_danger, 0.65F, 0.95F)};
                    AppendArcadeVisualNode(hud_bundle, *dm, rg_world, true, danger_col,
                        1.0F, budget, pre_weapon_tris, anim_tick);
                }
            }
            if (const auto* ni = FindVisualNodeCaseInsensitive(*rg, "northindicator");
                ni != nullptr)
            {
                const float cy = std::cos(-params.player_yaw_radians);
                const float sy = std::sin(-params.player_yaw_radians);
                AffineTransform12 ni_rot{.column_vectors = ni->transform_values};
                ni_rot.column_vectors[0U] = cy;
                ni_rot.column_vectors[2U] = sy;
                ni_rot.column_vectors[6U] = -sy;
                ni_rot.column_vectors[8U] = cy;
                if (const auto ni_world = ComposeAffineTransforms(rg_world, ni_rot); ni_world)
                {
                    for (const auto& ch : ni->children)
                    {
                        AppendArcadeVisualNode(hud_bundle, ch, *ni_world, false, std::nullopt,
                            1.0F, budget, pre_weapon_tris);
                    }
                }
            }
        }

        // 2. Bottom-Right Weapon Panel + Flashlight + Skewed Vitals Bars.
        if (const auto* wp = FindVisualNodeCaseInsensitive(root, "weaponselectpanel");
            wp != nullptr)
        {
            AppendArcadeVisualNode(hud_bundle, *wp, kIdentityAffineTransform12, false,
                std::nullopt, 1.0F, budget, pre_weapon_tris);
            if (const auto wp_world = AffineTransform12{.column_vectors = wp->transform_values};
                true)
            {
                if (const auto* sw = FindVisualNodeCaseInsensitive(*wp, "pannel6");
                    sw != nullptr)
                {
                    AppendArcadeVisualNode(hud_bundle, *sw, wp_world, false, std::nullopt,
                        1.0F, budget, pre_weapon_tris);
                }
            }
        }
        if (const auto* gi = FindVisualNodeCaseInsensitive(root, "gadgeticon"); gi != nullptr)
        {
            const AffineTransform12 gi_world{.column_vectors = gi->transform_values};
            if (const auto* fl = FindVisualNodeCaseInsensitive(
                    *gi, params.flashlight_on ? "fl_on" : "fl_off");
                fl != nullptr)
            {
                AppendArcadeVisualNode(hud_bundle, *fl, gi_world, true, std::nullopt,
                    1.0F, budget, pre_weapon_tris);
            }
        }
        if (const auto* ah = FindVisualNodeCaseInsensitive(root, "armorhealthmeter");
            ah != nullptr)
        {
            const AffineTransform12 ah_world{.column_vectors = ah->transform_values};
            if (const auto* panel = FindVisualNodeCaseInsensitive(*ah, "armorhealthpanel");
                panel != nullptr)
            {
                const std::optional<RgbaF> panel_fallback =
                    (panel->texture_member && hud_bundle.FindTexture(*panel->texture_member) == nullptr)
                        ? std::optional<RgbaF>{RgbaF{0.03F, 0.15F, 0.28F, 0.40F}}
                        : std::nullopt;
                AppendArcadeVisualNode(hud_bundle, *panel, ah_world, false, panel_fallback,
                    1.0F, budget, pre_weapon_tris);
            }
            if (const auto* armor = FindVisualNodeCaseInsensitive(*ah, "armormeter");
                armor != nullptr)
            {
                const float af =
                    std::clamp(static_cast<float>(params.armor_percent) / 100.0F, 0.0F, 1.0F);
                AppendArcadeVisualNode(hud_bundle, *armor, ah_world, false, std::nullopt,
                    af, budget, pre_weapon_tris);
            }
            if (const auto* hp = FindVisualNodeCaseInsensitive(*ah, "healthmeter");
                hp != nullptr)
            {
                const float hf =
                    std::clamp(static_cast<float>(params.health_percent) / 100.0F, 0.0F, 1.0F);
                AppendArcadeVisualNode(hud_bundle, *hp, ah_world, false, std::nullopt,
                    hf, budget, pre_weapon_tris);
            }
            if (const auto* outline = FindVisualNodeCaseInsensitive(*ah, "white_outline");
                outline != nullptr)
            {
                AppendArcadeVisualNode(hud_bundle, *outline, ah_world, false, std::nullopt,
                    1.0F, budget, pre_weapon_tris);
            }
        }

        // 3. Optional Aiming Reticle & World-Space Locked-Hostile Target Lock.
        if (params.aiming || valid_world_target_lock)
        {
            const auto measure_xz_span = [](const asset::FrontendVisualNodeIR& n) noexcept -> float {
                if (n.positions.empty())
                    return 0.0F;
                float min_x = n.positions[0].x, max_x = n.positions[0].x;
                float min_z = n.positions[0].z, max_z = n.positions[0].z;
                for (const auto& p : n.positions)
                {
                    min_x = std::min(min_x, p.x); max_x = std::max(max_x, p.x);
                    min_z = std::min(min_z, p.z); max_z = std::max(max_z, p.z);
                }
                return std::max(max_x - min_x, max_z - min_z);
            };
            const auto scaled_transform = [](AffineTransform12 xf, const float s) noexcept {
                for (std::size_t idx = 0U; idx < 9U; ++idx)
                    xf.column_vectors[idx] *= s;
                return xf;
            };

            if (params.aiming)
            {
                const std::size_t before_ret = post_weapon_tris.size();
                if (const auto* tl = FindVisualNodeCaseInsensitive(root, "target_lock"); tl != nullptr)
                {
                    const AffineTransform12 tl_world{.column_vectors = tl->transform_values};
                    if (const auto* ret = FindVisualNodeCaseInsensitive(*tl, "straight_reticle");
                        ret != nullptr)
                    {
                        const float span = measure_xz_span(*ret);
                        if (span > 0.0F && span < 12.0F)
                        {
                            // Retail IARCADEN.IE stores straight_reticle in normalized camera units
                            // (~5 px); emit dark contrast backing + crisp ~45 px tactical green reticle
                            // centered at (320, 224) so it reads clearly against bright scenes at 1280x896.
                            const AffineTransform12 backing_ret = scaled_transform(tl_world, 9.7F);
                            AppendArcadeVisualNode(hud_bundle, *ret, backing_ret, true,
                                RgbaF{0.02F, 0.09F, 0.04F, 0.76F}, 1.0F, budget, post_weapon_tris);
                            const AffineTransform12 scaled_ret = scaled_transform(tl_world, 9.0F);
                            AppendArcadeVisualNode(hud_bundle, *ret, scaled_ret, true,
                                RgbaF{0.22F, 0.98F, 0.36F, 0.98F}, 1.0F, budget, post_weapon_tris);
                        }
                        else
                        {
                            AppendArcadeVisualNode(hud_bundle, *ret, tl_world, true, std::nullopt,
                                1.0F, budget, post_weapon_tris);
                        }
                    }
                    else
                    {
                        AppendArcadeVisualNode(hud_bundle, *tl, kIdentityAffineTransform12, true,
                            std::nullopt, 1.0F, budget, post_weapon_tris);
                    }
                }
                emitted_aim_reticle_tris = (post_weapon_tris.size() > before_ret);
            }

            if (valid_world_target_lock)
            {
                const std::size_t before_lock = post_weapon_tris.size();
                if (const auto* sw = FindVisualNodeCaseInsensitive(root, "target_lockswitch");
                    sw != nullptr)
                {
                    const float sw_span = measure_xz_span(*sw);
                    const float sw_scale = (sw_span > 0.0F && sw_span < 12.0F) ? 10.5F : 1.0F;
                    const float wx = clamped_lock_x - 320.0F;
                    const float wz =
                        240.0F - clamped_lock_y * (480.0F / static_cast<float>(kCanonicalRasterHeight));
                    AffineTransform12 backing_sw =
                        scaled_transform(kIdentityAffineTransform12, sw_scale * 1.08F);
                    backing_sw.column_vectors[9U] = wx;
                    backing_sw.column_vectors[11U] = wz;
                    AppendArcadeVisualNode(hud_bundle, *sw, backing_sw, true,
                        RgbaF{0.02F, 0.09F, 0.04F, 0.76F}, 1.0F, budget, post_weapon_tris);
                    AffineTransform12 scaled_sw =
                        scaled_transform(kIdentityAffineTransform12, sw_scale);
                    scaled_sw.column_vectors[9U] = wx;
                    scaled_sw.column_vectors[11U] = wz;
                    AppendArcadeVisualNode(hud_bundle, *sw, scaled_sw, true,
                        RgbaF{0.22F, 0.98F, 0.36F, 0.96F}, 1.0F, budget, post_weapon_tris);
                }
                emitted_world_target_lock_tris = (post_weapon_tris.size() > before_lock);
            }
        }

        // 4. Text after weapon (ammo counter + optional banner).
        if (params.hud_font != nullptr && params.hud_font_atlas != nullptr)
        {
            std::array<char, 32U> ammo_buf{};
            const int ammo_len = std::snprintf(ammo_buf.data(), ammo_buf.size(), "%u/%u",
                params.ammo_in_mag, params.ammo_reserve);
            if (ammo_len > 0)
            {
                (void)AppendFontTextInRect(params.hud_font, params.hud_font_atlas,
                    std::string_view(ammo_buf.data(), static_cast<std::size_t>(ammo_len)),
                    {.left = 212.0F, .top = -134.0F, .width = 78.0F, .height = 16.0F},
                    frontend::HorizontalTextAlignment::Right,
                    frontend::VerticalTextAlignment::Center,
                    frontend::TextWrapMode::SpacesAndExplicitNewlines,
                    RgbaF{0.96F, 0.98F, 1.0F, 1.0F}, budget, post_weapon_tris);
            }
            if (!params.banner_text.empty())
            {
                (void)AppendFontTextInRect(params.hud_font, params.hud_font_atlas,
                    params.banner_text,
                    {.left = -260.0F, .top = 212.0F, .width = 520.0F, .height = 18.0F},
                    frontend::HorizontalTextAlignment::Center,
                    frontend::VerticalTextAlignment::Center,
                    frontend::TextWrapMode::SpacesAndExplicitNewlines,
                    RgbaF{0.92F, 0.97F, 1.0F, 1.0F}, budget, post_weapon_tris);
            }
        }
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(RetailFrontEndFrameError::AllocationFailure);
    }

    auto frame = RasterizeOrderedTrianglesPorterDuff(
        pre_weapon_tris, RgbaF{0.0F, 0.0F, 0.0F, 0.0F});
    if (!frame)
        return frame;

    // Plot radar blips + rim objective marker around measured radar center (69.8, 378.5).
    constexpr float kRadarCx = 69.8F;
    constexpr float kRadarCy = 378.5F;
    constexpr float kRadarR = 48.5F;
    constexpr float kRadarRange = 45.0F;
    if (params.has_objective && std::isfinite(params.objective_bearing_radians))
    {
        const float ox = kRadarCx + std::sin(params.objective_bearing_radians) * (kRadarR + 2.0F);
        const float oy = kRadarCy - std::cos(params.objective_bearing_radians) * (kRadarR + 2.0F);
        BlendFillBox(frame->pixels, frame->width, frame->height, ox, oy, 4.3F,
            0.03F, 0.08F, 0.14F, 0.85F);
        BlendFillBox(frame->pixels, frame->width, frame->height, ox, oy, 3.2F,
            0.98F, 0.62F, 0.14F, 0.98F);
    }
    const auto plot_blip = [&](const RetailHudRadarBlip& blip) noexcept {
        if (!std::isfinite(blip.right_meters) || !std::isfinite(blip.forward_meters))
            return;
        float dx = (blip.right_meters / kRadarRange) * (kRadarR - 5.0F);
        float dy = (-blip.forward_meters / kRadarRange) * (kRadarR - 5.0F);
        const float dist = std::hypot(dx, dy);
        if (dist > kRadarR - 5.0F && dist > 1.0e-3F)
        {
            const float s = (kRadarR - 5.0F) / dist;
            dx *= s;
            dy *= s;
        }
        const float bx = kRadarCx + dx;
        const float by = kRadarCy + dy;
        if (blip.kind == 4U)
        {
            // Allied co-op teammate: high-visibility cyan core with dark contrast halo.
            BlendFillBox(frame->pixels, frame->width, frame->height, bx, by, 3.6F,
                0.03F, 0.12F, 0.22F, 0.88F);
            BlendFillBox(frame->pixels, frame->width, frame->height, bx, by, 2.7F,
                0.22F, 0.88F, 1.0F, 0.98F);
            BlendFillBox(frame->pixels, frame->width, frame->height, bx, by, 1.3F,
                0.88F, 0.98F, 1.0F, 0.98F);
            return;
        }
        float br = 0.95F, bg = 0.85F, bb = 0.22F;
        if (blip.kind == 1U) { br = 0.96F; bg = 0.58F; bb = 0.14F; }
        else if (blip.kind == 2U) { br = 0.96F; bg = 0.18F; bb = 0.18F; }
        else if (blip.kind == 3U) { br = 0.22F; bg = 0.88F; bb = 0.36F; }
        BlendFillBox(frame->pixels, frame->width, frame->height, bx, by,
            2.4F, br, bg, bb, 0.94F);
    };
    for (const auto& blip : params.radar_blips)
    {
        if (blip.kind != 4U)
            plot_blip(blip);
    }
    for (const auto& blip : params.radar_blips)
    {
        if (blip.kind == 4U)
            plot_blip(blip);
    }

    if (params.active_weapon_mesh != nullptr)
        RasterizeHudWeaponPreview3D(*frame, *params.active_weapon_mesh);

    if (!post_weapon_tris.empty())
    {
        auto overlay = RasterizeOrderedTrianglesPorterDuff(
            post_weapon_tris, RgbaF{0.0F, 0.0F, 0.0F, 0.0F});
        if (overlay)
        {
            const std::size_t pixels = static_cast<std::size_t>(frame->width) * frame->height;
            for (std::size_t i = 0U; i < pixels; ++i)
            {
                const std::size_t off = i * 4U;
                const float sa = static_cast<float>(overlay->pixels[off + 3U]) / 255.0F;
                if (sa > 0.002F)
                {
                    const std::int32_t py = static_cast<std::int32_t>(i / frame->width);
                    const std::int32_t px = static_cast<std::int32_t>(i % frame->width);
                    BlendStraightRgbaOverPixel(frame->pixels, frame->width, frame->height, px, py,
                        static_cast<float>(overlay->pixels[off + 0U]) / 255.0F,
                        static_cast<float>(overlay->pixels[off + 1U]) / 255.0F,
                        static_cast<float>(overlay->pixels[off + 2U]) / 255.0F, sa);
                }
            }
        }
    }

    if (params.aiming)
    {
        DrawArcadeAimCrosshairOverlay(frame->pixels, frame->width, frame->height,
            320.0F, 224.0F, !emitted_aim_reticle_tris);
    }
    if (valid_world_target_lock)
    {
        DrawArcadeTargetLockArcs(frame->pixels, frame->width, frame->height,
            clamped_lock_x, clamped_lock_y, 18.0F, !emitted_world_target_lock_tris);
    }

    return frame;
}

RetailFrontEndFrameResult ComposeRetailSubViewFrame(
    const content::FrontEndScreenBundle& sub_view_bundle,
    const content::FrontEndScreenBundle* const base_shell_bundle,
    const RetailSubViewFrameParams& params,
    const RetailFrontEndRasterLimits limits) noexcept
{
    if (!sub_view_bundle.presentation_capability().valid() ||
        (base_shell_bundle != nullptr &&
         !base_shell_bundle->presentation_capability().valid()))
    {
        return std::unexpected(RetailFrontEndFrameError::InvalidRetailCapability);
    }
    if (limits.maximum_triangles == 0U ||
        limits.maximum_triangles > kRetailFrontEndRasterMaximumTriangles)
    {
        return std::unexpected(RetailFrontEndFrameError::LimitExceeded);
    }

    for (const auto& [unused_scope_name, visual_scope] : sub_view_bundle.visual_scopes())
    {
        (void)unused_scope_name;
        if (!VisualTreeDepthIsBounded(visual_scope.document().root, 0U))
            return std::unexpected(RetailFrontEndFrameError::LimitExceeded);
    }
    if (base_shell_bundle != nullptr)
    {
        for (const auto& [unused_scope_name, visual_scope] : base_shell_bundle->visual_scopes())
        {
            (void)unused_scope_name;
            if (!VisualTreeDepthIsBounded(visual_scope.document().root, 0U))
                return std::unexpected(RetailFrontEndFrameError::LimitExceeded);
        }
    }

    std::vector<RetailFrontEndRasterTriangle> triangles;
    TriangleAppendBudget budget{.remaining = limits.maximum_triangles, .exceeded = false};
    try
    {
        asset::FrontendWidgetIR root_widget = sub_view_bundle.widget_document().root;

        if (base_shell_bundle != nullptr)
        {
            if (const auto* game_scope = base_shell_bundle->FindVisualScope("GAME");
                game_scope != nullptr)
            {
                if (const auto* bg_node =
                        FindVisualNodeByExactId(game_scope->document().root, "background1");
                    bg_node != nullptr)
                {
                    if (const auto* bg_left =
                            FindVisualNodeByExactId(*bg_node, "backgroundleft");
                        bg_left != nullptr)
                    {
                        EmitUnclaimedSubtreeTriangles(*game_scope, *bg_left,
                            kInterfaceElementAxisBridge, 0U, 0U, false, false, budget, triangles);
                        EmitUnclaimedSubtreeTriangles(*game_scope, *bg_left,
                            kInterfaceElementAxisBridge, 0U, 0U, true, false, budget, triangles);
                    }
                    if (const auto* topbar = FindVisualNodeByExactId(*bg_node, "topbar");
                        topbar != nullptr)
                    {
                        EmitUnclaimedSubtreeTriangles(*game_scope, *topbar,
                            kInterfaceElementAxisBridge, 0U, 0U, false, false, budget, triangles);
                    }
                }
            }
            if (budget.exceeded)
                return std::unexpected(RetailFrontEndFrameError::LimitExceeded);
        }

        const std::size_t base_shell_triangle_count = triangles.size();
        if (base_shell_triangle_count > 0U)
        {
            if (auto* dup_bg = FindWidgetMutable(root_widget, "background1");
                dup_bg != nullptr && dup_bg != &root_widget)
            {
                dup_bg->visible = false;
            }
        }

        std::vector<RetailFrontEndRasterTriangle> sub_triangles;
        const auto* const root_scope = root_widget.binding
            ? sub_view_bundle.FindVisualScope(root_widget.binding->scope_reference)
            : nullptr;
        const auto* const root_visual = root_widget.binding
            ? sub_view_bundle.ResolveVisualBinding(root_widget, true)
            : nullptr;

        if (root_scope != nullptr && root_visual != nullptr && root_widget.visible)
        {
            const AffineTransform12 binding_transform{
                .column_vectors = root_widget.binding->transform_values,
            };
            const auto bridged_world =
                ComposeAffineTransforms(kInterfaceElementAxisBridge, binding_transform);
            if (!bridged_world)
                return std::unexpected(RetailFrontEndFrameError::TransformFailure);
            VisualNodeClaimMap claims;
            if (!CollectVisualNodeClaims(sub_view_bundle, root_widget, 0U, true,
                    *bridged_world, true, true, nullptr, claims))
            {
                return std::unexpected(RetailFrontEndFrameError::LimitExceeded);
            }
            PrimaryVisualGroup primary{*root_scope};
            AppendWidgetVisualTriangles(sub_view_bundle, root_widget, 0U, true, claims,
                primary, params.animation_tick, budget, nullptr, sub_triangles);
        }
        else
        {
            VisualNodeClaimMap claims;
            if (!CollectVisualNodeClaims(sub_view_bundle, root_widget, 0U, true,
                    kInterfaceElementAxisBridge, true, true, nullptr, claims))
            {
                return std::unexpected(RetailFrontEndFrameError::LimitExceeded);
            }
            EmitWidgetSubtreeBoundVisuals(sub_view_bundle, root_widget,
                kInterfaceElementAxisBridge, params.animation_tick, claims, budget, sub_triangles);
            if (sub_triangles.empty() && !budget.exceeded)
            {
                if (const auto* primary_scope =
                        sub_view_bundle.FindVisualScope(sub_view_bundle.primary_scope());
                    primary_scope != nullptr)
                {
                    EmitUnclaimedSubtreeTriangles(*primary_scope, primary_scope->document().root,
                        kInterfaceElementAxisBridge, 0U, params.animation_tick,
                        false, false, budget, sub_triangles);
                }
            }
        }
        if (budget.exceeded)
            return std::unexpected(RetailFrontEndFrameError::LimitExceeded);

        triangles.reserve(triangles.size() + sub_triangles.size());
        for (auto& tri : sub_triangles)
            triangles.push_back(std::move(tri));

        if (!params.suppress_static_gui_text)
        {
            const std::map<std::string_view, std::string_view> empty_overrides{};
            EmitWidgetSubtreeText(sub_view_bundle, root_widget, {}, empty_overrides,
                params.adapt_ps2_text_for_pc, budget, triangles);
            if (budget.exceeded)
                return std::unexpected(RetailFrontEndFrameError::LimitExceeded);
        }

        const bool has_dynamic_text = !params.heading.empty() || !params.subheading.empty() ||
            !params.body_lines.empty() || !params.footer_prompt.empty();
        if (has_dynamic_text)
        {
            const retail::FntV3IR* font = sub_view_bundle.ResolveFont("");
            const content::FrontEndTextureBinding* atlas =
                font != nullptr ? sub_view_bundle.ResolveFontAtlas(*font) : nullptr;
            if ((font == nullptr || atlas == nullptr) && base_shell_bundle != nullptr)
            {
                font = base_shell_bundle->ResolveFont("");
                atlas = font != nullptr ? base_shell_bundle->ResolveFontAtlas(*font) : nullptr;
            }

            if (font != nullptr && atlas != nullptr)
            {
                // Title-safe bounds: screen x = 28..620 -> gui left = -292, width = 592;
                // footer lifted to screen y = 368..392 (gui top = -144) to stay cleanly above
                // the y>=400 retail D-pad and button legend icons across all shell backdrops.
                constexpr float kSafeLeft = -292.0F;
                constexpr float kSafeWidth = 592.0F;
                constexpr std::size_t kMaxBodyLines = 12U;

                if (!params.heading.empty())
                {
                    if (!AppendFontTextInRect(font, atlas, params.heading,
                            {.left = kSafeLeft, .top = 192.0F, .width = kSafeWidth, .height = 24.0F},
                            frontend::HorizontalTextAlignment::Left,
                            frontend::VerticalTextAlignment::Center,
                            frontend::TextWrapMode::ExplicitNewlinesOnly,
                            RgbaF{1.0F, 0.90F, 0.44F, 1.0F}, budget, triangles))
                    {
                        return std::unexpected(budget.exceeded
                            ? RetailFrontEndFrameError::LimitExceeded
                            : RetailFrontEndFrameError::AllocationFailure);
                    }
                }
                if (!params.subheading.empty())
                {
                    if (!AppendFontTextInRect(font, atlas, params.subheading,
                            {.left = kSafeLeft, .top = 164.0F, .width = kSafeWidth, .height = 20.0F},
                            frontend::HorizontalTextAlignment::Left,
                            frontend::VerticalTextAlignment::Center,
                            frontend::TextWrapMode::ExplicitNewlinesOnly,
                            RgbaF{0.72F, 0.92F, 1.0F, 1.0F}, budget, triangles))
                    {
                        return std::unexpected(budget.exceeded
                            ? RetailFrontEndFrameError::LimitExceeded
                            : RetailFrontEndFrameError::AllocationFailure);
                    }
                }
                const std::size_t row_count =
                    std::min<std::size_t>(params.body_lines.size(), kMaxBodyLines);
                for (std::size_t row = 0U; row < row_count; ++row)
                {
                    const std::string_view line = params.body_lines[row];
                    if (line.empty())
                        continue;
                    const float row_top = 136.0F - static_cast<float>(row) * 22.0F;
                    const bool highlighted = line.starts_with("> ");
                    const RgbaF row_color = highlighted
                        ? kRetailSelectionHighlightColor
                        : RgbaF{0.86F, 0.94F, 1.0F, 1.0F};
                    if (!AppendFontTextInRect(font, atlas, line,
                            {.left = kSafeLeft, .top = row_top, .width = kSafeWidth, .height = 22.0F},
                            frontend::HorizontalTextAlignment::Left,
                            frontend::VerticalTextAlignment::Top,
                            frontend::TextWrapMode::ExplicitNewlinesOnly,
                            row_color, budget, triangles))
                    {
                        return std::unexpected(budget.exceeded
                            ? RetailFrontEndFrameError::LimitExceeded
                            : RetailFrontEndFrameError::AllocationFailure);
                    }
                }
                if (!params.footer_prompt.empty())
                {
                    if (!AppendFontTextInRect(font, atlas, params.footer_prompt,
                            {.left = kSafeLeft, .top = -144.0F, .width = kSafeWidth, .height = 24.0F},
                            frontend::HorizontalTextAlignment::Left,
                            frontend::VerticalTextAlignment::Center,
                            frontend::TextWrapMode::ExplicitNewlinesOnly,
                            RgbaF{0.78F, 0.94F, 1.0F, 1.0F}, budget, triangles))
                    {
                        return std::unexpected(budget.exceeded
                            ? RetailFrontEndFrameError::LimitExceeded
                            : RetailFrontEndFrameError::AllocationFailure);
                    }
                }
            }
        }
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(RetailFrontEndFrameError::AllocationFailure);
    }

    return RasterizeOrderedTrianglesPorterDuff(triangles, RgbaF{0.02F, 0.05F, 0.11F, 1.0F});
}
} // namespace omega::frontend::presentation
