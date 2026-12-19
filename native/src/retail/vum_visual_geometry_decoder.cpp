#include "omega/retail/vum_visual_geometry_decoder.h"

#include "vum_layout_internal.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iterator>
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

[[nodiscard]] DecodeError Error(const DecodeErrorCode code, std::string message)
{
    return DecodeError{.code = code,
                       .byte_offset = std::nullopt,
                       .message = std::move(message)};
}

[[nodiscard]] DecodeError Error(std::string message)
{
    return Error(DecodeErrorCode::Malformed, std::move(message));
}

// Project safety bound on anchor coordinates. It is not an observed retail maximum; it only keeps
// center/half-extent arithmetic finite in single precision.
constexpr float kMaximumAnchorCoordinate = 1.0e6F;
constexpr std::uint32_t kDmaEndTagWord = 0x70000000U;
constexpr std::uint32_t kDeferredMsclWord = 0x4C43534DU;
constexpr std::uint32_t kFloatMaximumBits = 0x7F7FFFFFU;
constexpr std::uint32_t kFloatNegativeMaximumBits = 0xFF7FFFFFU;
constexpr std::uint32_t kPositionStrowAddBits = 0x47000000U;
constexpr std::uint32_t kUvStrowAddBits = 0x45000000U;
constexpr std::uint32_t kPs2GsColorAlphaRowWord = 0x80U;
constexpr std::uint32_t kHeaderSlotQuadwordCount = 6U;
constexpr std::size_t kHeaderSlotByteOffset = 32U;
constexpr std::size_t kHeaderSlotCount = 12U;
constexpr std::uint32_t kHeaderSlotSentinel = 2U;
constexpr std::size_t kHeaderMarkerByteOffset = 80U;
constexpr std::uint32_t kHeaderMarkerHighBit = 0x8000U;

[[nodiscard]] bool IsBoundedCoordinate(const float value) noexcept
{
    return std::isfinite(value) && std::fabs(value) <= kMaximumAnchorCoordinate;
}

// Fixed, unraiseable decoder ceilings: the asset::DecodeLimits defaults. Caller limits can only
// tighten them.
[[nodiscard]] DecodeLimits TightenToCeilings(const DecodeLimits requested) noexcept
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

[[nodiscard]] bool Add(const std::uint64_t left, const std::uint64_t right,
                       std::uint64_t& result) noexcept
{
    if (right > std::numeric_limits<std::uint64_t>::max() - left)
        return false;
    result = left + right;
    return true;
}

[[nodiscard]] bool Multiply(const std::uint64_t left, const std::uint64_t right,
                            std::uint64_t& result) noexcept
{
    if (left != 0U && right > std::numeric_limits<std::uint64_t>::max() / left)
        return false;
    result = left * right;
    return true;
}

[[nodiscard]] asset::DecodeResult<void> Accumulate(std::uint64_t& total,
                                                   const std::uint64_t amount,
                                                   const std::uint64_t limit,
                                                   const char* overflow_message,
                                                   const char* limit_message)
{
    std::uint64_t next = 0U;
    if (!Add(total, amount, next))
        return std::unexpected(Error(DecodeErrorCode::Overflow, overflow_message));
    if (next > limit)
        return std::unexpected(Error(DecodeErrorCode::LimitExceeded, limit_message));
    total = next;
    return {};
}

[[nodiscard]] std::uint32_t ReadU32(const std::span<const std::byte> bytes,
                                    const std::size_t offset) noexcept
{
    return static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset])) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 1U])) << 8U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 2U])) << 16U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 3U])) << 24U);
}

[[nodiscard]] float ReadF32(const std::span<const std::byte> bytes,
                            const std::size_t offset) noexcept
{
    return std::bit_cast<float>(ReadU32(bytes, offset));
}

[[nodiscard]] std::int16_t ReadS16(const std::span<const std::byte> bytes,
                                   const std::size_t offset) noexcept
{
    return static_cast<std::int16_t>(
        static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(bytes[offset])) |
        (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(bytes[offset + 1U])) << 8U));
}

// One VIF UNPACK: bytes-per-component for the vl field, and component count for vn.
[[nodiscard]] std::uint32_t VlBytes(const std::uint8_t vl) noexcept
{
    switch (vl)
    {
    case 0U:
        return 4U; // 32-bit
    case 1U:
        return 2U; // 16-bit
    case 2U:
        return 1U; // 8-bit
    default:
        return 0U; // packed V4_5 is rejected before this helper is called
    }
}

[[nodiscard]] std::uint32_t AlignUp4(const std::uint32_t value) noexcept
{
    return (value + 3U) & ~static_cast<std::uint32_t>(3U);
}

struct MiddlePayloadAlphaScan
{
    std::optional<VumBlendHint> alpha_blend_hint{};
    std::optional<std::uint8_t> gs_fixed_alpha{};
    bool has_additive_reflection_pass = false;
    std::uint8_t reflection_fix_alpha = 0U;
    bool has_micro_detail_pass = false;
    std::optional<std::uint8_t> micro_detail_add_fix_alpha{};
    std::optional<std::uint8_t> micro_detail_sub_fix_alpha{};
};

struct MaterialSpan
{
    std::uint32_t final_rel = 0U;
    std::optional<std::uint32_t> material_index;
    MiddlePayloadAlphaScan alpha{};
};

struct QRecordSpan
{
    std::uint32_t record_offset = 0U;
    std::uint32_t middle_begin = 0U;
    std::uint32_t final_rel = 0U;
    bool has_final_rel = false;
    MiddlePayloadAlphaScan alpha{};
};

[[nodiscard]] std::uint64_t ReadU64(const std::span<const std::byte> bytes,
                                    const std::size_t offset) noexcept
{
    return static_cast<std::uint64_t>(ReadU32(bytes, offset)) |
           (static_cast<std::uint64_t>(ReadU32(bytes, offset + 4U)) << 32U);
}

