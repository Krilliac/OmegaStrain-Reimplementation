#include "omega/retail/skm_visual_mesh_decoder.h"

#include "omega/retail/skm_container_descriptor.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace omega::retail
{
namespace
{
using asset::DecodeError;
using asset::DecodeErrorCode;
using asset::DecodeLimits;
using asset::Float3IR;
using asset::SkinInfluenceIR;

constexpr std::uint32_t kSkmVu1BoneBaseRegister = 133U;
constexpr std::uint32_t kSkmVu1BoneRegisterStride = 7U;
constexpr std::uint32_t kSkmSubBatchEndAddr = 104U;
constexpr std::uint32_t kSkmVertexBlockAddr = 4U;
constexpr std::uint32_t kSkmModelHeaderAddr = 117U;

[[nodiscard]] DecodeError MakeError(const DecodeErrorCode code, std::string message)
{
    return DecodeError{
        .code = code,
        .byte_offset = std::nullopt,
        .message = std::move(message),
    };
}

[[nodiscard]] DecodeLimits TightenLimits(const DecodeLimits requested) noexcept
{
    const DecodeLimits ceiling{};
    return DecodeLimits{
        .maximum_input_bytes = std::min(requested.maximum_input_bytes, ceiling.maximum_input_bytes),
        .maximum_output_bytes =
            std::min(requested.maximum_output_bytes, ceiling.maximum_output_bytes),
        .maximum_scratch_bytes =
            std::min(requested.maximum_scratch_bytes, ceiling.maximum_scratch_bytes),
        .maximum_items = std::min(requested.maximum_items, ceiling.maximum_items),
        .maximum_string_bytes =
            std::min(requested.maximum_string_bytes, ceiling.maximum_string_bytes),
        .maximum_nesting_depth =
            std::min(requested.maximum_nesting_depth, ceiling.maximum_nesting_depth),
    };
}

[[nodiscard]] bool CheckedAdd(
    const std::uint64_t left, const std::uint64_t right, std::uint64_t& out) noexcept
{
    if (right > std::numeric_limits<std::uint64_t>::max() - left)
        return false;
    out = left + right;
    return true;
}

[[nodiscard]] std::uint16_t ReadU16(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept
{
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(bytes[offset])) |
        (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(bytes[offset + 1U])) << 8U));
}

[[nodiscard]] std::uint32_t ReadU32(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept
{
    return static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset])) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 1U])) << 8U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 2U])) << 16U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 3U])) << 24U);
}

