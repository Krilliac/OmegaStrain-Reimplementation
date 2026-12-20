#pragma once

#include "omega/asset/decode.h"
#include "omega/asset/geometry_ir.h"
#include "omega/asset/model_ir.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace omega::retail
{
// PROVISIONAL / STRUCTURAL CANDIDATE DECODER.
// Decodes a retail SKM container's chunked PS2 VIF1 streams (UNPACK V4-32 model header / blend
// weights, UNPACK V4-16 skinning sub-batches and biased int16 vertex/normal/UV pairs, UNPACK V4-8
// PS2 GS ADC-bit triangle strips over the 38-slot VU1 vertex cache) into owned geometry and
// per-vertex skin-influence tables. No claim of verified retail rendering parity is made.

inline constexpr std::size_t kSkmVu1VertexCacheSlots = 38U;
inline constexpr float kSkmPositionFixedScale = 1.0F / 256.0F;
inline constexpr float kSkmNormalFixedScale = 1.0F / 256.0F;
// Inferred from indexed UV endpoints and paired actor renders (see
// docs/parity-ledger.md). The original sampler has not been calibrated.
// Keep negative and tiled coordinates intact for the sampler.
inline constexpr float kSkmUvFixedScale = 1.0F / 256.0F;

struct SkmVisualMeshIR
{
    std::vector<asset::Float3IR> positions;
    std::vector<asset::Float3IR> normals;
    std::vector<std::array<float, 2>> uvs;
    std::vector<std::uint32_t> triangle_indices;
    std::vector<asset::SkinInfluenceIR> skin_influences;
    std::uint32_t chunk_count = 0U;
    std::uint32_t vertex_count = 0U;
    std::uint32_t triangle_count = 0U;
    std::array<float, 4> model_header_qword{};
    bool has_model_header_qword = false;

    bool operator==(const SkmVisualMeshIR&) const = default;
};

// [any worker thread; reentrant] Validates an SKM container via InspectSkmContainer and walks
// every chunk's PS2 VIF1 stream up to MSCAL (0x14), populating vertex positions, normals, UVs,
// skin influences, and non-degenerate triangle indices. Fails closed on malformed/truncated VIF
// packets, out-of-cache strip references, or caller DecodeLimits breaches (which can only tighten
// fixed ceilings). Errors never include input-derived text.
[[nodiscard]] asset::DecodeResult<SkmVisualMeshIR> DecodeSkmVisualMesh(
    std::span<const std::byte> skm_bytes, asset::DecodeLimits limits = {});

// [any thread; reentrant] Converts a decoded SkmVisualMeshIR and optional SkeletonIR into a
// canonical asset::ModelIR (clamping any skin-influence bone index to the supplied skeleton joint
// count so downstream validators and glTF 2.0 exporters always see valid invariants).
[[nodiscard]] asset::ModelIR BuildModelIrFromSkm(
    const SkmVisualMeshIR& skm, std::optional<asset::SkeletonIR> skeleton = std::nullopt);
} // namespace omega::retail