// Scans a Q-record middle-payload span for 16-byte-aligned PS2 GS A+D pairs targeting ALPHA_1
// (register 0x42). Preserves Pass-0 (first recognized ALPHA_1 selector) as `alpha_blend_hint`,
// records `gs_fixed_alpha = min((val >> 32) & 0xFF, 128)` when Pass-0 low byte is 0x64U, and
// continues scanning subsequent ALPHA_1 writes to detect either a 2-layer Pass-1+ 0x68U additive
// reflection coat or a 3-layer (+0x68U / -0x62U) micro-detail emboss pair (clearing the 2-layer
// reflection flag while capturing both clamped FIX bytes when 0x62U follows Pass-1 0x68U).
[[nodiscard]] MiddlePayloadAlphaScan ScanMiddlePayloadAlphaBlendHint(
    const std::span<const std::byte> vum_bytes, const std::uint32_t mid_begin,
    const std::uint32_t mid_end) noexcept
{
    MiddlePayloadAlphaScan out{};
    if (mid_end <= mid_begin || mid_end > vum_bytes.size())
        return out;
    for (std::uint64_t off = mid_begin; off + 16U <= mid_end; off += 16U)
    {
        const std::uint64_t reg = ReadU64(vum_bytes, static_cast<std::size_t>(off + 8U));
        if (reg != 0x42ULL)
            continue;
        const std::uint64_t val = ReadU64(vum_bytes, static_cast<std::size_t>(off));
        const std::uint8_t low_byte = static_cast<std::uint8_t>(val & 0xFFULL);
        const auto fix_alpha = static_cast<std::uint8_t>(
            std::min<std::uint64_t>((val >> 32U) & 0xFFULL, 128ULL));

        if (!out.alpha_blend_hint.has_value())
        {
            if (low_byte == 0x68U || low_byte == 0x48U)
            {
                out.alpha_blend_hint = VumBlendHint::Additive;
            }
            else if (low_byte == 0x62U)
            {
                out.alpha_blend_hint = VumBlendHint::Subtractive;
            }
            else if (low_byte == 0x44U)
            {
                out.alpha_blend_hint = VumBlendHint::AlphaBlend;
            }
            else if (low_byte == 0x64U)
            {
                out.alpha_blend_hint = VumBlendHint::AlphaBlend;
                out.gs_fixed_alpha = fix_alpha;
            }
            continue;
        }

        if (low_byte == 0x62U)
        {
            if (out.has_additive_reflection_pass)
            {
                const std::uint8_t add_fix = out.reflection_fix_alpha;
                out.has_micro_detail_pass = true;
                out.micro_detail_add_fix_alpha = add_fix;
                out.micro_detail_sub_fix_alpha = fix_alpha;
            }
            out.has_additive_reflection_pass = false;
            out.reflection_fix_alpha = 0U;
            break;
        }
        if (low_byte == 0x68U && !out.has_additive_reflection_pass && !out.has_micro_detail_pass)
        {
            out.has_additive_reflection_pass = true;
            out.reflection_fix_alpha = fix_alpha;
        }
    }
    return out;
}

// Accumulated attribute blocks for one geometry batch, in stream order.
struct BatchState
{
    std::array<Float3IR, 2> anchors{};
    bool has_anchors = false;
    bool skip_empty_sentinel = false;
    bool use_unsigned_positions = false;
    bool positions_strow_add = false;
    bool use_unsigned_uvs = false;
    bool colors_ps2_gs_scale = false;
    bool has_header_strip_slots = false;
    bool gs_abe_enabled = false;
    bool gs_fog_enabled = false;
    std::array<std::uint32_t, kHeaderSlotCount> header_strip_slots{};
    std::uint32_t header_vertex_marker = 0U;
    std::size_t start_offset = 0U;
    std::vector<std::array<std::int16_t, 3>> raw_positions; // V3-16 box fractions or raw u16 bits
    std::vector<std::array<std::uint8_t, 3>> colors;        // V3-8 color block
    std::vector<std::array<std::int16_t, 2>> uvs;           // V2-16
};

struct BatchShape
{
    std::size_t vertex_count = 0U;
    std::uint64_t triangle_index_count = 0U;
};

struct RetainedBudget
{
    std::uint64_t items = 0U;
    std::uint64_t output_bytes = 0U;
};

[[nodiscard]] bool IsDegenerateStripTriangle(const BatchState& batch,
                                             const std::size_t index) noexcept
{
    const auto& p0 = batch.raw_positions[index];
    const auto& p1 = batch.raw_positions[index + 1U];
    const auto& p2 = batch.raw_positions[index + 2U];
    return p0 == p1 || p1 == p2 || p0 == p2;
}

[[nodiscard]] asset::DecodeResult<void> CheckBatchScratchBudget(
    const std::uint64_t position_count, const std::uint64_t color_count,
    const std::uint64_t uv_count, const DecodeLimits limits)
{
    constexpr std::array<std::uint64_t, 3> element_bytes{
        sizeof(std::array<std::int16_t, 3>),
        sizeof(std::array<std::uint8_t, 3>),
        sizeof(std::array<std::int16_t, 2>),
    };
    const std::array<std::uint64_t, 3> counts{position_count, color_count, uv_count};
    std::uint64_t scratch_bytes = 0U;
    for (std::size_t index = 0U; index < counts.size(); ++index)
    {
        std::uint64_t bytes = 0U;
        if (!Multiply(counts[index], element_bytes[index], bytes) ||
            !Add(scratch_bytes, bytes, scratch_bytes))
        {
            return std::unexpected(
                Error(DecodeErrorCode::Overflow, "vum visual geometry scratch size overflows"));
        }
    }
    if (scratch_bytes > limits.maximum_scratch_bytes)
    {
        return std::unexpected(Error(DecodeErrorCode::LimitExceeded,
            "vum visual geometry batch exceeds decoder scratch limit"));
    }
    return {};
}

[[nodiscard]] std::size_t ResolveSubStripBounds(
    const BatchState& batch, const std::size_t vertex_count,
    std::array<std::size_t, kHeaderSlotCount + 2U>& out_bounds) noexcept
{
    out_bounds[0] = 0U;
    out_bounds[1] = vertex_count;
    if (!batch.has_header_strip_slots || !batch.use_unsigned_positions)
        return 2U;
    if (vertex_count > 0x7FFFU ||
        batch.header_vertex_marker !=
            (kHeaderMarkerHighBit | static_cast<std::uint32_t>(vertex_count)))
    {
        return 2U;
    }
    if (batch.header_strip_slots[kHeaderSlotCount - 1U] != kHeaderSlotSentinel)
        return 2U;

    std::array<std::size_t, kHeaderSlotCount> active_starts{};
    std::size_t active_count = 0U;
    std::size_t prev_start = 0U;
    bool seen_sentinel = false;
    for (const std::uint32_t slot : batch.header_strip_slots)
    {
        if (slot < kHeaderSlotSentinel || (slot % 3U) != kHeaderSlotSentinel)
            return 2U;
        if (slot == kHeaderSlotSentinel)
        {
            seen_sentinel = true;
            continue;
        }
        if (seen_sentinel)
            return 2U;

        const std::size_t start = static_cast<std::size_t>((slot - kHeaderSlotSentinel) / 3U);
        if (start < prev_start + 3U || start + 3U > vertex_count)
            return 2U;
        active_starts[active_count++] = start;
        prev_start = start;
    }
    if (active_count == 0U)
        return 2U;

    for (std::size_t index = 0U; index < active_count; ++index)
        out_bounds[1U + index] = active_starts[index];
    out_bounds[1U + active_count] = vertex_count;
    return active_count + 2U;
}