[[nodiscard]] float ReadF32(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept
{
    return std::bit_cast<float>(ReadU32(bytes, offset));
}

[[nodiscard]] std::uint32_t VlBytes(const std::uint8_t vl) noexcept
{
    switch (vl)
    {
    case 0U:
        return 4U;
    case 1U:
        return 2U;
    case 2U:
        return 1U;
    default:
        return 0U;
    }
}

[[nodiscard]] std::uint32_t AlignUp4(const std::uint32_t v) noexcept
{
    return (v + 3U) & ~std::uint32_t{3U};
}

[[nodiscard]] float CanonicalZero(const float v) noexcept
{
    return v == 0.0F ? 0.0F : v;
}

[[nodiscard]] Float3IR NormalizeSafe(const float x, const float y, const float z) noexcept
{
    const double len_sq = static_cast<double>(x) * static_cast<double>(x) +
                          static_cast<double>(y) * static_cast<double>(y) +
                          static_cast<double>(z) * static_cast<double>(z);
    if (!std::isfinite(len_sq) || len_sq <= 1.0e-12)
        return Float3IR{.x = 0.0F, .y = 1.0F, .z = 0.0F};
    const double inv = 1.0 / std::sqrt(len_sq);
    return Float3IR{
        .x = CanonicalZero(static_cast<float>(static_cast<double>(x) * inv)),
        .y = CanonicalZero(static_cast<float>(static_cast<double>(y) * inv)),
        .z = CanonicalZero(static_cast<float>(static_cast<double>(z) * inv)),
    };
}

struct SkmSubBatch final
{
    std::uint16_t start_vert = 0U;
    std::uint16_t count = 0U;
    std::uint16_t vu1_mat_reg = 0U;
    std::uint16_t weight_flag = 0U;
};

[[nodiscard]] std::uint32_t DecodeBoneIndex(const std::uint16_t vu1_mat_reg) noexcept
{
    if (vu1_mat_reg < kSkmVu1BoneBaseRegister)
        return 0U;
    const std::uint32_t delta = static_cast<std::uint32_t>(vu1_mat_reg) - kSkmVu1BoneBaseRegister;
    if ((delta % kSkmVu1BoneRegisterStride) != 0U)
        return 0U;
    const std::uint32_t bone = delta / kSkmVu1BoneRegisterStride;
    return bone < asset::kMaximumSkeletonJoints ? bone : 0U;
}

void AddInfluence(SkinInfluenceIR& inf, const std::uint32_t bone_index, const float weight) noexcept
{
    if (!std::isfinite(weight) || weight <= 0.0F)
        return;
    for (std::size_t i = 0U; i < inf.used_influences; ++i)
    {
        if (inf.joint_indices[i] == bone_index)
        {
            inf.weights[i] += weight;
            return;
        }
    }
    if (inf.used_influences < asset::kMaximumSkinInfluencesPerVertex)
    {
        const std::size_t slot = inf.used_influences;
        inf.joint_indices[slot] = bone_index;
        inf.weights[slot] = weight;
        ++inf.used_influences;
        return;
    }
    // Replace smallest weight if this influence is stronger.
    std::size_t min_slot = 0U;
    for (std::size_t i = 1U; i < asset::kMaximumSkinInfluencesPerVertex; ++i)
    {
        if (inf.weights[i] < inf.weights[min_slot])
            min_slot = i;
    }
    if (weight > inf.weights[min_slot])
    {
        inf.joint_indices[min_slot] = bone_index;
        inf.weights[min_slot] = weight;
    }
}

void CanonicalizeInfluence(SkinInfluenceIR& inf) noexcept
{
    if (inf.used_influences == 0U)
    {
        inf.joint_indices = {0U, 0U, 0U, 0U};
        inf.weights = {1.0F, 0.0F, 0.0F, 0.0F};
        inf.used_influences = 1U;
        return;
    }
    double sum = 0.0;
    for (std::size_t i = 0U; i < inf.used_influences; ++i)
        sum += static_cast<double>(inf.weights[i]);
    if (!std::isfinite(sum) || sum <= 1.0e-12)
    {
        inf.joint_indices = {inf.joint_indices[0], 0U, 0U, 0U};
        inf.weights = {1.0F, 0.0F, 0.0F, 0.0F};
        inf.used_influences = 1U;
        return;
    }
    for (std::size_t i = 0U; i < inf.used_influences; ++i)
        inf.weights[i] = CanonicalZero(static_cast<float>(static_cast<double>(inf.weights[i]) / sum));
    for (std::size_t i = inf.used_influences; i < asset::kMaximumSkinInfluencesPerVertex; ++i)
    {
        inf.joint_indices[i] = 0U;
        inf.weights[i] = 0.0F;
    }
}
} // namespace

