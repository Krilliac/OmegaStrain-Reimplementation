#pragma once

#include "omega/asset/decode.h"
#include "omega/asset/geometry_ir.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace omega::retail
{
// PROVISIONAL / EXPERIMENTAL. This header exposes a retail visual-geometry *candidate* decoder: a
// project-owned reading of a VIF UNPACK stream that is useful for diagnostics and viewers. It is
// not proven retail rendering parity and is deliberately not part of the canonical omega::asset
// IR. Its scale factors, strip assembly, and color/UV domains are unverified project hypotheses.
//
// One project-owned visual mesh reconstructed from a VUM final-payload geometry batch. Positions,
// uvs, colors, and triangle_indices share a single per-batch vertex count. This carries no retail
// material, GS register, or draw-order semantics -- only decoded per-vertex geometry.
// Provisional PS2 GS blend hint inferred from a VUM batch's 6-quadword GIFtag PRIM.ABE
// bit (bit 53) combined with the covering Q-record middle-payload GS ALPHA_1 (0x42) A+D register.
// Carries no proven retail rendering parity claim.
enum class VumBlendHint : std::uint8_t
{
    OpaqueCutout = 0U,
    AlphaBlend = 1U,
    Additive = 2U,
    Subtractive = 3U,
};

struct VumVisualMeshIR
{
    std::vector<asset::Float3IR> positions;
    // Texture coordinates, one per position, in the source signed16 / 4096 domain
    // (approximately [-8, 8), without clamping or normalization).
    std::vector<std::array<float, 2>> uvs;
    // Per-vertex diffuse color, one per position, each component 0..1 (source u8 / 255).
    std::vector<asset::Float3IR> colors;
    // Flat sequence of complete three-index triangles addressing this mesh's positions. When a
    // provisional 6-quadword V4-32 header carries self-consistent strip-break topology slots and a
    // matching vertex-count marker, each sub-strip is emitted independently with local strip parity;
    // otherwise the batch fails closed to a single triangle strip.
    std::vector<std::uint32_t> triangle_indices;
    // Optional provisional material-record ordinal (0..material_count-1) recovered from VUM
    // T-record Q/P span partitioning when decoded from a full VUM container; std::nullopt when
    // decoded from a raw final-payload span or when no T-record covers the batch. Carries no
    // proven retail binding semantics.
    std::optional<std::uint32_t> material_index;
    // Provisional blend hint derived from GIFtag PRIM.ABE and middle-payload GS ALPHA_1 (0x42).
    VumBlendHint blend_hint = VumBlendHint::OpaqueCutout;
    // Provisional fog-enable bit derived from GIFtag PRIM.FGE (bit 52).
    bool gs_fog_enabled = false;
    // Provisional PS2 GS ALPHA_1 (0x42) FIX byte (clamped to 0..128) when Pass-0 low byte is 0x64U.
    std::optional<std::uint8_t> gs_fixed_alpha{};
    // Provisional Pass-1+ ALPHA_1 (0x42) 0x68U additive reflection detection and clamped FIX byte.
    bool has_additive_reflection_pass = false;
    std::uint8_t reflection_fix_alpha = 0U;
    // Provisional 3-layer (+0x68/-0x62) micro-detail pass detection and clamped Pass-1/Pass-2 FIX bytes.
    bool has_micro_detail_pass = false;
    std::optional<std::uint8_t> micro_detail_add_fix_alpha{};
    std::optional<std::uint8_t> micro_detail_sub_fix_alpha{};

    bool operator==(const VumVisualMeshIR&) const = default;
};

struct VumVisualGeometryIR
{
    std::vector<VumVisualMeshIR> meshes;

    bool operator==(const VumVisualGeometryIR&) const = default;
};

// [any worker thread; reentrant] Decodes the geometry batches from a VUM final-payload VIF packet
// stream span (already isolated to [final_payload_begin, primary_end)). Skips a leading 16-byte
// DMA-END tag ({0x70000000, 0, 0, 0}) when present, flushes batches on deferred MSCL (0x4C43534D)
// markers, and skips exact uninitialized empty-AABB sentinels (+FLT_MAX, -FLT_MAX) on V4-32
// vectors 0..1 while failing closed with Malformed on NaN, Inf, or non-sentinel out-of-range
// (|component| > 1e6) anchors. Handles NOP, non-fill STCYCL, STMOD, STMASK, STROW, FLUSH, MSCAL,
// and the unpacked VIF attribute forms used below. Fill-mode STCYCL and packed V4_5 return
// UnsupportedVariant before their payload semantics can desynchronize the walk. Per batch,
// reconstructs per-vertex positions from the two V4-32 anchor points (signed USN=0 V3-16 via
// center + (s16/32768) * halfext; unsigned USN=1 V3-16 via VUM header origin + STROW 0x47000000
// when available or AABB-min + (u16 - u16_min)/256 fallback, filtering degenerate strip-stitch
// triangles), UVs (V2-16 / 4096, unsigned when USN=1 + STMOD=1 + STROW 0x45000000), and colors
// (V3-8 / 255, or second-block PS2 GS RGBA / 128 clamped when STMOD=0 + STROW.w=0x80). Fail-soft:
// a batch that cannot be parsed coherently stops further batch decoding for that stream and the
// coherent batches decoded so far are returned. No claim is made that reconstructed positions match
// any other retail representation. Caller limits bound the complete input span, cumulative retained
// meshes/attributes/indices, parsed items, and peak dynamic BatchState storage. Caller limits can
// only tighten the fixed decoder ceilings (the asset::DecodeLimits defaults); a larger caller value
// is clamped, never honored.
[[nodiscard]] asset::DecodeResult<VumVisualGeometryIR> DecodeVumVisualGeometryBatches(
    std::span<const std::byte> final_payload, asset::DecodeLimits limits = {});

// [any worker thread; reentrant] Convenience wrapper: validates the full VUM byte layout, isolates
// the final payload region, and decodes its geometry batches.
[[nodiscard]] asset::DecodeResult<VumVisualGeometryIR> DecodeVumVisualGeometry(
    std::span<const std::byte> vum_bytes, asset::DecodeLimits limits = {});
} // namespace omega::retail