[[nodiscard]] asset::DecodeResult<std::optional<BatchShape>> DescribeBatch(
    const BatchState& batch)
{
    if (!batch.has_anchors || batch.raw_positions.size() < 3U || batch.uvs.empty())
        return std::nullopt;

    const std::size_t vertex_count =
        std::min(batch.raw_positions.size(), batch.uvs.size());
    if (vertex_count < 3U)
        return std::nullopt;

    std::array<std::size_t, kHeaderSlotCount + 2U> bounds{};
    const std::size_t bound_count = ResolveSubStripBounds(batch, vertex_count, bounds);
    std::uint64_t triangle_count = 0U;
    for (std::size_t seg = 0U; seg + 1U < bound_count; ++seg)
    {
        const std::size_t seg_begin = bounds[seg];
        const std::size_t seg_end = bounds[seg + 1U];
        for (std::size_t index = seg_begin; index + 2U < seg_end; ++index)
        {
            if (batch.use_unsigned_positions && IsDegenerateStripTriangle(batch, index))
                continue;
            ++triangle_count;
        }
    }
    if (triangle_count == 0U)
        return std::nullopt;

    std::uint64_t triangle_index_count = 0U;
    if (!Multiply(triangle_count, 3U, triangle_index_count))
    {
        return std::unexpected(Error(
            DecodeErrorCode::Overflow, "vum visual geometry triangle count overflows"));
    }
    return BatchShape{
        .vertex_count = vertex_count,
        .triangle_index_count = triangle_index_count,
    };
}

[[nodiscard]] asset::DecodeResult<RetainedBudget> ProjectRetainedBudget(
    const RetainedBudget current, const BatchShape shape, const DecodeLimits limits)
{
    RetainedBudget next = current;

    auto item_result = Accumulate(next.items, 1U, limits.maximum_items,
        "vum visual geometry decoded item count overflows",
        "vum visual geometry items exceed decoder limit");
    if (!item_result)
        return std::unexpected(item_result.error());

    std::uint64_t vertex_items = 0U;
    if (!Multiply(static_cast<std::uint64_t>(shape.vertex_count), 3U, vertex_items))
    {
        return std::unexpected(Error(
            DecodeErrorCode::Overflow, "vum visual geometry decoded item count overflows"));
    }
    item_result = Accumulate(next.items, vertex_items, limits.maximum_items,
        "vum visual geometry decoded item count overflows",
        "vum visual geometry items exceed decoder limit");
    if (!item_result)
        return std::unexpected(item_result.error());
    item_result = Accumulate(next.items, shape.triangle_index_count, limits.maximum_items,
        "vum visual geometry decoded item count overflows",
        "vum visual geometry items exceed decoder limit");
    if (!item_result)
        return std::unexpected(item_result.error());

    auto output_result = Accumulate(next.output_bytes, sizeof(VumVisualMeshIR),
        limits.maximum_output_bytes, "vum visual geometry decoded output size overflows",
        "vum visual geometry exceeds decoder output limit");
    if (!output_result)
        return std::unexpected(output_result.error());

    constexpr std::array<std::uint64_t, 3> vertex_element_bytes{
        sizeof(Float3IR), sizeof(std::array<float, 2>), sizeof(Float3IR)};
    for (const std::uint64_t element_bytes : vertex_element_bytes)
    {
        std::uint64_t bytes = 0U;
        if (!Multiply(static_cast<std::uint64_t>(shape.vertex_count), element_bytes, bytes))
        {
            return std::unexpected(Error(
                DecodeErrorCode::Overflow, "vum visual geometry decoded output size overflows"));
        }
        output_result = Accumulate(next.output_bytes, bytes, limits.maximum_output_bytes,
            "vum visual geometry decoded output size overflows",
            "vum visual geometry exceeds decoder output limit");
        if (!output_result)
            return std::unexpected(output_result.error());
    }

    std::uint64_t triangle_bytes = 0U;
    if (!Multiply(shape.triangle_index_count, sizeof(std::uint32_t), triangle_bytes))
    {
        return std::unexpected(Error(
            DecodeErrorCode::Overflow, "vum visual geometry decoded output size overflows"));
    }
    output_result = Accumulate(next.output_bytes, triangle_bytes, limits.maximum_output_bytes,
        "vum visual geometry decoded output size overflows",
        "vum visual geometry exceeds decoder output limit");
    if (!output_result)
        return std::unexpected(output_result.error());
    return next;
}