asset::DecodeResult<SkmVisualMeshIR> DecodeSkmVisualMesh(
    const std::span<const std::byte> skm_bytes, const DecodeLimits requested_limits)
{
    try
    {
        const DecodeLimits limits = TightenLimits(requested_limits);
        if (skm_bytes.size() > limits.maximum_input_bytes)
        {
            return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded,
                "skm visual mesh input exceeds decoder byte limit"));
        }

        const auto container = InspectSkmContainer(skm_bytes, limits);
        if (!container)
            return std::unexpected(container.error());

        SkmVisualMeshIR out{};
        out.chunk_count = static_cast<std::uint32_t>(container->chunks.size());

        std::uint64_t retained_items = 0U;
        std::uint64_t retained_bytes = sizeof(SkmVisualMeshIR);
        if (retained_bytes > limits.maximum_output_bytes)
        {
            return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded,
                "skm visual mesh root exceeds decoder output limit"));
        }

        auto charge = [&](const std::uint64_t items,
                          const std::uint64_t bytes) -> asset::DecodeResult<void> {
            std::uint64_t next_items = 0U;
            std::uint64_t next_bytes = 0U;
            if (!CheckedAdd(retained_items, items, next_items) ||
                !CheckedAdd(retained_bytes, bytes, next_bytes))
            {
                return std::unexpected(MakeError(
                    DecodeErrorCode::Overflow, "skm visual mesh retained budget overflows"));
            }
            if (next_items > limits.maximum_items || next_bytes > limits.maximum_output_bytes)
            {
                return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded,
                    "skm visual mesh exceeds decoder item or output limit"));
            }
            retained_items = next_items;
            retained_bytes = next_bytes;
            return {};
        };

        std::array<std::optional<std::uint32_t>, kSkmVu1VertexCacheSlots> vu_slot_to_mesh{};

        for (std::size_t ci = 0U; ci < container->chunks.size(); ++ci)
        {
            const SkmChunkDescriptor& desc = container->chunks[ci];
            if (desc.payload_region.offset > skm_bytes.size() ||
                desc.payload_region.size > skm_bytes.size() - desc.payload_region.offset)
            {
                return std::unexpected(MakeError(
                    DecodeErrorCode::Truncated, "skm chunk payload extends past input"));
            }
            const std::span<const std::byte> chunk = skm_bytes.subspan(
                static_cast<std::size_t>(desc.payload_region.offset),
                static_cast<std::size_t>(desc.payload_region.size));
            const std::uint32_t sec = desc.observed_secondary_count;
            if (sec == 0U || sec > kSkmVu1VertexCacheSlots)
            {
                return std::unexpected(MakeError(
                    DecodeErrorCode::Malformed, "skm chunk vertex count is out of VU1 cache bounds"));
            }

            bool saw_vertices = false;
            bool saw_subbatches = false;
            bool saw_strips = false;
            std::uint16_t strip_index_count = 0U;

            std::vector<SkmSubBatch> sub_batches;
            std::vector<Float3IR> chunk_positions;
            std::vector<Float3IR> chunk_normals;
            std::vector<std::array<float, 2>> chunk_uvs;
            std::vector<float> chunk_blend_weights;
            std::vector<std::uint8_t> strip_bytes;

            std::size_t pos = 0U;
            while (pos < chunk.size())
            {
                if (chunk.size() - pos < 4U)
                {
                    return std::unexpected(MakeError(
                        DecodeErrorCode::Truncated, "skm chunk VIF command is truncated"));
                }
                const std::uint32_t word = ReadU32(chunk, pos);
                pos += 4U;

                const std::uint16_t imm = static_cast<std::uint16_t>(word & 0xFFFFU);
                const std::uint8_t num = static_cast<std::uint8_t>((word >> 16U) & 0xFFU);
                const std::uint8_t cmd = static_cast<std::uint8_t>((word >> 24U) & 0x7FU);

                if (cmd == 0x00U)
                    continue; // NOP
                if (cmd == 0x01U)
                {
                    const std::uint32_t cl = (imm & 0xFFU) == 0U ? 256U : (imm & 0xFFU);
                    const std::uint32_t wl = ((imm >> 8U) & 0xFFU) == 0U ? 256U : ((imm >> 8U) & 0xFFU);
                    if (wl > cl)
                    {
                        return std::unexpected(MakeError(DecodeErrorCode::UnsupportedVariant,
                            "skm chunk does not support fill-mode STCYCL"));
                    }
                    continue;
                }
                if (cmd == 0x02U || cmd == 0x03U || cmd == 0x04U || cmd == 0x05U || cmd == 0x06U ||
                    cmd == 0x07U || cmd == 0x10U || cmd == 0x11U || cmd == 0x13U || cmd == 0x14U ||
                    cmd == 0x15U || cmd == 0x17U)
                {
                    continue; // Immediate-only VIF control / STMOD / MSCAL
                }
                if (cmd == 0x20U)
                {
                    if (chunk.size() - pos < 4U)
                    {
                        return std::unexpected(MakeError(
                            DecodeErrorCode::Truncated, "skm chunk STMASK payload is truncated"));
                    }
                    pos += 4U;
                    continue;
                }
                if (cmd == 0x30U || cmd == 0x31U)
                {
                    if (chunk.size() - pos < 16U)
                    {
                        return std::unexpected(MakeError(
                            DecodeErrorCode::Truncated, "skm chunk STROW/STCOL payload is truncated"));
                    }
                    pos += 16U;
                    continue;
                }
                if (cmd < 0x60U)
                {
                    return std::unexpected(MakeError(
                        DecodeErrorCode::Malformed, "skm chunk contains unrecognized VIF opcode"));
                }

                const std::uint8_t vn = static_cast<std::uint8_t>((cmd >> 2U) & 0x03U);
                const std::uint8_t vl = static_cast<std::uint8_t>(cmd & 0x03U);
                if (vl == 3U)
                {
                    return std::unexpected(MakeError(DecodeErrorCode::UnsupportedVariant,
                        "skm chunk does not support packed V4_5 UNPACK"));
                }
                const std::uint32_t n = (num == 0U) ? 256U : static_cast<std::uint32_t>(num);
                const std::uint32_t elem_bytes = VlBytes(vl);
                const std::uint32_t data_bytes = AlignUp4(n * (static_cast<std::uint32_t>(vn) + 1U) * elem_bytes);
                if (data_bytes > chunk.size() - pos)
                {
                    return std::unexpected(MakeError(
                        DecodeErrorCode::Truncated, "skm chunk UNPACK payload is truncated"));
                }

                const std::size_t data = pos;
                const std::uint16_t addr = static_cast<std::uint16_t>(imm & 0x03FFU);

                if (vn == 3U && vl == 0U) // V4-32
                {
                    if (ci == 0U && addr == kSkmModelHeaderAddr && n == 1U)
                    {
                        std::array<float, 4> hdr{};
                        bool all_finite = true;
                        for (std::size_t k = 0U; k < 4U; ++k)
                        {
                            const float f = ReadF32(chunk, data + k * 4U);
                            if (!std::isfinite(f))
                                all_finite = false;
                            hdr[k] = std::isfinite(f) ? CanonicalZero(f) : 0.0F;
                        }
                        if (all_finite)
                        {
                            out.model_header_qword = hdr;
                            out.has_model_header_qword = true;
                        }
                    }
                    else
                    {
                        chunk_blend_weights.reserve(chunk_blend_weights.size() + static_cast<std::size_t>(n) * 4U);
                        for (std::uint32_t k = 0U; k < n * 4U; ++k)
                        {
                            const float f = ReadF32(chunk, data + static_cast<std::size_t>(k) * 4U);
                            chunk_blend_weights.push_back(
                                (std::isfinite(f) && f >= 0.0F && f <= 1.0F) ? f : 0.0F);
                        }
                    }
                }
                else if (vn == 3U && vl == 1U) // V4-16
                {
                    if (addr == kSkmVertexBlockAddr)
                    {
                        if (n != 2U * sec)
                        {
                            return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                                "skm vertex UNPACK count does not match 2 * secondary_count"));
                        }
                        chunk_positions.clear();
                        chunk_normals.clear();
                        chunk_uvs.clear();
                        chunk_positions.reserve(sec);
                        chunk_normals.reserve(sec);
                        chunk_uvs.reserve(sec);

                        for (std::uint32_t v = 0U; v < sec; ++v)
                        {
                            const std::size_t r0 = data + static_cast<std::size_t>(v) * 16U;
                            const std::size_t r1 = r0 + 8U;
                            const std::int32_t px = static_cast<std::int32_t>(ReadU16(chunk, r0 + 0U)) - 32768;
                            const std::int32_t py = static_cast<std::int32_t>(ReadU16(chunk, r0 + 2U)) - 32768;
                            const std::int32_t pz = static_cast<std::int32_t>(ReadU16(chunk, r0 + 4U)) - 32768;
                            const std::int32_t nz = static_cast<std::int32_t>(ReadU16(chunk, r0 + 6U)) - 32768;

                            const std::int32_t su = static_cast<std::int32_t>(ReadU16(chunk, r1 + 0U)) - 32768;
                            const std::int32_t sv = static_cast<std::int32_t>(ReadU16(chunk, r1 + 2U)) - 32768;
                            const std::int32_t nx = static_cast<std::int32_t>(ReadU16(chunk, r1 + 4U)) - 32768;
                            const std::int32_t ny = static_cast<std::int32_t>(ReadU16(chunk, r1 + 6U)) - 32768;

                            chunk_positions.push_back(Float3IR{
                                .x = CanonicalZero(static_cast<float>(px) * kSkmPositionFixedScale),
                                .y = CanonicalZero(static_cast<float>(py) * kSkmPositionFixedScale),
                                .z = CanonicalZero(static_cast<float>(pz) * kSkmPositionFixedScale),
                            });
                            chunk_normals.push_back(NormalizeSafe(
                                static_cast<float>(nx) * kSkmNormalFixedScale,
                                static_cast<float>(ny) * kSkmNormalFixedScale,
                                static_cast<float>(nz) * kSkmNormalFixedScale));
                            chunk_uvs.push_back(std::array<float, 2>{
                                CanonicalZero(static_cast<float>(su) * kSkmUvFixedScale),
                                CanonicalZero(static_cast<float>(sv) * kSkmUvFixedScale),
                            });
                        }
                        saw_vertices = true;
                    }
                    else if (static_cast<std::uint32_t>(addr) + n == kSkmSubBatchEndAddr && n >= 2U)
                    {
                        sub_batches.clear();
                        sub_batches.reserve(n - 1U);
                        for (std::uint32_t s = 0U; s + 1U < n; ++s)
                        {
                            const std::size_t soff = data + static_cast<std::size_t>(s) * 8U;
                            sub_batches.push_back(SkmSubBatch{
                                .start_vert = ReadU16(chunk, soff + 0U),
                                .count = ReadU16(chunk, soff + 2U),
                                .vu1_mat_reg = ReadU16(chunk, soff + 4U),
                                .weight_flag = ReadU16(chunk, soff + 6U),
                            });
                        }
                        const std::size_t tail = data + static_cast<std::size_t>(n - 1U) * 8U;
                        const std::uint16_t vert_cnt = ReadU16(chunk, tail + 0U);
                        strip_index_count = ReadU16(chunk, tail + 2U);
                        if (vert_cnt != sec)
                        {
                            return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                                "skm sub-batch terminal vertex count mismatches secondary_count"));
                        }
                        saw_subbatches = true;
                    }
                }
                else if (vn == 3U && vl == 2U) // V4-8 strip index stream
                {
                    const std::uint32_t total_raw = n * 4U;
                    strip_bytes.resize(total_raw);
                    for (std::uint32_t k = 0U; k < total_raw; ++k)
                        strip_bytes[k] = std::to_integer<std::uint8_t>(chunk[data + k]);
                    saw_strips = true;
                }

                pos += data_bytes;
            }

            if (!saw_vertices || !saw_subbatches || !saw_strips)
            {
                return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                    "skm chunk missing required vertex, sub-batch, or strip UNPACK block"));
            }
            if (strip_index_count > strip_bytes.size())
            {
                return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                    "skm chunk strip index count exceeds V4-8 payload"));
            }

            std::uint32_t base_slot = 0U;
            if (!sub_batches.empty())
            {
                base_slot = sub_batches[0].start_vert;
                for (const SkmSubBatch& sb : sub_batches)
                    base_slot = std::min<std::uint32_t>(base_slot, sb.start_vert);
            }
            if (base_slot + sec > kSkmVu1VertexCacheSlots)
            {
                return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                    "skm chunk vertex base slot exceeds 38-slot VU1 cache"));
            }

            constexpr std::uint64_t kPerVertexBytes =
                sizeof(Float3IR) + sizeof(Float3IR) + sizeof(std::array<float, 2>) +
                sizeof(SkinInfluenceIR);
            if (auto ok = charge(sec, static_cast<std::uint64_t>(sec) * kPerVertexBytes); !ok)
                return std::unexpected(ok.error());

            const std::uint32_t chunk_vert_base = static_cast<std::uint32_t>(out.positions.size());
            out.positions.insert(out.positions.end(), chunk_positions.begin(), chunk_positions.end());
            out.normals.insert(out.normals.end(), chunk_normals.begin(), chunk_normals.end());
            out.uvs.insert(out.uvs.end(), chunk_uvs.begin(), chunk_uvs.end());
            out.skin_influences.resize(out.positions.size());

            for (std::uint32_t k = 0U; k < sec; ++k)
                vu_slot_to_mesh[base_slot + k] = chunk_vert_base + k;

            // Populate per-vertex skin influences from sub-batches (and optional V4-32 blend weights).
            // Retail PS2 .SKM stores V4-32 blend weights in REVERSE sub_batches order (N-1..0),
            // each sub-batch padded to a 4-float qword boundary: (sb.count + 3U) & ~3U.
            // Sub-batch col3 (`weight_flag`) carries `start_vert - base_slot` (often 0), not a flag.
            if (chunk_blend_weights.empty())
            {
                for (const SkmSubBatch& sb : sub_batches)
                {
                    const std::uint32_t bone = DecodeBoneIndex(sb.vu1_mat_reg);
                    for (std::uint32_t k = 0U; k < sb.count; ++k)
                    {
                        const std::uint32_t slot = static_cast<std::uint32_t>(sb.start_vert) + k;
                        if (slot >= kSkmVu1VertexCacheSlots || !vu_slot_to_mesh[slot].has_value())
                            continue;
                        const std::uint32_t mesh_v = *vu_slot_to_mesh[slot];
                        if (mesh_v < chunk_vert_base)
                            continue;
                        AddInfluence(out.skin_influences[mesh_v], bone, 1.0F);
                    }
                }
            }
            else
            {
                std::size_t weight_cursor = 0U;
                for (std::size_t sb_idx = sub_batches.size(); sb_idx-- > 0U;)
                {
                    const SkmSubBatch& sb = sub_batches[sb_idx];
                    const std::uint32_t bone = DecodeBoneIndex(sb.vu1_mat_reg);
                    for (std::uint32_t k = 0U; k < sb.count; ++k)
                    {
                        const std::size_t w_idx = weight_cursor + k;
                        const float w = (w_idx < chunk_blend_weights.size())
                                            ? chunk_blend_weights[w_idx]
                                            : 0.0F;
                        if (!std::isfinite(w) || !(w > 0.0F))
                            continue;
                        const std::uint32_t slot = static_cast<std::uint32_t>(sb.start_vert) + k;
                        if (slot >= kSkmVu1VertexCacheSlots || !vu_slot_to_mesh[slot].has_value())
                            continue;
                        const std::uint32_t mesh_v = *vu_slot_to_mesh[slot];
                        if (mesh_v < chunk_vert_base)
                            continue;
                        AddInfluence(out.skin_influences[mesh_v], bone, w);
                    }
                    weight_cursor += (static_cast<std::size_t>(sb.count) + 3U) & ~std::size_t{3U};
                }
            }
            for (std::uint32_t k = 0U; k < sec; ++k)
                CanonicalizeInfluence(out.skin_influences[chunk_vert_base + k]);

            // Assemble PS2 GS ADC-bit triangle strip over live VU1 vertex cache slots.
            std::uint32_t prev0 = 0U;
            std::uint32_t prev1 = 0U;
            std::uint32_t history = 0U;
            std::uint32_t parity = 0U;
            for (std::uint16_t si = 0U; si < strip_index_count; ++si)
            {
                const std::uint8_t raw = strip_bytes[si];
                const std::uint32_t slot = static_cast<std::uint32_t>(raw & 0x7FU);
                const bool adc_nodraw = (raw & 0x80U) != 0U;
                if (slot >= kSkmVu1VertexCacheSlots || !vu_slot_to_mesh[slot].has_value())
                {
                    return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                        "skm strip references unpopulated VU1 vertex cache slot"));
                }
                const std::uint32_t v2 = *vu_slot_to_mesh[slot];
                if (history == 0U)
                {
                    prev0 = v2;
                    history = 1U;
                    parity = 0U;
                }
                else if (history == 1U)
                {
                    prev1 = v2;
                    history = 2U;
                    parity = 0U;
                }
                else
                {
                    if (!adc_nodraw)
                    {
                        if (prev0 != prev1 && prev1 != v2 && prev0 != v2)
                        {
                            if (auto ok = charge(3U, 3ULL * sizeof(std::uint32_t)); !ok)
                                return std::unexpected(ok.error());
                            if ((parity & 1U) == 0U)
                            {
                                out.triangle_indices.push_back(prev0);
                                out.triangle_indices.push_back(prev1);
                                out.triangle_indices.push_back(v2);
                            }
                            else
                            {
                                out.triangle_indices.push_back(prev1);
                                out.triangle_indices.push_back(prev0);
                                out.triangle_indices.push_back(v2);
                            }
                        }
                        parity ^= 1U;
                    }
                    else
                    {
                        parity = 0U;
                    }
                    prev0 = prev1;
                    prev1 = v2;
                }
            }
        }

        out.vertex_count = static_cast<std::uint32_t>(out.positions.size());
        out.triangle_count = static_cast<std::uint32_t>(out.triangle_indices.size() / 3U);
        return out;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded, "skm decode allocation failed"));
    }
    catch (const std::length_error&)
    {
        return std::unexpected(MakeError(DecodeErrorCode::Overflow, "skm decode length overflow"));
    }
}