[[nodiscard]] asset::DecodeResult<VumVisualMeshIR> FlushBatch(
    const BatchState& batch, const BatchShape shape,
    const std::optional<Float3IR> header_origin,
    const std::span<const MaterialSpan> t_material_spans)
{
    const std::size_t vertex_count = shape.vertex_count;
    const Float3IR a0 = batch.anchors[0];
    const Float3IR a1 = batch.anchors[1];
    const Float3IR center{
        .x = (a0.x + a1.x) * 0.5F,
        .y = (a0.y + a1.y) * 0.5F,
        .z = (a0.z + a1.z) * 0.5F,
    };
    const Float3IR halfext{
        .x = std::fabs(a1.x - a0.x) * 0.5F,
        .y = std::fabs(a1.y - a0.y) * 0.5F,
        .z = std::fabs(a1.z - a0.z) * 0.5F,
    };
    const Float3IR anchor_min{
        .x = std::min(a0.x, a1.x),
        .y = std::min(a0.y, a1.y),
        .z = std::min(a0.z, a1.z),
    };

    const bool use_origin_strow_add =
        batch.use_unsigned_positions && header_origin.has_value() && batch.positions_strow_add;
    std::array<std::uint16_t, 3> u16_min{
        std::numeric_limits<std::uint16_t>::max(),
        std::numeric_limits<std::uint16_t>::max(),
        std::numeric_limits<std::uint16_t>::max(),
    };
    if (batch.use_unsigned_positions && !use_origin_strow_add)
    {
        for (std::size_t index = 0U; index < vertex_count; ++index)
        {
            const auto& raw = batch.raw_positions[index];
            for (std::size_t axis = 0U; axis < 3U; ++axis)
            {
                const auto sample = static_cast<std::uint16_t>(raw[axis]);
                if (sample < u16_min[axis])
                    u16_min[axis] = sample;
            }
        }
    }

    VumVisualMeshIR mesh;
    mesh.positions.reserve(vertex_count);
    mesh.uvs.reserve(vertex_count);
    mesh.colors.reserve(vertex_count);
    mesh.triangle_indices.reserve(static_cast<std::size_t>(shape.triangle_index_count));
    for (std::size_t index = 0U; index < vertex_count; ++index)
    {
        const auto& raw = batch.raw_positions[index];
        if (!batch.use_unsigned_positions)
        {
            // pos_c = center_c + (s16 / 32768) * halfext_c (provisional project hypothesis).
            mesh.positions.push_back(Float3IR{
                .x = center.x + (static_cast<float>(raw[0]) / 32768.0F) * halfext.x,
                .y = center.y + (static_cast<float>(raw[1]) / 32768.0F) * halfext.y,
                .z = center.z + (static_cast<float>(raw[2]) / 32768.0F) * halfext.z,
            });
        }
        else if (use_origin_strow_add)
        {
            const float vx = header_origin->x +
                std::bit_cast<float>(kPositionStrowAddBits +
                    static_cast<std::uint32_t>(static_cast<std::uint16_t>(raw[0])));
            const float vy = header_origin->y +
                std::bit_cast<float>(kPositionStrowAddBits +
                    static_cast<std::uint32_t>(static_cast<std::uint16_t>(raw[1])));
            const float vz = header_origin->z +
                std::bit_cast<float>(kPositionStrowAddBits +
                    static_cast<std::uint32_t>(static_cast<std::uint16_t>(raw[2])));
            if (!std::isfinite(vx) || !std::isfinite(vy) || !std::isfinite(vz))
            {
                return std::unexpected(Error(DecodeErrorCode::Malformed,
                    "vum visual geometry decoded position is not finite"));
            }
            mesh.positions.push_back(Float3IR{.x = vx, .y = vy, .z = vz});
        }
        else
        {
            const auto ux = static_cast<std::uint32_t>(static_cast<std::uint16_t>(raw[0]));
            const auto uy = static_cast<std::uint32_t>(static_cast<std::uint16_t>(raw[1]));
            const auto uz = static_cast<std::uint32_t>(static_cast<std::uint16_t>(raw[2]));
            const float vx =
                anchor_min.x + static_cast<float>(ux - static_cast<std::uint32_t>(u16_min[0])) / 256.0F;
            const float vy =
                anchor_min.y + static_cast<float>(uy - static_cast<std::uint32_t>(u16_min[1])) / 256.0F;
            const float vz =
                anchor_min.z + static_cast<float>(uz - static_cast<std::uint32_t>(u16_min[2])) / 256.0F;
            if (!std::isfinite(vx) || !std::isfinite(vy) || !std::isfinite(vz))
            {
                return std::unexpected(Error(DecodeErrorCode::Malformed,
                    "vum visual geometry decoded position is not finite"));
            }
            mesh.positions.push_back(Float3IR{.x = vx, .y = vy, .z = vz});
        }

        const auto& uv = batch.uvs[index];
        if (batch.use_unsigned_uvs)
        {
            mesh.uvs.push_back(std::array<float, 2>{
                static_cast<float>(static_cast<std::uint16_t>(uv[0])) / 4096.0F,
                static_cast<float>(static_cast<std::uint16_t>(uv[1])) / 4096.0F});
        }
        else
        {
            mesh.uvs.push_back(std::array<float, 2>{
                static_cast<float>(uv[0]) / 4096.0F, static_cast<float>(uv[1]) / 4096.0F});
        }

        if (index < batch.colors.size())
        {
            const auto& color = batch.colors[index];
            if (batch.colors_ps2_gs_scale)
            {
                // PS2 GS MODULATE (TEX0.TFX=0) scales vertex RGB by 1/128, so raw bytes
                // 129..255 intentionally overbrighten texture albedo up to 255/128 (~1.992x)
                // before final COLCLAMP=1 saturation in the fragment stage.
                mesh.colors.push_back(Float3IR{
                    .x = static_cast<float>(color[0]) / 128.0F,
                    .y = static_cast<float>(color[1]) / 128.0F,
                    .z = static_cast<float>(color[2]) / 128.0F,
                });
            }
            else
            {
                mesh.colors.push_back(Float3IR{
                    .x = static_cast<float>(color[0]) / 255.0F,
                    .y = static_cast<float>(color[1]) / 255.0F,
                    .z = static_cast<float>(color[2]) / 255.0F,
                });
            }
        }
        else
        {
            mesh.colors.push_back(Float3IR{.x = 1.0F, .y = 1.0F, .z = 1.0F});
        }
    }

    // One or more triangle strips per batch. When valid 6-quadword V4-32 strip-break slots are
    // present for a USN=1 batch, each sub-strip restarts local strip-parity winding; otherwise
    // the batch falls back to a single strip. For USN=1 strips, degenerate stitch triangles
    // sharing two identical raw vertices are skipped while preserving local strip parity winding.
    std::array<std::size_t, kHeaderSlotCount + 2U> bounds{};
    const std::size_t bound_count = ResolveSubStripBounds(batch, vertex_count, bounds);
    for (std::size_t seg = 0U; seg + 1U < bound_count; ++seg)
    {
        const std::size_t seg_begin = bounds[seg];
        const std::size_t seg_end = bounds[seg + 1U];
        for (std::size_t index = seg_begin; index + 2U < seg_end; ++index)
        {
            if (batch.use_unsigned_positions && IsDegenerateStripTriangle(batch, index))
                continue;
            const std::size_t local_index = index - seg_begin;
            const auto v0 = static_cast<std::uint32_t>(index);
            const auto v1 = static_cast<std::uint32_t>(index + 1U);
            const auto v2 = static_cast<std::uint32_t>(index + 2U);
            if ((local_index & 1U) == 0U)
            {
                mesh.triangle_indices.push_back(v0);
                mesh.triangle_indices.push_back(v1);
                mesh.triangle_indices.push_back(v2);
            }
            else
            {
                mesh.triangle_indices.push_back(v1);
                mesh.triangle_indices.push_back(v0);
                mesh.triangle_indices.push_back(v2);
            }
        }
    }

    const MaterialSpan* covering_span = nullptr;
    if (!t_material_spans.empty())
    {
        const auto it = std::upper_bound(
            t_material_spans.begin(), t_material_spans.end(), batch.start_offset,
            [](const std::size_t batch_offset, const MaterialSpan& span) noexcept {
                return batch_offset < static_cast<std::size_t>(span.final_rel);
            });
        if (it != t_material_spans.begin())
        {
            covering_span = &(*std::prev(it));
            mesh.material_index = covering_span->material_index;
        }
    }

    mesh.gs_fog_enabled = batch.gs_fog_enabled;
    if (!batch.gs_abe_enabled)
    {
        mesh.blend_hint = VumBlendHint::OpaqueCutout;
    }
    else if (covering_span != nullptr && covering_span->alpha.alpha_blend_hint.has_value())
    {
        mesh.blend_hint = *covering_span->alpha.alpha_blend_hint;
        mesh.gs_fixed_alpha = covering_span->alpha.gs_fixed_alpha;
    }
    else
    {
        mesh.blend_hint = VumBlendHint::AlphaBlend;
    }

    if (covering_span != nullptr && covering_span->alpha.has_additive_reflection_pass)
    {
        mesh.has_additive_reflection_pass = true;
        mesh.reflection_fix_alpha = covering_span->alpha.reflection_fix_alpha;
    }
    if (covering_span != nullptr && covering_span->alpha.has_micro_detail_pass)
    {
        mesh.has_micro_detail_pass = true;
        mesh.micro_detail_add_fix_alpha = covering_span->alpha.micro_detail_add_fix_alpha;
        mesh.micro_detail_sub_fix_alpha = covering_span->alpha.micro_detail_sub_fix_alpha;
    }

    return mesh;
}

[[nodiscard]] asset::DecodeResult<VumVisualGeometryIR> DecodeVumVisualGeometryBatchesInternal(
    const std::span<const std::byte> final_payload, const DecodeLimits requested_limits,
    const std::optional<Float3IR> header_origin,
    const std::span<const MaterialSpan> t_material_spans)
{
    try
    {
        const DecodeLimits limits = TightenToCeilings(requested_limits);
        if (final_payload.size() > limits.maximum_input_bytes)
        {
            return std::unexpected(Error(DecodeErrorCode::LimitExceeded,
                "vum visual geometry input exceeds decoder byte limit"));
        }

        VumVisualGeometryIR out;
        const std::size_t size = final_payload.size();
        std::size_t pos = 0U;
        if (size >= 16U &&
            ReadU32(final_payload, 0U) == kDmaEndTagWord &&
            ReadU32(final_payload, 4U) == 0U &&
            ReadU32(final_payload, 8U) == 0U &&
            ReadU32(final_payload, 12U) == 0U)
        {
            pos = 16U;
        }

        BatchState batch;
        std::uint8_t stmod = 0U;
        std::array<std::uint32_t, 4> strow{};
        std::uint64_t parsed_items = 0U;
        RetainedBudget retained{
            .items = 0U,
            .output_bytes = sizeof(VumVisualGeometryIR),
        };
        if (retained.output_bytes > limits.maximum_output_bytes)
        {
            return std::unexpected(Error(DecodeErrorCode::LimitExceeded,
                "vum visual geometry root exceeds decoder output limit"));
        }

        const auto flush = [&batch, &out, &retained, limits, header_origin,
                            t_material_spans]() -> asset::DecodeResult<void> {
            const auto shape = DescribeBatch(batch);
            if (!shape)
                return std::unexpected(shape.error());
            if (!*shape)
            {
                batch = BatchState{};
                return {};
            }

            const auto projected = ProjectRetainedBudget(retained, **shape, limits);
            if (!projected)
                return std::unexpected(projected.error());
            auto mesh = FlushBatch(batch, **shape, header_origin, t_material_spans);
            if (!mesh)
                return std::unexpected(mesh.error());
            out.meshes.push_back(std::move(*mesh));
            retained = *projected;
            batch = BatchState{};
            return {};
        };

        // Provisional VIF stream walk. Framing commands are consumed where their inline size is
        // fixed; STMOD/STROW register state and UNPACK USN flags are tracked for provisional
        // diagnostic reconstruction. Fill-mode STCYCL and packed V4_5 fail closed before any
        // unsupported payload can desynchronize the walk.
        while (pos <= size && size - pos >= 4U)
        {
            if (ReadU32(final_payload, pos) == kDeferredMsclWord)
            {
                const auto flush_result = flush();
                if (!flush_result)
                    return std::unexpected(flush_result.error());
                pos += 4U;
                continue;
            }

            const std::size_t code_offset = pos;
            const std::uint8_t immediate_low = std::to_integer<std::uint8_t>(final_payload[pos]);
            const std::uint8_t immediate_high =
                std::to_integer<std::uint8_t>(final_payload[pos + 1U]);
            const std::uint8_t num = std::to_integer<std::uint8_t>(final_payload[pos + 2U]);
            const std::uint8_t cmd =
                std::to_integer<std::uint8_t>(final_payload[pos + 3U]) & 0x7FU; // drop interrupt bit
            pos += 4U;

            if (cmd == 0x00U)
                continue; // NOP
            if (cmd == 0x01U)
            {
                const std::uint32_t cycle_length = immediate_low == 0U ? 256U : immediate_low;
                const std::uint32_t write_length = immediate_high == 0U ? 256U : immediate_high;
                if (write_length > cycle_length)
                {
                    return std::unexpected(Error(DecodeErrorCode::UnsupportedVariant,
                        "vum visual geometry does not support fill-mode STCYCL"));
                }
                continue;
            }
            if (cmd == 0x05U)
            {
                stmod = static_cast<std::uint8_t>(immediate_low & 0x03U);
                continue; // STMOD
            }
            if (cmd == 0x02U || cmd == 0x03U || cmd == 0x04U || cmd == 0x06U || cmd == 0x07U)
                continue; // OFFSET/BASE/ITOP/MSKPATH3/MARK -- immediate only
            if (cmd == 0x10U || cmd == 0x11U || cmd == 0x13U || cmd == 0x14U || cmd == 0x15U ||
                cmd == 0x17U)
                continue; // FLUSHE/FLUSH/FLUSHA/MSCAL/MSCALF/MSCNT -- no inline data we consume
            if (cmd == 0x20U)
            {
                if (size - pos < 4U)
                {
                    batch = BatchState{};
                    break;
                }
                pos += 4U; // STMASK: mask word follows
                continue;
            }
            if (cmd == 0x30U || cmd == 0x31U)
            {
                if (size - pos < 16U)
                {
                    batch = BatchState{};
                    break;
                }
                if (cmd == 0x30U)
                {
                    strow[0] = ReadU32(final_payload, pos);
                    strow[1] = ReadU32(final_payload, pos + 4U);
                    strow[2] = ReadU32(final_payload, pos + 8U);
                    strow[3] = ReadU32(final_payload, pos + 12U);
                }
                pos += 16U; // STROW / STCOL: four 32-bit words follow
                continue;
            }
            if (cmd >= 0x60U)
            {
                // UNPACK. cmd = 0b011 m vn vl.
                const std::uint8_t vn = static_cast<std::uint8_t>((cmd >> 2U) & 0x3U);
                const std::uint8_t vl = static_cast<std::uint8_t>(cmd & 0x3U);
                if (vl == 3U)
                {
                    return std::unexpected(Error(DecodeErrorCode::UnsupportedVariant,
                        "vum visual geometry does not support packed V4_5"));
                }
                const std::uint32_t unpack_count = num == 0U ? 256U : num;
                const std::uint32_t components = static_cast<std::uint32_t>(vn) + 1U;
                const std::uint32_t element_bytes = VlBytes(vl);
                const std::uint32_t data_bytes =
                    AlignUp4(unpack_count * components * element_bytes);
                if (data_bytes > size - pos)
                {
                    // Truncated UNPACK: discard the incomplete in-progress batch and retain only
                    // previously completed batches.
                    batch = BatchState{};
                    break;
                }
                const std::size_t data = pos;

                if (vn == 3U && vl == 0U) // V4-32 -> anchors, start of a batch
                {
                    if (batch.has_anchors || !batch.raw_positions.empty() ||
                        !batch.colors.empty() || !batch.uvs.empty() ||
                        batch.skip_empty_sentinel)
                    {
                        const auto flush_result = flush();
                        if (!flush_result)
                            return std::unexpected(flush_result.error());
                    }

                    // Exact uninitialized-AABB sentinel (+FLT_MAX, -FLT_MAX) on vectors 0 and 1:
                    // skip this empty batch while keeping byte synchronization.
                    if (unpack_count >= 2U &&
                        ReadU32(final_payload, data + 0U) == kFloatMaximumBits &&
                        ReadU32(final_payload, data + 4U) == kFloatMaximumBits &&
                        ReadU32(final_payload, data + 8U) == kFloatMaximumBits &&
                        ReadU32(final_payload, data + 16U) == kFloatNegativeMaximumBits &&
                        ReadU32(final_payload, data + 20U) == kFloatNegativeMaximumBits &&
                        ReadU32(final_payload, data + 24U) == kFloatNegativeMaximumBits)
                    {
                        batch = BatchState{};
                        batch.skip_empty_sentinel = true;
                        pos += data_bytes;
                        continue;
                    }

                    std::array<Float3IR, 2> anchors{};
                    std::uint32_t found = 0U;
                    std::uint32_t anchors_in_first_two = 0U;
                    const std::uint32_t anchor_scan_limit =
                        (unpack_count == kHeaderSlotQuadwordCount) ? 2U : unpack_count;
                    for (std::uint32_t vertex = 0U;
                         vertex < anchor_scan_limit && found < 2U; ++vertex)
                    {
                        const std::size_t voff = data + static_cast<std::size_t>(vertex) * 16U;
                        const Float3IR v{.x = ReadF32(final_payload, voff),
                                         .y = ReadF32(final_payload, voff + 4U),
                                         .z = ReadF32(final_payload, voff + 8U)};
                        if (v.x != 0.0F || v.y != 0.0F || v.z != 0.0F)
                        {
                            if (!IsBoundedCoordinate(v.x) || !IsBoundedCoordinate(v.y) ||
                                !IsBoundedCoordinate(v.z))
                            {
                                return std::unexpected(Error(DecodeErrorCode::Malformed,
                                    "vum visual geometry anchor coordinate is not finite and bounded"));
                            }
                            anchors[found++] = v;
                            if (vertex < 2U)
                                ++anchors_in_first_two;
                        }
                    }
                    if (found >= 2U)
                    {
                        batch.anchors = anchors;
                        batch.has_anchors = true;
                        batch.start_offset = code_offset;
                        if (unpack_count == kHeaderSlotQuadwordCount &&
                            anchors_in_first_two == 2U)
                        {
                            for (std::size_t slot_idx = 0U; slot_idx < kHeaderSlotCount; ++slot_idx)
                            {
                                batch.header_strip_slots[slot_idx] = ReadU32(
                                    final_payload, data + kHeaderSlotByteOffset + slot_idx * 4U);
                            }
                            batch.header_vertex_marker =
                                ReadU32(final_payload, data + kHeaderMarkerByteOffset);
                            const std::uint32_t gif_hi =
                                ReadU32(final_payload, data + kHeaderMarkerByteOffset + 4U);
                            batch.gs_fog_enabled = ((gif_hi >> 20U) & 1U) != 0U; // GIFtag bit 52 (PRIM.FGE)
                            batch.gs_abe_enabled = ((gif_hi >> 21U) & 1U) != 0U; // GIFtag bit 53 (PRIM.ABE)
                            batch.has_header_strip_slots = true;
                        }
                        else
                        {
                            batch.has_header_strip_slots = false;
                            batch.gs_fog_enabled = false;
                            batch.gs_abe_enabled = false;
                        }
                    }
                }
                else if (vn == 2U && vl == 1U) // V3-16 -> positions
                {
                    if (!batch.skip_empty_sentinel)
                    {
                        std::uint64_t next_parsed_items = parsed_items;
                        auto item_result = Accumulate(
                            next_parsed_items, unpack_count, limits.maximum_items,
                            "vum visual geometry parsed item count overflows",
                            "vum visual geometry parsed items exceed decoder limit");
                        if (!item_result)
                            return std::unexpected(item_result.error());
                        const auto scratch_result = CheckBatchScratchBudget(
                            unpack_count, batch.colors.size(), batch.uvs.size(), limits);
                        if (!scratch_result)
                            return std::unexpected(scratch_result.error());
                        parsed_items = next_parsed_items;
                        batch.raw_positions = decltype(batch.raw_positions){};
                        batch.raw_positions.reserve(unpack_count);
                        for (std::uint32_t vertex = 0U; vertex < unpack_count; ++vertex)
                        {
                            const std::size_t voff = data + static_cast<std::size_t>(vertex) * 6U;
                            batch.raw_positions.push_back(std::array<std::int16_t, 3>{
                                ReadS16(final_payload, voff), ReadS16(final_payload, voff + 2U),
                                ReadS16(final_payload, voff + 4U)});
                        }
                        const bool is_unsigned = (immediate_high & 0x40U) != 0U;
                        batch.use_unsigned_positions = is_unsigned;
                        batch.positions_strow_add =
                            is_unsigned && stmod == 1U &&
                            strow[0] == kPositionStrowAddBits &&
                            strow[1] == kPositionStrowAddBits &&
                            strow[2] == kPositionStrowAddBits;
                    }
                }
                else if (vn == 2U && vl == 2U) // V3-8 -> colors
                {
                    if (!batch.skip_empty_sentinel)
                    {
                        const bool is_ps2_gs_color_block =
                            (stmod == 0U && strow[3] == kPs2GsColorAlphaRowWord);
                        if (batch.colors.empty() ||
                            (!batch.colors_ps2_gs_scale && is_ps2_gs_color_block))
                        {
                            std::uint64_t next_parsed_items = parsed_items;
                            auto item_result = Accumulate(
                                next_parsed_items, unpack_count, limits.maximum_items,
                                "vum visual geometry parsed item count overflows",
                                "vum visual geometry parsed items exceed decoder limit");
                            if (!item_result)
                                return std::unexpected(item_result.error());
                            const auto scratch_result = CheckBatchScratchBudget(
                                batch.raw_positions.size(), unpack_count, batch.uvs.size(), limits);
                            if (!scratch_result)
                                return std::unexpected(scratch_result.error());
                            parsed_items = next_parsed_items;
                            batch.colors = decltype(batch.colors){};
                            batch.colors.reserve(unpack_count);
                            for (std::uint32_t vertex = 0U; vertex < unpack_count; ++vertex)
                            {
                                const std::size_t voff =
                                    data + static_cast<std::size_t>(vertex) * 3U;
                                batch.colors.push_back(std::array<std::uint8_t, 3>{
                                    std::to_integer<std::uint8_t>(final_payload[voff]),
                                    std::to_integer<std::uint8_t>(final_payload[voff + 1U]),
                                    std::to_integer<std::uint8_t>(final_payload[voff + 2U])});
                            }
                            batch.colors_ps2_gs_scale = is_ps2_gs_color_block;
                        }
                    }
                }
                else if (vn == 1U && vl == 1U) // V2-16 -> UVs
                {
                    if (!batch.skip_empty_sentinel)
                    {
                        std::uint64_t next_parsed_items = parsed_items;
                        auto item_result = Accumulate(
                            next_parsed_items, unpack_count, limits.maximum_items,
                            "vum visual geometry parsed item count overflows",
                            "vum visual geometry parsed items exceed decoder limit");
                        if (!item_result)
                            return std::unexpected(item_result.error());
                        const auto scratch_result = CheckBatchScratchBudget(
                            batch.raw_positions.size(), batch.colors.size(), unpack_count, limits);
                        if (!scratch_result)
                            return std::unexpected(scratch_result.error());
                        parsed_items = next_parsed_items;
                        batch.uvs = decltype(batch.uvs){};
                        batch.uvs.reserve(unpack_count);
                        for (std::uint32_t vertex = 0U; vertex < unpack_count; ++vertex)
                        {
                            const std::size_t voff = data + static_cast<std::size_t>(vertex) * 4U;
                            batch.uvs.push_back(std::array<std::int16_t, 2>{
                                ReadS16(final_payload, voff), ReadS16(final_payload, voff + 2U)});
                        }
                        batch.use_unsigned_uvs =
                            (immediate_high & 0x40U) != 0U && stmod == 1U &&
                            strow[0] == kUvStrowAddBits && strow[1] == kUvStrowAddBits;
                    }
                }
                // Other UNPACK shapes are skipped by data size (walk stays synced).
                pos += data_bytes;
                continue;
            }
            // Unknown or undefined VIF command: discard any partial batch and stop, keeping
            // previously flushed coherent batches.
            batch = BatchState{};
            break;
        }
        const auto flush_result = flush();
        if (!flush_result)
            return std::unexpected(flush_result.error());
        return out;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(DecodeError{
            .code = DecodeErrorCode::LimitExceeded,
            .byte_offset = std::nullopt,
            .message = {},
        });
    }
    catch (const std::length_error&)
    {
        return std::unexpected(DecodeError{
            .code = DecodeErrorCode::Overflow,
            .byte_offset = std::nullopt,
            .message = {},
        });
    }
}
} // namespace