asset::ModelIR BuildModelIrFromSkm(
    const SkmVisualMeshIR& skm, std::optional<asset::SkeletonIR> skeleton)
{
    asset::ModelIR model{};
    model.mesh.positions = skm.positions;
    model.mesh.triangle_indices = skm.triangle_indices;

    if (skeleton.has_value() && !skeleton->joints.empty())
    {
        const std::uint32_t joint_count = static_cast<std::uint32_t>(skeleton->joints.size());
        std::vector<SkinInfluenceIR> clamped;
        clamped.reserve(skm.positions.size());
        for (std::size_t i = 0U; i < skm.positions.size(); ++i)
        {
            SkinInfluenceIR src{};
            if (i < skm.skin_influences.size())
                src = skm.skin_influences[i];
            SkinInfluenceIR dst{};
            for (std::size_t k = 0U; k < src.used_influences && k < asset::kMaximumSkinInfluencesPerVertex;
                 ++k)
            {
                const std::uint32_t j =
                    src.joint_indices[k] < joint_count ? src.joint_indices[k] : 0U;
                AddInfluence(dst, j, src.weights[k]);
            }
            CanonicalizeInfluence(dst);
            clamped.push_back(dst);
        }
        model.skeleton = std::move(skeleton);
        model.skin_influences = std::move(clamped);
    }

    return model;
}
} // namespace omega::retail