asset::DecodeResult<VumVisualGeometryIR> DecodeVumVisualGeometryBatches(
    const std::span<const std::byte> final_payload, const DecodeLimits requested_limits)
{
    return DecodeVumVisualGeometryBatchesInternal(
        final_payload, requested_limits, std::nullopt, {});
}

asset::DecodeResult<VumVisualGeometryIR> DecodeVumVisualGeometry(
    const std::span<const std::byte> vum_bytes, const DecodeLimits requested_limits)
{
    try
    {
        const DecodeLimits limits = TightenToCeilings(requested_limits);
        const auto layout = detail::ValidateVumPayloadLayout(vum_bytes, limits);
        if (!layout)
        {
            DecodeError err = layout.error();
            err.byte_offset = std::nullopt;
            return std::unexpected(std::move(err));
        }
        if (layout->final_payload_begin > layout->primary_end ||
            layout->primary_end > vum_bytes.size())
            return std::unexpected(Error("vum final payload region is out of range"));

        std::optional<Float3IR> header_origin;
        {
            const Float3IR candidate{
                .x = ReadF32(vum_bytes, 32U),
                .y = ReadF32(vum_bytes, 36U),
                .z = ReadF32(vum_bytes, 40U),
            };
            const float w = ReadF32(vum_bytes, 44U);
            if (std::isfinite(candidate.x) && std::isfinite(candidate.y) &&
                std::isfinite(candidate.z) && w == 1.0F)
            {
                header_origin = candidate;
            }
        }

        std::vector<MaterialSpan> t_material_spans;
        std::uint64_t resident_t_scratch_bytes = 0U;
        if (layout->pair_count > 0U && layout->target_count > 0U &&
            layout->target_block_start_index <= layout->metadata_record_count &&
            layout->target_count <=
                layout->metadata_record_count - layout->target_block_start_index)
        {
            std::uint64_t q_bytes = 0U;
            std::uint64_t t_bytes = 0U;
            std::uint64_t meta_scratch = 0U;
            if (!Multiply(layout->pair_count, sizeof(QRecordSpan), q_bytes) ||
                !Multiply(layout->target_count, sizeof(MaterialSpan), t_bytes) ||
                !Add(q_bytes, t_bytes, meta_scratch))
            {
                return std::unexpected(Error(DecodeErrorCode::Overflow,
                    "vum visual geometry metadata scratch size overflows"));
            }
            if (meta_scratch > limits.maximum_scratch_bytes)
            {
                return std::unexpected(Error(DecodeErrorCode::LimitExceeded,
                    "vum visual geometry metadata span table exceeds decoder scratch limit"));
            }
            resident_t_scratch_bytes = t_bytes;

            std::vector<QRecordSpan> q_records;
            q_records.reserve(layout->pair_count);
            const std::uint64_t t_start = layout->target_block_start_index;
            const std::uint64_t t_end = t_start + layout->target_count;
            std::uint64_t non_t_ordinal = 0U;
            for (std::uint64_t index = 0U; index < layout->metadata_record_count; ++index)
            {
                if (index >= t_start && index < t_end)
                    continue;
                if ((non_t_ordinal & 1U) == 0U)
                {
                    const std::uint32_t record_offset = static_cast<std::uint32_t>(
                        layout->materials_end + index * detail::kVumMetadataRecordBytes);
                    const std::uint32_t middle_begin = ReadU32(vum_bytes, record_offset + 4U);
                    q_records.push_back(QRecordSpan{
                        .record_offset = record_offset,
                        .middle_begin = middle_begin,
                        .final_rel = 0U,
                        .has_final_rel = false,
                    });
                }
                ++non_t_ordinal;
            }

            for (std::size_t pair = 0U; pair < q_records.size(); ++pair)
            {
                const std::uint32_t mid_begin = q_records[pair].middle_begin;
                const std::uint32_t mid_end = (pair + 1U < q_records.size())
                    ? q_records[pair + 1U].middle_begin
                    : layout->final_payload_begin;
                if (mid_end <= mid_begin)
                    continue;
                q_records[pair].alpha =
                    ScanMiddlePayloadAlphaBlendHint(vum_bytes, mid_begin, mid_end);
                const std::uint32_t middle_span_bytes = mid_end - mid_begin;
                const bool grouped = (middle_span_bytes != 16U);
                const std::uint32_t first_ref_offset = grouped ? 0x74U : 4U;
                if (first_ref_offset + 4U > middle_span_bytes ||
                    static_cast<std::uint64_t>(mid_begin) + first_ref_offset + 4U >
                        vum_bytes.size())
                {
                    continue;
                }
                const std::uint32_t first_reference = ReadU32(
                    vum_bytes, static_cast<std::size_t>(mid_begin) + first_ref_offset);
                if (first_reference >= layout->final_payload_begin &&
                    first_reference < layout->primary_end)
                {
                    q_records[pair].final_rel = first_reference - layout->final_payload_begin;
                    q_records[pair].has_final_rel = true;
                }
            }

            t_material_spans.reserve(layout->target_count);
            for (std::uint64_t index = t_start; index < t_end; ++index)
            {
                const std::uint32_t ro = static_cast<std::uint32_t>(
                    layout->materials_end + index * detail::kVumMetadataRecordBytes);
                const std::uint32_t target_q_off = ReadU32(vum_bytes, ro + 8U);
                const std::uint32_t mat_idx = ReadU32(vum_bytes, ro + 12U);
                const auto it = std::lower_bound(
                    q_records.begin(), q_records.end(), target_q_off,
                    [](const QRecordSpan& q, const std::uint32_t offset) noexcept {
                        return q.record_offset < offset;
                    });
                if (it != q_records.end() && it->record_offset == target_q_off &&
                    it->has_final_rel)
                {
                    if (t_material_spans.empty() ||
                        it->final_rel > t_material_spans.back().final_rel)
                    {
                        t_material_spans.push_back(MaterialSpan{
                            .final_rel = it->final_rel,
                            .material_index = (mat_idx < layout->material_count)
                                                  ? std::optional<std::uint32_t>{mat_idx}
                                                  : std::nullopt,
                            .alpha = it->alpha,
                        });
                    }
                }
            }
        }

        DecodeLimits batch_limits = limits;
        batch_limits.maximum_scratch_bytes =
            resident_t_scratch_bytes >= batch_limits.maximum_scratch_bytes
                ? 0U
                : (batch_limits.maximum_scratch_bytes - resident_t_scratch_bytes);

        const std::span<const std::byte> final_payload = vum_bytes.subspan(
            layout->final_payload_begin,
            static_cast<std::size_t>(layout->primary_end - layout->final_payload_begin));
        return DecodeVumVisualGeometryBatchesInternal(
            final_payload, batch_limits, header_origin, t_material_spans);
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(DecodeError{
            .code = DecodeErrorCode::LimitExceeded,
            .byte_offset = std::nullopt,
            .message = {},
        });
    }
    catch (const std::length_error&)
    {
        return std::unexpected(DecodeError{
            .code = DecodeErrorCode::Overflow,
            .byte_offset = std::nullopt,
            .message = {},
        });
    }
}
} // namespace omega::retail
