#include "omega/retail/vum_visual_geometry_decoder.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <string_view>
#include <vector>

namespace
{
int failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

template <typename Value>
void CheckError(const omega::asset::DecodeResult<Value>& result,
                const omega::asset::DecodeErrorCode expected_code,
                const std::string_view message)
{
    Check(!result.has_value(), message);
    if (!result)
    {
        Check(result.error().code == expected_code, "decoder failure uses the expected category");
        Check(!result.error().byte_offset.has_value(),
              "decoder failure does not disclose a source offset");
    }
}

template <typename Value>
void CheckLimitError(const omega::asset::DecodeResult<Value>& result,
                     const std::string_view message)
{
    CheckError(result, omega::asset::DecodeErrorCode::LimitExceeded, message);
}

[[nodiscard]] bool Near(const float a, const float b, const float tol = 0.02F)
{
    return std::fabs(a - b) <= tol;
}

void AppendU8(std::vector<std::byte>& bytes, const std::uint8_t value)
{
    bytes.push_back(static_cast<std::byte>(value));
}

void AppendS16(std::vector<std::byte>& bytes, const std::int16_t value)
{
    const auto raw = static_cast<std::uint16_t>(value);
    bytes.push_back(static_cast<std::byte>(raw & 0xFFU));
    bytes.push_back(static_cast<std::byte>((raw >> 8U) & 0xFFU));
}

void AppendU32(std::vector<std::byte>& bytes, const std::uint32_t value)
{
    for (unsigned shift = 0U; shift < 32U; shift += 8U)
        bytes.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
}

void AppendF32(std::vector<std::byte>& bytes, const float value)
{
    AppendU32(bytes, std::bit_cast<std::uint32_t>(value));
}

// Padding in a synthetic fixture keeps the following code word 32-bit aligned, as in a packet stream.
void Pad4(std::vector<std::byte>& bytes)
{
    while ((bytes.size() % 4U) != 0U)
        bytes.push_back(std::byte{0});
}

// A VIF code word: [imm_lo, imm_hi, num, cmd].
void AppendVifCodeWithImmediate(std::vector<std::byte>& bytes, const std::uint8_t cmd,
                                const std::uint8_t num, const std::uint16_t immediate)
{
    AppendU8(bytes, static_cast<std::uint8_t>(immediate & 0xFFU));
    AppendU8(bytes, static_cast<std::uint8_t>(immediate >> 8U));
    AppendU8(bytes, num);
    AppendU8(bytes, cmd);
}

void AppendVifCode(std::vector<std::byte>& bytes, const std::uint8_t cmd,
                   const std::uint8_t num)
{
    AppendVifCodeWithImmediate(bytes, cmd, num, 0U);
}

// Emit one geometry batch as this decoder's provisional hypothesis expects, exercising the framing
// codes the decoder must skip to stay byte-synced (STMOD/STMASK/STROW between anchors/positions).
void AppendBatch(std::vector<std::byte>& bytes,
                 const float ax, const float ay, const float az, const float bx,
                 const float by, const float bz, const std::uint16_t count,
                 const bool with_framing)
{
    // V4-32 anchors (cmd 0x6C = vn=3, vl=0), num=2.
    AppendVifCode(bytes, 0x6CU, 2U);
    AppendF32(bytes, ax);
    AppendF32(bytes, ay);
    AppendF32(bytes, az);
    AppendF32(bytes, 1.0F);
    AppendF32(bytes, bx);
    AppendF32(bytes, by);
    AppendF32(bytes, bz);
    AppendF32(bytes, 1.0F);

    if (with_framing)
    {
        AppendVifCode(bytes, 0x05U, 1U);           // STMOD (immediate only)
        AppendVifCode(bytes, 0x20U, 0U);           // STMASK ...
        AppendU32(bytes, 0x40404040U);             // ... mask word
        AppendVifCode(bytes, 0x30U, 0U);           // STROW ...
        AppendU32(bytes, 0U);
        AppendU32(bytes, 0U);
        AppendU32(bytes, 0U);
        AppendU32(bytes, 0U);
    }

    // V3-16 positions (cmd 0x69 = vn=2, vl=1). Spread across the box corners.
    const auto encoded_count = static_cast<std::uint8_t>(count == 256U ? 0U : count);
    AppendVifCode(bytes, 0x69U, encoded_count);
    for (std::uint16_t index = 0U; index < count; ++index)
    {
        // vertex 0 -> box center; 1 -> +box; 2 -> -box; others between.
        std::int16_t s = 0;
        if (index == 1U)
            s = 32767;
        else if (index == 2U)
            s = -32768;
        else if (index == 3U)
            s = 16384;
        AppendS16(bytes, s);
        AppendS16(bytes, s);
        AppendS16(bytes, s);
    }
    Pad4(bytes);

    // V3-8 colors (cmd 0x6A = vn=2, vl=2).
    AppendVifCode(bytes, 0x6AU, encoded_count);
    for (std::uint16_t index = 0U; index < count; ++index)
    {
        AppendU8(bytes, 255U);
        AppendU8(bytes, 128U);
        AppendU8(bytes, 0U);
    }
    Pad4(bytes);

    // V2-16 UVs (cmd 0x65 = vn=1, vl=1).
    AppendVifCode(bytes, 0x65U, encoded_count);
    for (std::uint16_t index = 0U; index < count; ++index)
    {
        AppendS16(bytes, static_cast<std::int16_t>(index == 0U ? 4096 : 2994));
        AppendS16(bytes, static_cast<std::int16_t>(index == 0U ? 2048 : 3837));
    }
}

void AppendU16(std::vector<std::byte>& bytes, const std::uint16_t value)
{
    bytes.push_back(static_cast<std::byte>(value & 0xFFU));
    bytes.push_back(static_cast<std::byte>((value >> 8U) & 0xFFU));
}

void WriteU32At(std::vector<std::byte>& bytes, const std::size_t offset, const std::uint32_t value)
{
    for (unsigned shift = 0U; shift < 32U; shift += 8U)
        bytes[offset + shift / 8U] = static_cast<std::byte>((value >> shift) & 0xFFU);
}

void WriteF32At(std::vector<std::byte>& bytes, const std::size_t offset, const float value)
{
    WriteU32At(bytes, offset, std::bit_cast<std::uint32_t>(value));
}

void WriteTextAt(std::vector<std::byte>& bytes, const std::size_t offset,
                 const std::string_view text)
{
    for (std::size_t index = 0U; index < text.size(); ++index)
        bytes[offset + index] = static_cast<std::byte>(static_cast<unsigned char>(text[index]));
}

void Pad16(std::vector<std::byte>& bytes)
{
    while ((bytes.size() % 16U) != 0U)
        bytes.push_back(std::byte{0});
}

// Build a valid full synthetic VUM container with 3 materials, 2 T records targeting 2 Q/P pairs
// (pair 0 compact 16B middle span covering [16, span1_rel), pair 1 grouped 256B middle span
// covering [span1_rel, primary_end - final_payload_begin)), optional header origin at [32..48),
// and the supplied final_payload (which must start with a 16B prefix and be 16B-aligned).
std::vector<std::byte> BuildSyntheticTwoSpanVum(
    std::vector<std::byte> final_payload, const std::uint32_t span1_rel,
    const std::uint32_t mat_idx_0, const std::uint32_t mat_idx_1,
    const std::optional<std::array<float, 4>> header_origin_xyzw)
{
    Pad16(final_payload);
    constexpr std::uint32_t kNamesEnd = 148U;
    constexpr std::uint32_t kMaterialCount = 3U;
    constexpr std::uint32_t kMaterialsEnd = kNamesEnd + kMaterialCount * 92U; // 424
    constexpr std::uint32_t kMetadataT0 = kMaterialsEnd;                      // 424
    constexpr std::uint32_t kMetadataT1 = kMaterialsEnd + 16U;                // 440
    constexpr std::uint32_t kMetadataQ0 = kMaterialsEnd + 32U;                // 456
    constexpr std::uint32_t kMetadataP0 = kMaterialsEnd + 48U;                // 472
    constexpr std::uint32_t kMetadataQ1 = kMaterialsEnd + 64U;                // 488
    constexpr std::uint32_t kMetadataP1 = kMaterialsEnd + 80U;                // 504
    constexpr std::uint32_t kMiddlePayloadBegin = 528U; // 8-byte zero alignment suffix after 520
    constexpr std::uint32_t kQ0Mid = kMiddlePayloadBegin;
    constexpr std::uint32_t kQ1Mid = kMiddlePayloadBegin + 16U;               // 544 (grouped 256B)
    constexpr std::uint32_t kFinalPayloadBegin = kQ1Mid + 256U;               // 800
    const std::uint32_t primary_end =
        kFinalPayloadBegin + static_cast<std::uint32_t>(final_payload.size());

    std::vector<std::byte> vum(primary_end, std::byte{0});
    WriteTextAt(vum, 0U, "VUMS");
    WriteU32At(vum, 4U, 2U);
    WriteU32At(vum, 12U, 5U); // paired_count_word = 2 * 2 + 1
    WriteU32At(vum, 16U, 2U); // target_count = 2
    WriteU32At(vum, 20U, 3U); // name_count = 3
    WriteU32At(vum, 24U, kMaterialCount);
    WriteU32At(vum, 28U, 1U);
    if (header_origin_xyzw.has_value())
    {
        WriteF32At(vum, 32U, (*header_origin_xyzw)[0]);
        WriteF32At(vum, 36U, (*header_origin_xyzw)[1]);
        WriteF32At(vum, 40U, (*header_origin_xyzw)[2]);
        WriteF32At(vum, 44U, (*header_origin_xyzw)[3]);
    }
    WriteU32At(vum, 80U, kNamesEnd);
    WriteU32At(vum, 84U, kMaterialsEnd);
    WriteU32At(vum, 88U, primary_end);
    WriteU32At(vum, 92U, kMiddlePayloadBegin);
    WriteU32At(vum, 96U, kFinalPayloadBegin);

    WriteTextAt(vum, 112U, "MAT0.TDX");
    WriteTextAt(vum, 121U, "MAT1.TDX");
    WriteTextAt(vum, 130U, "MAT2.TDX");
    for (std::uint32_t m = 0U; m < kMaterialCount; ++m)
        WriteTextAt(vum, kNamesEnd + m * 92U, "MTRL");

    // T records target Q0 and Q1 with caller-chosen material indices.
    WriteU32At(vum, kMetadataT0 + 8U, kMetadataQ0);
    WriteU32At(vum, kMetadataT0 + 12U, mat_idx_0);
    WriteU32At(vum, kMetadataT1 + 8U, kMetadataQ1);
    WriteU32At(vum, kMetadataT1 + 12U, mat_idx_1);

    // Pair 0 (compact 16B middle span): first_ref at kQ0Mid + 4U == kFinalPayloadBegin + 16U.
    WriteU32At(vum, kMetadataQ0 + 4U, kQ0Mid);
    WriteU32At(vum, kQ0Mid + 4U, kFinalPayloadBegin + 16U);
    WriteU32At(vum, kMetadataQ0 + 12U, kFinalPayloadBegin + 20U);
    WriteU32At(vum, kMetadataP0 + 0U, kFinalPayloadBegin + 24U);
    WriteU32At(vum, kMetadataP0 + 8U, kFinalPayloadBegin + 28U);
    WriteU32At(vum, kMetadataP0 + 12U, kFinalPayloadBegin + 32U);

    // Pair 1 (grouped 256B middle span): first_ref at kQ1Mid + 0x74U == kFinalPayloadBegin + span1_rel.
    WriteU32At(vum, kMetadataQ1 + 4U, kQ1Mid);
    WriteU32At(vum, kQ1Mid + 0x74U, kFinalPayloadBegin + span1_rel);
    WriteU32At(vum, kMetadataQ1 + 12U, kFinalPayloadBegin + span1_rel + 4U);
    WriteU32At(vum, kMetadataP1 + 0U, kFinalPayloadBegin + span1_rel + 8U);
    WriteU32At(vum, kQ1Mid + 0xF4U, kFinalPayloadBegin + span1_rel + 16U);
    WriteU32At(vum, kMetadataP1 + 8U, primary_end - 8U);
    WriteU32At(vum, kMetadataP1 + 12U, primary_end - 4U);

    std::copy(final_payload.begin(), final_payload.end(),
              vum.begin() + static_cast<std::ptrdiff_t>(kFinalPayloadBegin));
    return vum;
}

[[nodiscard]] constexpr std::uint64_t TriangleIndexCount(const std::uint64_t vertex_count)
{
    return vertex_count >= 3U ? (vertex_count - 2U) * 3U : 0U;
}

[[nodiscard]] constexpr std::uint64_t RetainedItemsForBatch(
    const std::uint64_t vertex_count)
{
    return 1U + vertex_count * 3U + TriangleIndexCount(vertex_count);
}

[[nodiscard]] constexpr std::uint64_t RetainedBytesForBatch(
    const std::uint64_t vertex_count)
{
    return sizeof(omega::retail::VumVisualMeshIR) +
           vertex_count * sizeof(omega::asset::Float3IR) +
           vertex_count * sizeof(std::array<float, 2>) +
           vertex_count * sizeof(omega::asset::Float3IR) +
           TriangleIndexCount(vertex_count) * sizeof(std::uint32_t);
}

[[nodiscard]] constexpr std::uint64_t ScratchBytesForBatch(
    const std::uint64_t vertex_count)
{
    return vertex_count * sizeof(std::array<std::int16_t, 3>) +
           vertex_count * sizeof(std::array<std::uint8_t, 3>) +
           vertex_count * sizeof(std::array<std::int16_t, 2>);
}

[[nodiscard]] std::vector<std::byte> BuildUsn1StripSlotBatch(
    const std::uint16_t vertex_count, const std::array<std::uint32_t, 12>& slots,
    const std::uint32_t marker, const bool use_unsigned_positions = true)
{
    std::vector<std::byte> stream;
    // 6-quadword V4-32 header: two anchor quadwords, 12 topology slot words, 1 marker word,
    // and 3 trailing zero words.
    AppendVifCode(stream, 0x6CU, 6U);
    AppendF32(stream, 10.0F);
    AppendF32(stream, 20.0F);
    AppendF32(stream, 30.0F);
    AppendF32(stream, 1.0F);
    AppendF32(stream, 20.0F);
    AppendF32(stream, 30.0F);
    AppendF32(stream, 40.0F);
    AppendF32(stream, 1.0F);
    for (const std::uint32_t slot : slots)
        AppendU32(stream, slot);
    AppendU32(stream, marker);
    AppendU32(stream, 0U);
    AppendU32(stream, 0U);
    AppendU32(stream, 0U);

    const auto encoded_count = static_cast<std::uint8_t>(vertex_count == 256U ? 0U : vertex_count);
    const std::uint16_t pos_imm = use_unsigned_positions ? 0x4000U : 0U;
    AppendVifCodeWithImmediate(stream, 0x69U, encoded_count, pos_imm);
    for (std::uint16_t index = 0U; index < vertex_count; ++index)
    {
        if (use_unsigned_positions)
        {
            AppendU16(stream,
                      static_cast<std::uint16_t>(40000U + static_cast<std::uint32_t>(index) * 256U));
            AppendU16(stream, static_cast<std::uint16_t>(
                                  40000U + (static_cast<std::uint32_t>(index) % 3U) * 256U));
            AppendU16(stream, static_cast<std::uint16_t>(
                                  40000U + (static_cast<std::uint32_t>(index) / 3U) * 256U));
        }
        else
        {
            AppendS16(stream, static_cast<std::int16_t>(static_cast<std::uint32_t>(index) * 500U));
            AppendS16(
                stream,
                static_cast<std::int16_t>((static_cast<std::uint32_t>(index) % 3U) * 500U));
            AppendS16(
                stream,
                static_cast<std::int16_t>((static_cast<std::uint32_t>(index) / 3U) * 500U));
        }
    }
    Pad4(stream);

    AppendVifCode(stream, 0x6AU, encoded_count);
    for (std::uint16_t index = 0U; index < vertex_count; ++index)
    {
        AppendU8(stream, 200U);
        AppendU8(stream, 100U);
        AppendU8(stream, 50U);
    }
    Pad4(stream);

    AppendVifCode(stream, 0x65U, encoded_count);
    for (std::uint16_t index = 0U; index < vertex_count; ++index)
    {
        AppendS16(stream, 1024);
        AppendS16(stream, 2048);
    }
    return stream;
}

[[nodiscard]] std::vector<std::uint32_t> ExpectedSingleStripIndices(
    const std::uint32_t vertex_count)
{
    std::vector<std::uint32_t> indices;
    if (vertex_count < 3U)
        return indices;
    indices.reserve((static_cast<std::size_t>(vertex_count) - 2U) * 3U);
    for (std::uint32_t index = 0U; index + 2U < vertex_count; ++index)
    {
        if ((index & 1U) == 0U)
        {
            indices.push_back(index);
            indices.push_back(index + 1U);
            indices.push_back(index + 2U);
        }
        else
        {
            indices.push_back(index + 1U);
            indices.push_back(index);
            indices.push_back(index + 2U);
        }
    }
    return indices;
}

void TestHeaderStripBreakSubStripDecoding()
{
    // (a) Two detached 4-vertex quads (n=8, slot 14 -> start 4, marker 0x8008).
    {
        const std::array<std::uint32_t, 12> slots{14U, 2U, 2U, 2U, 2U, 2U,
                                                  2U,  2U, 2U, 2U, 2U, 2U};
        const auto stream = BuildUsn1StripSlotBatch(8U, slots, 0x8008U);
        const auto decoded = omega::retail::DecodeVumVisualGeometryBatches(stream);
        Check(decoded.has_value() && decoded->meshes.size() == 1U,
              "6-quadword USN=1 batch with two detached quads decodes one mesh");
        if (decoded && decoded->meshes.size() == 1U)
        {
            const auto& indices = decoded->meshes[0].triangle_indices;
            const std::vector<std::uint32_t> expected{
                0U, 1U, 2U, 2U, 1U, 3U, 4U, 5U, 6U, 6U, 5U, 7U};
            Check(indices == expected,
                  "two detached 4-vertex quads emit 4 triangles with local strip parity");
            bool crosses_boundary = false;
            for (std::size_t base = 0U; base + 2U < indices.size(); base += 3U)
            {
                const bool has_low =
                    indices[base] < 4U || indices[base + 1U] < 4U || indices[base + 2U] < 4U;
                const bool has_high =
                    indices[base] >= 4U || indices[base + 1U] >= 4U || indices[base + 2U] >= 4U;
                if (has_low && has_high)
                    crosses_boundary = true;
            }
            Check(!crosses_boundary,
                  "sub-strip split emits zero triangles mixing vertices from [0..3] and [4..7]");
        }
    }

    // (b) Three sub-strips with odd start index (n=11, slots {11, 26, 2, ...} -> starts 3 and 8).
    {
        const std::array<std::uint32_t, 12> slots{11U, 26U, 2U, 2U, 2U, 2U,
                                                  2U,  2U,  2U, 2U, 2U, 2U};
        const auto stream = BuildUsn1StripSlotBatch(11U, slots, 0x800BU);
        const auto decoded = omega::retail::DecodeVumVisualGeometryBatches(stream);
        Check(decoded.has_value() && decoded->meshes.size() == 1U,
              "three sub-strips with odd start index decode one mesh");
        if (decoded && decoded->meshes.size() == 1U)
        {
            const std::vector<std::uint32_t> expected{
                0U, 1U, 2U,             // [0..2] (1 tri)
                3U, 4U, 5U,             // [3..7] local 0 (even parity)
                5U, 4U, 6U,             // [3..7] local 1 (odd parity)
                5U, 6U, 7U,             // [3..7] local 2 (even parity)
                8U, 9U, 10U};           // [8..10] (1 tri)
            Check(decoded->meshes[0].triangle_indices == expected,
                  "three sub-strips reset local strip parity cleanly at odd start index 3");
        }
    }

    // (c) All-sentinel 6-quadword header (slots = {2, ..., 2}, marker = 0x8006) -> single strip.
    {
        const std::array<std::uint32_t, 12> slots{2U, 2U, 2U, 2U, 2U, 2U,
                                                  2U, 2U, 2U, 2U, 2U, 2U};
        const auto stream = BuildUsn1StripSlotBatch(6U, slots, 0x8006U);
        const auto decoded = omega::retail::DecodeVumVisualGeometryBatches(stream);
        Check(decoded.has_value() && decoded->meshes.size() == 1U &&
                  decoded->meshes[0].triangle_indices == ExpectedSingleStripIndices(6U),
              "all-sentinel 6-quadword header decodes as single 6-vertex strip (4 triangles)");
    }

    // (d) Fail-closed fallback cases: every malformed slot/marker variant falls back safely to a
    // single strip without crashing or out-of-bounds indexing.
    {
        struct FallbackCase
        {
            std::uint16_t vertex_count;
            std::array<std::uint32_t, 12> slots;
            std::uint32_t marker;
            bool use_unsigned;
            std::string_view label;
        };
        const std::array<FallbackCase, 11> cases{{
            {8U, {14U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U}, 0x8007U, true,
             "mismatched marker word falls back to single strip"},
            {8U, {15U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U}, 0x8008U, true,
             "slot not congruent to 2 mod 3 falls back to single strip"},
            {8U, {0U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U}, 0x8008U, true,
             "slot below sentinel falls back to single strip"},
            {11U, {14U, 2U, 26U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U}, 0x800BU, true,
             "non-sentinel slot after sentinel falls back to single strip"},
            {40U, {11U, 20U, 29U, 38U, 47U, 56U, 65U, 74U, 83U, 92U, 101U, 110U}, 0x8028U, true,
             "non-sentinel terminal slot 11 falls back to single strip"},
            {8U, {8U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U}, 0x8008U, true,
             "leading sub-strip shorter than 3 vertices (start=2) falls back to single strip"},
            {8U, {11U, 17U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U}, 0x8008U, true,
             "middle sub-strip shorter than 3 vertices (gap=2) falls back to single strip"},
            {8U, {20U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U}, 0x8008U, true,
             "trailing sub-strip shorter than 3 vertices (start=6, n=8) falls back to single strip"},
            {12U, {26U, 14U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U}, 0x800CU, true,
             "non-monotonic slots fall back to single strip"},
            {8U, {300U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U}, 0x8008U, true,
             "out-of-range slot 300 falls back to single strip"},
            {8U, {14U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U}, 0x8008U, false,
             "USN=0 batch with 6-quadword header falls back to single strip"},
        }};
        for (const auto& tc : cases)
        {
            const auto stream =
                BuildUsn1StripSlotBatch(tc.vertex_count, tc.slots, tc.marker, tc.use_unsigned);
            const auto decoded = omega::retail::DecodeVumVisualGeometryBatches(stream);
            Check(decoded.has_value() && decoded->meshes.size() == 1U &&
                      decoded->meshes[0].triangle_indices ==
                          ExpectedSingleStripIndices(tc.vertex_count),
                  tc.label);
        }

        // Also verify an out-of-range slot congruent to 2 mod 3 (302 -> start=100 >= n=8).
        const std::array<std::uint32_t, 12> oob_mod2{302U, 2U, 2U, 2U, 2U, 2U,
                                                     2U,   2U, 2U, 2U, 2U, 2U};
        const auto oob_stream = BuildUsn1StripSlotBatch(8U, oob_mod2, 0x8008U);
        const auto oob_decoded = omega::retail::DecodeVumVisualGeometryBatches(oob_stream);
        Check(oob_decoded.has_value() && oob_decoded->meshes.size() == 1U &&
                  oob_decoded->meshes[0].triangle_indices == ExpectedSingleStripIndices(8U),
              "out-of-range slot 302 (2 mod 3) falls back to single strip");
    }

    // (e) Exact DecodeLimits budget check with sub-strip splitting: DescribeBatch /
    // ProjectRetainedBudget matches emitted triangle_indices.size() to the exact item/byte boundary.
    {
        constexpr std::uint64_t kVertexCount = 8U;
        constexpr std::uint64_t kSplitTriangleIndices = 12U; // 4 split triangles vs 6 unsplit
        constexpr std::uint64_t kRetainedItems =
            1U + kVertexCount * 3U + kSplitTriangleIndices;
        constexpr std::uint64_t kRetainedBytes =
            sizeof(omega::retail::VumVisualGeometryIR) +
            sizeof(omega::retail::VumVisualMeshIR) +
            kVertexCount * sizeof(omega::asset::Float3IR) +
            kVertexCount * sizeof(std::array<float, 2>) +
            kVertexCount * sizeof(omega::asset::Float3IR) +
            kSplitTriangleIndices * sizeof(std::uint32_t);

        const std::array<std::uint32_t, 12> slots{14U, 2U, 2U, 2U, 2U, 2U,
                                                  2U,  2U, 2U, 2U, 2U, 2U};
        const auto stream =
            BuildUsn1StripSlotBatch(static_cast<std::uint16_t>(kVertexCount), slots, 0x8008U);

        auto limits = omega::asset::DecodeLimits{};
        limits.maximum_input_bytes = stream.size();
        limits.maximum_items = kRetainedItems;
        limits.maximum_output_bytes = kRetainedBytes;
        limits.maximum_scratch_bytes = ScratchBytesForBatch(kVertexCount);

        const auto exact = omega::retail::DecodeVumVisualGeometryBatches(stream, limits);
        Check(exact.has_value() && exact->meshes.size() == 1U &&
                  exact->meshes[0].triangle_indices.size() == kSplitTriangleIndices,
              "sub-strip split batch accepts exact item and output byte budgets");

        auto below_items = limits;
        below_items.maximum_items -= 1U;
        CheckLimitError(omega::retail::DecodeVumVisualGeometryBatches(stream, below_items),
                        "sub-strip split batch rejects one item below exact budget");

        auto below_bytes = limits;
        below_bytes.maximum_output_bytes -= 1U;
        CheckLimitError(omega::retail::DecodeVumVisualGeometryBatches(stream, below_bytes),
                        "sub-strip split batch rejects one byte below exact output budget");
    }

    // (f) uvs.size() < raw_positions.size() with 6-quadword strip-break headers:
    // marker matching raw_positions.size() (10) != effective vertex_count (7) fails closed to
    // single strip, whereas marker matching effective vertex_count (7) splits safely within 0..6.
    {
        auto build_truncated_uv_batch = [](const std::uint32_t marker) {
            std::vector<std::byte> stream;
            AppendVifCode(stream, 0x6CU, 6U);
            AppendF32(stream, 10.0F);
            AppendF32(stream, 20.0F);
            AppendF32(stream, 30.0F);
            AppendF32(stream, 1.0F);
            AppendF32(stream, 20.0F);
            AppendF32(stream, 30.0F);
            AppendF32(stream, 40.0F);
            AppendF32(stream, 1.0F);
            const std::array<std::uint32_t, 12> slots{11U, 2U, 2U, 2U, 2U, 2U,
                                                      2U,  2U, 2U, 2U, 2U, 2U};
            for (const std::uint32_t slot : slots)
                AppendU32(stream, slot);
            AppendU32(stream, marker);
            AppendU32(stream, 0U);
            AppendU32(stream, 0U);
            AppendU32(stream, 0U);

            AppendVifCodeWithImmediate(stream, 0x69U, 10U, 0x4000U);
            for (std::uint16_t index = 0U; index < 10U; ++index)
            {
                AppendU16(stream, static_cast<std::uint16_t>(40000U + index * 256U));
                AppendU16(stream, static_cast<std::uint16_t>(40000U + (index % 3U) * 256U));
                AppendU16(stream, static_cast<std::uint16_t>(40000U + (index / 3U) * 256U));
            }
            Pad4(stream);

            AppendVifCode(stream, 0x65U, 7U);
            for (std::uint16_t index = 0U; index < 7U; ++index)
            {
                AppendS16(stream, 1024);
                AppendS16(stream, 2048);
            }
            return stream;
        };

        const auto mismatch_decoded =
            omega::retail::DecodeVumVisualGeometryBatches(build_truncated_uv_batch(0x800AU));
        Check(mismatch_decoded.has_value() && mismatch_decoded->meshes.size() == 1U &&
                  mismatch_decoded->meshes[0].positions.size() == 7U &&
                  mismatch_decoded->meshes[0].triangle_indices == ExpectedSingleStripIndices(7U),
              "uvs < positions with marker=positions fails closed to single strip over uvs count");

        const auto matched_decoded =
            omega::retail::DecodeVumVisualGeometryBatches(build_truncated_uv_batch(0x8007U));
        const std::vector<std::uint32_t> expected_split{0U, 1U, 2U, 3U, 4U, 5U, 5U, 4U, 6U};
        Check(matched_decoded.has_value() && matched_decoded->meshes.size() == 1U &&
                  matched_decoded->meshes[0].positions.size() == 7U &&
                  matched_decoded->meshes[0].triangle_indices == expected_split,
              "uvs < positions with marker=uvs splits safely within effective vertex count");
    }

    // (g) Degenerate stitch triangle inside a split sub-strip matches exact DecodeLimits budget.
    {
        std::vector<std::byte> stream;
        AppendVifCode(stream, 0x6CU, 6U);
        AppendF32(stream, 10.0F);
        AppendF32(stream, 20.0F);
        AppendF32(stream, 30.0F);
        AppendF32(stream, 1.0F);
        AppendF32(stream, 20.0F);
        AppendF32(stream, 30.0F);
        AppendF32(stream, 40.0F);
        AppendF32(stream, 1.0F);
        const std::array<std::uint32_t, 12> slots{14U, 2U, 2U, 2U, 2U, 2U,
                                                  2U,  2U, 2U, 2U, 2U, 2U};
        for (const std::uint32_t slot : slots)
            AppendU32(stream, slot);
        AppendU32(stream, 0x8008U);
        AppendU32(stream, 0U);
        AppendU32(stream, 0U);
        AppendU32(stream, 0U);

        AppendVifCodeWithImmediate(stream, 0x69U, 8U, 0x4000U);
        for (std::uint16_t index = 0U; index < 8U; ++index)
        {
            // Duplicate vertex 4 onto vertex 5 so sub-strip [4..7] drops degenerate (4,5,6) and
            // retains only (6,5,7), yielding 3 total triangles (9 indices).
            const std::uint16_t src = (index == 5U) ? 4U : index;
            AppendU16(stream, static_cast<std::uint16_t>(40000U + src * 256U));
            AppendU16(stream, static_cast<std::uint16_t>(40000U + (src % 3U) * 256U));
            AppendU16(stream, static_cast<std::uint16_t>(40000U + (src / 3U) * 256U));
        }
        Pad4(stream);

        AppendVifCode(stream, 0x6AU, 8U);
        for (std::uint16_t index = 0U; index < 8U; ++index)
        {
            AppendU8(stream, 200U);
            AppendU8(stream, 100U);
            AppendU8(stream, 50U);
        }
        Pad4(stream);

        AppendVifCode(stream, 0x65U, 8U);
        for (std::uint16_t index = 0U; index < 8U; ++index)
        {
            AppendS16(stream, 1024);
            AppendS16(stream, 2048);
        }

        constexpr std::uint64_t kVerts = 8U;
        constexpr std::uint64_t kDegenerateSplitIndices = 9U;
        auto limits = omega::asset::DecodeLimits{};
        limits.maximum_input_bytes = stream.size();
        limits.maximum_items = 1U + kVerts * 3U + kDegenerateSplitIndices;
        limits.maximum_output_bytes =
            sizeof(omega::retail::VumVisualGeometryIR) +
            sizeof(omega::retail::VumVisualMeshIR) +
            kVerts * sizeof(omega::asset::Float3IR) +
            kVerts * sizeof(std::array<float, 2>) +
            kVerts * sizeof(omega::asset::Float3IR) +
            kDegenerateSplitIndices * sizeof(std::uint32_t);
        limits.maximum_scratch_bytes = ScratchBytesForBatch(kVerts);

        const auto exact = omega::retail::DecodeVumVisualGeometryBatches(stream, limits);
        const std::vector<std::uint32_t> expected_indices{0U, 1U, 2U, 2U, 1U, 3U, 6U, 5U, 7U};
        Check(exact.has_value() && exact->meshes.size() == 1U &&
                  exact->meshes[0].triangle_indices == expected_indices,
              "degenerate triangle inside split sub-strip matches exact budget and indices");

        auto below_items = limits;
        below_items.maximum_items -= 1U;
        CheckLimitError(omega::retail::DecodeVumVisualGeometryBatches(stream, below_items),
                        "degenerate split sub-strip rejects one item below exact budget");
    }

    // (h) 6-quadword header with zeroed anchor 0 does not scan integer slot words as float anchor.
    {
        std::vector<std::byte> stream;
        AppendVifCode(stream, 0x6CU, 6U);
        AppendF32(stream, 0.0F);
        AppendF32(stream, 0.0F);
        AppendF32(stream, 0.0F);
        AppendF32(stream, 1.0F);
        AppendF32(stream, 20.0F);
        AppendF32(stream, 30.0F);
        AppendF32(stream, 40.0F);
        AppendF32(stream, 1.0F);
        for (int s = 0; s < 12; ++s)
            AppendU32(stream, s == 0 ? 14U : 2U);
        AppendU32(stream, 0x8008U);
        AppendU32(stream, 0U);
        AppendU32(stream, 0U);
        AppendU32(stream, 0U);
        AppendVifCodeWithImmediate(stream, 0x69U, 8U, 0x4000U);
        for (std::uint16_t i = 0U; i < 8U; ++i)
        {
            AppendU16(stream, static_cast<std::uint16_t>(40000U + i * 256U));
            AppendU16(stream, 40000U);
            AppendU16(stream, 40000U);
        }
        Pad4(stream);
        AppendVifCode(stream, 0x65U, 8U);
        for (std::uint16_t i = 0U; i < 8U; ++i)
        {
            AppendS16(stream, 1024);
            AppendS16(stream, 2048);
        }
        const auto zero_anchor = omega::retail::DecodeVumVisualGeometryBatches(stream);
        Check(zero_anchor.has_value() && zero_anchor->meshes.empty(),
              "6-quadword header with zero anchor 0 does not promote slot words as float anchor");
    }
}
} // namespace

int main()
{
    // Single batch, 4 vertices, with the framing codes interleaved. Box: a0=(-10,-20,-2),
    // a1=(-6,-16,2) -> center=(-8,-18,0), halfext=(2,2,2).
    {
        std::vector<std::byte> stream;
        AppendBatch(stream, -10.0F, -20.0F, -2.0F, -6.0F, -16.0F, 2.0F, 4U, true);

        const auto decoded = omega::retail::DecodeVumVisualGeometryBatches(stream);
        Check(decoded.has_value(), "framed VIF batch decodes without error");
        if (decoded)
        {
            Check(decoded->meshes.size() == 1U, "one batch -> one mesh");
            if (decoded->meshes.size() == 1U)
            {
                const auto& mesh = decoded->meshes.front();
                Check(mesh.positions.size() == 4U && mesh.uvs.size() == 4U &&
                          mesh.colors.size() == 4U,
                      "mesh carries 4 positions/uvs/colors");
                if (mesh.positions.size() == 4U)
                {
                    // vertex 0 (s16=0) -> box center.
                    Check(Near(mesh.positions[0].x, -8.0F) && Near(mesh.positions[0].y, -18.0F) &&
                              Near(mesh.positions[0].z, 0.0F),
                          "V3-16=0 reconstructs to the box center (== anchor midpoint)");
                    // vertex 1 (s16=+full) -> +box corner.
                    Check(Near(mesh.positions[1].x, -6.0F) && Near(mesh.positions[1].y, -16.0F) &&
                              Near(mesh.positions[1].z, 2.0F),
                          "V3-16=+32767 reconstructs to the +box corner (== anchor a1)");
                    // vertex 2 (s16=-full) -> -box corner.
                    Check(Near(mesh.positions[2].x, -10.0F) && Near(mesh.positions[2].y, -20.0F) &&
                              Near(mesh.positions[2].z, -2.0F),
                          "V3-16=-32768 reconstructs to the -box corner (== anchor a0)");
                    // reconstructed bounds are inside the anchor box.
                    for (const auto& p : mesh.positions)
                    {
                        Check(p.x >= -10.01F && p.x <= -5.99F && p.z >= -2.01F && p.z <= 2.01F,
                              "every reconstructed vertex lies within the anchor box");
                    }
                }
                if (mesh.uvs.size() == 4U)
                {
                    Check(Near(mesh.uvs[0][0], 1.0F) && Near(mesh.uvs[0][1], 0.5F),
                          "UV V2-16 4096/2048 -> (1.0, 0.5) via /4096");
                    Check(mesh.uvs[1][0] > 0.0F && mesh.uvs[1][0] < 1.0F && mesh.uvs[1][1] > 0.0F &&
                              mesh.uvs[1][1] < 1.0F,
                          "UVs land in [0,1]");
                }
                if (mesh.colors.size() == 4U)
                {
                    Check(Near(mesh.colors[0].x, 1.0F) && Near(mesh.colors[0].y, 0.502F) &&
                              Near(mesh.colors[0].z, 0.0F),
                          "color V3-8 (255,128,0) -> (1.0, ~0.5, 0.0) via /255");
                }
                // 4 vertices -> 2 strip triangles -> 6 indices, all in range.
                Check(mesh.triangle_indices.size() == 6U, "4-vertex strip -> 6 triangle indices");
                for (const auto index : mesh.triangle_indices)
                    Check(index < mesh.positions.size(), "triangle index in range");
            }
        }
    }

    // Two batches (a new V4-32 anchor flushes the previous batch); second batch has 3 vertices.
    {
        std::vector<std::byte> stream;
        AppendBatch(stream, -10.0F, -20.0F, -2.0F, -6.0F, -16.0F, 2.0F, 4U, false);
        AppendBatch(stream, 2.0F, 2.0F, 2.0F, 6.0F, 6.0F, 6.0F, 3U, false);
        const auto decoded = omega::retail::DecodeVumVisualGeometryBatches(stream);
        Check(decoded.has_value() && decoded->meshes.size() == 2U,
              "a new V4-32 anchor starts a second batch -> two meshes");
        if (decoded && decoded->meshes.size() == 2U)
        {
            Check(decoded->meshes[1].positions.size() == 3U &&
                      decoded->meshes[1].triangle_indices.size() == 3U,
                  "second batch has 3 vertices -> 1 triangle");
        }
    }

    // VIF encodes 256 UNPACK vectors as NUM=0. The zero byte must not become an empty block.
    {
        constexpr std::uint64_t kVertexCount = 256U;
        std::vector<std::byte> stream;
        AppendBatch(stream, -10.0F, -20.0F, -2.0F, -6.0F, -16.0F, 2.0F,
                    static_cast<std::uint16_t>(kVertexCount), false);

        auto limits = omega::asset::DecodeLimits{};
        limits.maximum_input_bytes = stream.size();
        limits.maximum_items = RetainedItemsForBatch(kVertexCount);
        limits.maximum_output_bytes =
            sizeof(omega::retail::VumVisualGeometryIR) + RetainedBytesForBatch(kVertexCount);
        limits.maximum_scratch_bytes = ScratchBytesForBatch(kVertexCount);
        const auto decoded = omega::retail::DecodeVumVisualGeometryBatches(stream, limits);
        Check(decoded.has_value() && decoded->meshes.size() == 1U,
              "NUM=0 decodes as one 256-vector batch under exact budgets");
        if (decoded && decoded->meshes.size() == 1U)
        {
            Check(decoded->meshes[0].positions.size() == kVertexCount &&
                      decoded->meshes[0].triangle_indices.size() ==
                          TriangleIndexCount(kVertexCount),
                  "NUM=0 retains all 256 vertices and their complete triangle strip");
        }
    }

    // Non-fill STCYCL remains byte-sized; fill mode and packed V4_5 fail closed before an
    // unsupported payload can be mistaken for subsequent VIF code words.
    {
        std::vector<std::byte> non_fill;
        AppendBatch(non_fill, -10.0F, -20.0F, -2.0F, -6.0F, -16.0F, 2.0F, 4U, false);
        AppendVifCodeWithImmediate(non_fill, 0x01U, 0U, 0x0102U); // CL=2, WL=1
        AppendBatch(non_fill, 2.0F, 2.0F, 2.0F, 6.0F, 6.0F, 6.0F, 3U, false);
        const auto non_fill_decoded =
            omega::retail::DecodeVumVisualGeometryBatches(non_fill);
        Check(non_fill_decoded.has_value() && non_fill_decoded->meshes.size() == 2U,
              "non-fill STCYCL preserves byte sync across the next batch");

        std::vector<std::byte> fill;
        AppendBatch(fill, -10.0F, -20.0F, -2.0F, -6.0F, -16.0F, 2.0F, 4U, false);
        AppendVifCodeWithImmediate(fill, 0x01U, 0U, 0x0201U); // CL=1, WL=2
        AppendBatch(fill, 2.0F, 2.0F, 2.0F, 6.0F, 6.0F, 6.0F, 3U, false);
        const auto fill_decoded = omega::retail::DecodeVumVisualGeometryBatches(fill);
        CheckError(fill_decoded, omega::asset::DecodeErrorCode::UnsupportedVariant,
                   "fill-mode STCYCL fails closed before the following UNPACK payload");

        std::vector<std::byte> packed;
        AppendBatch(packed, -10.0F, -20.0F, -2.0F, -6.0F, -16.0F, 2.0F, 4U, false);
        AppendVifCode(packed, 0x6FU, 1U); // packed V4_5: two payload bytes per vector
        AppendU8(packed, 0xFFU);
        AppendU8(packed, 0x7FU);
        Pad4(packed);
        AppendBatch(packed, 2.0F, 2.0F, 2.0F, 6.0F, 6.0F, 6.0F, 3U, false);
        const auto packed_decoded = omega::retail::DecodeVumVisualGeometryBatches(packed);
        CheckError(packed_decoded, omega::asset::DecodeErrorCode::UnsupportedVariant,
                   "packed V4_5 fails closed before its payload can desynchronize the walk");
    }

    // Empty / truncated input is fail-soft (no meshes, no error).
    {
        const std::vector<std::byte> empty;
        const auto decoded = omega::retail::DecodeVumVisualGeometryBatches(empty);
        Check(decoded.has_value() && decoded->meshes.empty(),
              "empty payload decodes to zero meshes, fail-soft");

        auto limits = omega::asset::DecodeLimits{};
        limits.maximum_input_bytes = 0U;
        limits.maximum_items = 0U;
        limits.maximum_scratch_bytes = 0U;
        limits.maximum_output_bytes = sizeof(omega::retail::VumVisualGeometryIR);
        Check(omega::retail::DecodeVumVisualGeometryBatches(empty, limits).has_value(),
              "empty payload accepts zero input, item, and scratch budgets plus the exact root");

        limits.maximum_output_bytes = sizeof(omega::retail::VumVisualGeometryIR) - 1U;
        CheckLimitError(omega::retail::DecodeVumVisualGeometryBatches(empty, limits),
                        "empty payload rejects one byte below its retained root");

        // Truncated second batch discards the incomplete batch while retaining the coherent first.
        // Batch 2 includes complete anchors + positions followed by a truncated V3-16 replacement
        // so resetting `batch` before `break` is actively exercised.
        std::vector<std::byte> truncated;
        AppendBatch(truncated, 1.0F, 1.0F, 1.0F, 4.0F, 4.0F, 4.0F, 3U, false);
        AppendBatch(truncated, 10.0F, 10.0F, 10.0F, 14.0F, 14.0F, 14.0F, 4U, false);
        AppendVifCode(truncated, 0x69U, 8U); // V3-16 claiming 8 vertices (48 bytes), truncated to 8
        for (int i = 0; i < 4; ++i)
            AppendS16(truncated, static_cast<std::int16_t>(i));
        const auto trunc_decoded = omega::retail::DecodeVumVisualGeometryBatches(truncated);
        Check(trunc_decoded.has_value() && trunc_decoded->meshes.size() == 1U,
              "truncated trailing batch is discarded while retaining earlier coherent batch");

        // Undefined VIF opcode (0x12) stops cleanly and discards an incomplete trailing batch.
        std::vector<std::byte> unknown_cmd;
        AppendBatch(unknown_cmd, 1.0F, 1.0F, 1.0F, 4.0F, 4.0F, 4.0F, 3U, false);
        AppendBatch(unknown_cmd, 10.0F, 10.0F, 10.0F, 14.0F, 14.0F, 14.0F, 4U, false);
        AppendVifCode(unknown_cmd, 0x12U, 0U); // undefined opcode before next batch starts
        const auto unknown_decoded = omega::retail::DecodeVumVisualGeometryBatches(unknown_cmd);
        Check(unknown_decoded.has_value() && unknown_decoded->meshes.size() == 1U,
              "undefined VIF opcode 0x12 stops walk and drops incomplete trailing batch");

        // Unanchored batch exercises parsed-item limit independently of retained-item count.
        std::vector<std::byte> unanchored;
        AppendVifCode(unanchored, 0x69U, 4U); // V3-16, 4 positions, no anchors => 0 retained items
        for (int i = 0; i < 12; ++i)
            AppendS16(unanchored, static_cast<std::int16_t>(i));
        auto parsed_limit = omega::asset::DecodeLimits{};
        parsed_limit.maximum_items = 3U;
        CheckLimitError(omega::retail::DecodeVumVisualGeometryBatches(unanchored, parsed_limit),
                        "parsed-items budget rejects unanchored V3-16 before flush");

        // Top-level DecodeVumVisualGeometry wrapper rejects malformed container cleanly.
        const auto bad_vum = omega::retail::DecodeVumVisualGeometry(empty);
        Check(!bad_vum.has_value(),
              "DecodeVumVisualGeometry wrapper rejects empty non-VUM input cleanly");
    }

    // Every caller budget accepts its exact single-batch footprint and rejects one below it.
    {
        constexpr std::uint64_t kVertexCount = 4U;
        constexpr std::uint64_t kRetainedItems = RetainedItemsForBatch(kVertexCount);
        constexpr std::uint64_t kRetainedBytes =
            sizeof(omega::retail::VumVisualGeometryIR) + RetainedBytesForBatch(kVertexCount);
        constexpr std::uint64_t kScratchBytes = ScratchBytesForBatch(kVertexCount);

        std::vector<std::byte> stream;
        AppendBatch(stream, -10.0F, -20.0F, -2.0F, -6.0F, -16.0F, 2.0F,
                    static_cast<std::uint8_t>(kVertexCount), true);

        auto limits = omega::asset::DecodeLimits{};
        limits.maximum_input_bytes = stream.size();
        limits.maximum_items = kRetainedItems;
        limits.maximum_output_bytes = kRetainedBytes;
        limits.maximum_scratch_bytes = kScratchBytes;
        Check(omega::retail::DecodeVumVisualGeometryBatches(stream, limits).has_value(),
              "single batch accepts exact input, item, output, and scratch budgets");

        auto below = limits;
        below.maximum_input_bytes -= 1U;
        CheckLimitError(omega::retail::DecodeVumVisualGeometryBatches(stream, below),
                        "single batch rejects one byte below its exact input budget");

        below = limits;
        below.maximum_items -= 1U;
        CheckLimitError(omega::retail::DecodeVumVisualGeometryBatches(stream, below),
                        "single batch rejects one item below its retained item count");

        below = limits;
        below.maximum_items = kVertexCount * 3U - 1U;
        CheckLimitError(omega::retail::DecodeVumVisualGeometryBatches(stream, below),
                        "parsed position, color, and UV items are bounded before the UV reserve");

        below = limits;
        below.maximum_output_bytes -= 1U;
        CheckLimitError(omega::retail::DecodeVumVisualGeometryBatches(stream, below),
                        "single batch rejects one byte below its retained output footprint");

        below = limits;
        below.maximum_scratch_bytes -= 1U;
        CheckLimitError(omega::retail::DecodeVumVisualGeometryBatches(stream, below),
                        "single batch rejects one byte below its peak BatchState storage");

        below = limits;
        below.maximum_scratch_bytes = 0U;
        CheckLimitError(omega::retail::DecodeVumVisualGeometryBatches(stream, below),
                        "non-empty batch rejects a zero scratch budget before reserving");
    }

    // Output and item budgets remain cumulative across flushes rather than resetting per batch.
    {
        constexpr std::uint64_t kFirstVertexCount = 4U;
        constexpr std::uint64_t kSecondVertexCount = 3U;
        constexpr std::uint64_t kRetainedItems =
            RetainedItemsForBatch(kFirstVertexCount) +
            RetainedItemsForBatch(kSecondVertexCount);
        constexpr std::uint64_t kRetainedBytes =
            sizeof(omega::retail::VumVisualGeometryIR) +
            RetainedBytesForBatch(kFirstVertexCount) +
            RetainedBytesForBatch(kSecondVertexCount);

        std::vector<std::byte> stream;
        AppendBatch(stream, -10.0F, -20.0F, -2.0F, -6.0F, -16.0F, 2.0F,
                    static_cast<std::uint8_t>(kFirstVertexCount), false);
        AppendBatch(stream, 2.0F, 2.0F, 2.0F, 6.0F, 6.0F, 6.0F,
                    static_cast<std::uint8_t>(kSecondVertexCount), false);

        auto limits = omega::asset::DecodeLimits{};
        limits.maximum_items = kRetainedItems;
        limits.maximum_output_bytes = kRetainedBytes;
        limits.maximum_scratch_bytes = ScratchBytesForBatch(kFirstVertexCount);
        Check(omega::retail::DecodeVumVisualGeometryBatches(stream, limits).has_value(),
              "two batches accept their exact cumulative item and output budgets");

        auto below = limits;
        below.maximum_items -= 1U;
        CheckLimitError(omega::retail::DecodeVumVisualGeometryBatches(stream, below),
                        "second flush rejects one below the cumulative item budget");

        below = limits;
        below.maximum_output_bytes -= 1U;
        CheckLimitError(omega::retail::DecodeVumVisualGeometryBatches(stream, below),
                        "second flush rejects one below the cumulative output budget");
    }

    // Non-finite or unbounded anchors fail closed instead of producing NaN/Inf positions.
    {
        const float quiet_nan = std::numeric_limits<float>::quiet_NaN();
        const float infinity = std::numeric_limits<float>::infinity();
        const float cases[][6] = {
            {quiet_nan, 0.0F, 0.0F, 1.0F, 1.0F, 1.0F},
            {-1.0F, -1.0F, -1.0F, infinity, 1.0F, 1.0F},
            {-3.0e38F, 1.0F, 1.0F, 3.0e38F, 1.0F, 1.0F},
            {-2.0e6F, 1.0F, 1.0F, 1.0F, 1.0F, 1.0F},
        };
        for (const auto& anchor : cases)
        {
            std::vector<std::byte> stream;
            AppendBatch(stream, anchor[0], anchor[1], anchor[2], anchor[3], anchor[4], anchor[5],
                        4U, false);
            CheckError(omega::retail::DecodeVumVisualGeometryBatches(stream),
                       omega::asset::DecodeErrorCode::Malformed,
                       "non-finite or unbounded anchor coordinates fail closed");
        }
    }

    // Caller limits can only tighten the fixed ceilings; a raised limit is clamped.
    {
        constexpr std::uint64_t kCeilingBytes = 64ULL * 1024ULL * 1024ULL;
        const std::vector<std::byte> oversized(static_cast<std::size_t>(kCeilingBytes) + 1U);
        auto limits = omega::asset::DecodeLimits{};
        limits.maximum_input_bytes = std::numeric_limits<std::uint64_t>::max();
        limits.maximum_output_bytes = std::numeric_limits<std::uint64_t>::max();
        limits.maximum_scratch_bytes = std::numeric_limits<std::uint64_t>::max();
        limits.maximum_items = std::numeric_limits<std::uint64_t>::max();
        CheckLimitError(omega::retail::DecodeVumVisualGeometryBatches(oversized, limits),
                        "a caller limit above the fixed input ceiling is clamped");
    }

    // Leading 16-byte DMA-END sentinel {0x70000000, 0, 0, 0} is skipped cleanly.
    {
        std::vector<std::byte> sentinel_only;
        AppendU32(sentinel_only, 0x70000000U);
        AppendU32(sentinel_only, 0U);
        AppendU32(sentinel_only, 0U);
        AppendU32(sentinel_only, 0U);
        const auto empty_res = omega::retail::DecodeVumVisualGeometryBatches(sentinel_only);
        Check(empty_res.has_value() && empty_res->meshes.empty(),
              "standalone leading 16-byte DMA-END sentinel decodes cleanly to zero meshes");

        std::vector<std::byte> prefixed = sentinel_only;
        AppendBatch(prefixed, -10.0F, -20.0F, -2.0F, -6.0F, -16.0F, 2.0F, 4U, false);
        const auto decoded = omega::retail::DecodeVumVisualGeometryBatches(prefixed);
        Check(decoded.has_value() && decoded->meshes.size() == 1U &&
                  !decoded->meshes[0].material_index.has_value() &&
                  Near(decoded->meshes[0].positions[0].x, -8.0F),
              "leading 16-byte DMA-END sentinel is skipped before VIF batch decode");
    }

    // Deferred MSCL (0x4C43534D) flushes coherent batches and preserves stream sync.
    {
        std::vector<std::byte> stream;
        AppendBatch(stream, -10.0F, -20.0F, -2.0F, -6.0F, -16.0F, 2.0F, 4U, false);
        AppendU32(stream, 0x4C43534DU);
        AppendU32(stream, 0x4C43534DU); // repeated MSCL must not emit an empty mesh
        AppendBatch(stream, 2.0F, 2.0F, 2.0F, 6.0F, 6.0F, 6.0F, 3U, false);
        AppendU32(stream, 0x4C43534DU);
        const auto decoded = omega::retail::DecodeVumVisualGeometryBatches(stream);
        Check(decoded.has_value() && decoded->meshes.size() == 2U,
              "deferred MSCL flushes coherent batches across a multi-batch stream");
        if (decoded && decoded->meshes.size() == 2U)
        {
            Check(decoded->meshes[0].positions.size() == 4U &&
                      decoded->meshes[0].triangle_indices.size() == 6U &&
                      decoded->meshes[1].positions.size() == 3U &&
                      decoded->meshes[1].triangle_indices.size() == 3U,
                  "MSCL-delimited batches retain exact vertex and triangle counts");
        }
    }

    // Empty-AABB sentinel (+FLT_MAX, -FLT_MAX) skips the sentinel batch while keeping byte sync,
    // resetting on either MSCL or a subsequent V4-32; partial/swapped sentinels still fail closed.
    {
        const auto append_empty_aabb_batch = [](std::vector<std::byte>& s) {
            AppendVifCode(s, 0x6CU, 2U);
            AppendU32(s, 0x7F7FFFFFU);
            AppendU32(s, 0x7F7FFFFFU);
            AppendU32(s, 0x7F7FFFFFU);
            AppendF32(s, 1.0F);
            AppendU32(s, 0xFF7FFFFFU);
            AppendU32(s, 0xFF7FFFFFU);
            AppendU32(s, 0xFF7FFFFFU);
            AppendF32(s, 1.0F);
            // Payload blocks that must be skipped without accumulating vertices/colors/UVs.
            AppendVifCode(s, 0x69U, 3U);
            for (int i = 0; i < 9; ++i)
                AppendS16(s, static_cast<std::int16_t>(i * 100));
            Pad4(s);
            AppendVifCode(s, 0x6AU, 3U);
            for (int i = 0; i < 9; ++i)
                AppendU8(s, 128U);
            Pad4(s);
            AppendVifCode(s, 0x65U, 3U);
            for (int i = 0; i < 6; ++i)
                AppendS16(s, 1024);
        };

        std::vector<std::byte> stream;
        AppendBatch(stream, -10.0F, -20.0F, -2.0F, -6.0F, -16.0F, 2.0F, 4U, false);
        append_empty_aabb_batch(stream);
        AppendU32(stream, 0x4C43534DU); // reset via MSCL
        append_empty_aabb_batch(stream); // reset directly via next V4-32
        AppendBatch(stream, 2.0F, 2.0F, 2.0F, 6.0F, 6.0F, 6.0F, 3U, false);

        const auto decoded = omega::retail::DecodeVumVisualGeometryBatches(stream);
        Check(decoded.has_value() && decoded->meshes.size() == 2U,
              "empty-AABB (+FLT_MAX, -FLT_MAX) sentinel batches are skipped without losing sync");
        if (decoded && decoded->meshes.size() == 2U)
        {
            Check(Near(decoded->meshes[0].positions[0].x, -8.0F) &&
                      Near(decoded->meshes[1].positions[0].x, 4.0F),
                  "batches surrounding empty-AABB sentinels decode accurately");
        }

        // Swapped (-FLT_MAX, +FLT_MAX) and partial (+FLT_MAX on X only) must still fail Malformed.
        std::vector<std::byte> swapped;
        AppendVifCode(swapped, 0x6CU, 2U);
        AppendU32(swapped, 0xFF7FFFFFU);
        AppendU32(swapped, 0xFF7FFFFFU);
        AppendU32(swapped, 0xFF7FFFFFU);
        AppendF32(swapped, 1.0F);
        AppendU32(swapped, 0x7F7FFFFFU);
        AppendU32(swapped, 0x7F7FFFFFU);
        AppendU32(swapped, 0x7F7FFFFFU);
        AppendF32(swapped, 1.0F);
        CheckError(omega::retail::DecodeVumVisualGeometryBatches(swapped),
                   omega::asset::DecodeErrorCode::Malformed,
                   "swapped (-FLT_MAX, +FLT_MAX) anchors still fail closed with Malformed");

        std::vector<std::byte> partial;
        AppendVifCode(partial, 0x6CU, 2U);
        AppendU32(partial, 0x7F7FFFFFU);
        AppendF32(partial, 0.0F);
        AppendF32(partial, 0.0F);
        AppendF32(partial, 1.0F);
        AppendU32(partial, 0xFF7FFFFFU);
        AppendU32(partial, 0xFF7FFFFFU);
        AppendU32(partial, 0xFF7FFFFFU);
        AppendF32(partial, 1.0F);
        CheckError(omega::retail::DecodeVumVisualGeometryBatches(partial),
                   omega::asset::DecodeErrorCode::Malformed,
                   "partial +FLT_MAX anchor still fails closed with Malformed");
    }

    // USN=1 unsigned positions and UVs (raw final-payload fallback without header origin),
    // second V3-8 PS2 GS color block replacement (STMOD=0, STROW.w=0x80), and degenerate
    // strip-stitch triangle filtering.
    {
        std::vector<std::byte> stream;
        // Anchors: a0=(10, 20, 30), a1=(20, 30, 40).
        AppendVifCode(stream, 0x6CU, 2U);
        AppendF32(stream, 10.0F);
        AppendF32(stream, 20.0F);
        AppendF32(stream, 30.0F);
        AppendF32(stream, 1.0F);
        AppendF32(stream, 20.0F);
        AppendF32(stream, 30.0F);
        AppendF32(stream, 40.0F);
        AppendF32(stream, 1.0F);

        // STMOD=1 + STROW=0x47000000 for V3-16 USN=1 (values > 32767 exercise unsigned u16).
        AppendVifCodeWithImmediate(stream, 0x05U, 0U, 1U); // STMOD = 1
        AppendVifCode(stream, 0x30U, 0U);
        AppendU32(stream, 0x47000000U);
        AppendU32(stream, 0x47000000U);
        AppendU32(stream, 0x47000000U);
        AppendU32(stream, 0U);

        // 6-vertex strip: A, B, C, C, D, E -> i=0 (A,B,C) kept, i=1 (B,C,C) skipped,
        // i=2 (C,C,D) skipped, i=3 (C,D,E) kept with odd winding (4, 3, 5).
        const std::array<std::array<std::uint16_t, 3>, 6> verts{{
            {40000U, 40000U, 40000U}, // A (min on all axes)
            {40256U, 40000U, 40000U}, // B (+1, 0, 0)
            {40000U, 40512U, 40000U}, // C (0, +2, 0)
            {40000U, 40512U, 40000U}, // C duplicate stitch vertex
            {40256U, 40512U, 40000U}, // D (+1, +2, 0)
            {40000U, 40512U, 40768U}, // E (0, +2, +3)
        }};
        AppendVifCodeWithImmediate(stream, 0x69U, 6U, 0x4000U); // V3-16, USN=1
        for (const auto& v : verts)
        {
            AppendU16(stream, v[0]);
            AppendU16(stream, v[1]);
            AppendU16(stream, v[2]);
        }
        Pad4(stream);

        // First V3-8 block (under STMOD=1, STROW.w=0): normals-like stream, NOT PS2 GS colors.
        AppendVifCode(stream, 0x6AU, 6U);
        for (int i = 0; i < 6; ++i)
        {
            AppendU8(stream, 10U);
            AppendU8(stream, 20U);
            AppendU8(stream, 30U);
        }
        Pad4(stream);

        // Second V3-8 block under STMOD=0, STROW.w=0x80: replaces colors with PS2 GS /128 scale.
        AppendVifCodeWithImmediate(stream, 0x05U, 0U, 0U); // STMOD = 0
        AppendVifCode(stream, 0x30U, 0U);
        AppendU32(stream, 0U);
        AppendU32(stream, 0U);
        AppendU32(stream, 0U);
        AppendU32(stream, 0x80U);
        AppendVifCode(stream, 0x6AU, 6U);
        for (int i = 0; i < 6; ++i)
        {
            AppendU8(stream, 128U); // -> 1.0
            AppendU8(stream, 64U);  // -> 0.5
            AppendU8(stream, 255U); // -> 255/128 (~1.9921875x PS2 GS MODULATE overbright)
        }
        Pad4(stream);

        // Third V3-8 block must NOT overwrite the already captured PS2 GS color block.
        AppendVifCode(stream, 0x6AU, 6U);
        for (int i = 0; i < 6; ++i)
        {
            AppendU8(stream, 0U);
            AppendU8(stream, 0U);
            AppendU8(stream, 0U);
        }
        Pad4(stream);

        // STMOD=1 + STROW=0x45000000 for V2-16 USN=1 (0xA000 = 40960 -> +10.0F unsigned).
        AppendVifCodeWithImmediate(stream, 0x05U, 0U, 1U); // STMOD = 1
        AppendVifCode(stream, 0x30U, 0U);
        AppendU32(stream, 0x45000000U);
        AppendU32(stream, 0x45000000U);
        AppendU32(stream, 0U);
        AppendU32(stream, 0U);
        AppendVifCodeWithImmediate(stream, 0x65U, 6U, 0x4000U); // V2-16, USN=1
        for (int i = 0; i < 6; ++i)
        {
            AppendU16(stream, 40960U); // 10.0F
            AppendU16(stream, 2048U);  // 0.5F
        }

        const auto decoded = omega::retail::DecodeVumVisualGeometryBatches(stream);
        Check(decoded.has_value() && decoded->meshes.size() == 1U,
              "USN=1 batch with PS2 GS colors and strip stitch decodes cleanly");
        if (decoded && decoded->meshes.size() == 1U)
        {
            const auto& mesh = decoded->meshes[0];
            Check(mesh.positions.size() == 6U &&
                      Near(mesh.positions[0].x, 10.0F, 1e-4F) &&
                      Near(mesh.positions[0].y, 20.0F, 1e-4F) &&
                      Near(mesh.positions[0].z, 30.0F, 1e-4F) &&
                      Near(mesh.positions[1].x, 11.0F, 1e-4F) &&
                      Near(mesh.positions[2].y, 22.0F, 1e-4F) &&
                      Near(mesh.positions[5].z, 33.0F, 1e-4F),
                  "USN=1 fallback positions reconstruct via min(a0,a1) + (u16 - u16_min)/256");
            Check(mesh.uvs.size() == 6U &&
                      Near(mesh.uvs[0][0], 10.0F, 1e-4F) &&
                      Near(mesh.uvs[0][1], 0.5F, 1e-4F),
                  "USN=1 V2-16 UVs with STMOD=1 & STROW=0x45000000 decode unsigned / 4096");
            Check(mesh.colors.size() == 6U &&
                      Near(mesh.colors[0].x, 1.0F, 1e-4F) &&
                      Near(mesh.colors[0].y, 0.5F, 1e-4F) &&
                      Near(mesh.colors[0].z, 255.0F / 128.0F, 1e-4F),
                  "second V3-8 block under STMOD=0 & STROW.w=0x80 replaces colors with PS2 GS /128 scale");
            const std::vector<std::uint32_t> expected_indices{0U, 1U, 2U, 4U, 3U, 5U};
            Check(mesh.triangle_indices == expected_indices,
                  "USN=1 strip skips degenerate stitch triangles while preserving strip winding");
        }

        // All-degenerate USN=1 batch emits zero meshes (never an empty-indices mesh).
        std::vector<std::byte> all_degen;
        AppendVifCode(all_degen, 0x6CU, 2U);
        AppendF32(all_degen, 1.0F);
        AppendF32(all_degen, 1.0F);
        AppendF32(all_degen, 1.0F);
        AppendF32(all_degen, 1.0F);
        AppendF32(all_degen, 2.0F);
        AppendF32(all_degen, 2.0F);
        AppendF32(all_degen, 2.0F);
        AppendF32(all_degen, 1.0F);
        AppendVifCodeWithImmediate(all_degen, 0x69U, 4U, 0x4000U); // USN=1, all identical
        for (int i = 0; i < 4; ++i)
        {
            AppendU16(all_degen, 100U);
            AppendU16(all_degen, 200U);
            AppendU16(all_degen, 300U);
        }
        Pad4(all_degen);
        AppendVifCode(all_degen, 0x65U, 4U);
        for (int i = 0; i < 8; ++i)
            AppendS16(all_degen, 0);
        const auto degen_res = omega::retail::DecodeVumVisualGeometryBatches(all_degen);
        Check(degen_res.has_value() && degen_res->meshes.empty(),
              "all-degenerate USN=1 batch emits zero meshes rather than empty indices");
    }

    // Full VUM container: header_origin + STROW-add USN=1 positions, compact + grouped Q/P spans,
    // and T-record -> material_index propagation across multiple batches.
    {
        std::vector<std::byte> payload;
        // Leading 16-byte DMA-END sentinel at [0..16).
        AppendU32(payload, 0x70000000U);
        AppendU32(payload, 0U);
        AppendU32(payload, 0U);
        AppendU32(payload, 0U);

        // Batch 0 at offset 16 (inside T0 -> Q0 compact span, material_index = 2):
        // USN=1 with STMOD=1, STROW=0x47000000 -> uses header_origin (-32668, -32818, -32743, 1.0).
        AppendVifCode(payload, 0x6CU, 2U);
        AppendF32(payload, 100.0F);
        AppendF32(payload, -50.0F);
        AppendF32(payload, 25.0F);
        AppendF32(payload, 1.0F);
        AppendF32(payload, 110.0F);
        AppendF32(payload, -40.0F);
        AppendF32(payload, 35.0F);
        AppendF32(payload, 1.0F);
        AppendVifCodeWithImmediate(payload, 0x05U, 0U, 1U); // STMOD = 1
        AppendVifCode(payload, 0x30U, 0U);
        AppendU32(payload, 0x47000000U);
        AppendU32(payload, 0x47000000U);
        AppendU32(payload, 0x47000000U);
        AppendU32(payload, 0U);
        AppendVifCodeWithImmediate(payload, 0x69U, 3U, 0x4000U); // V3-16, USN=1
        AppendU16(payload, 256U);  // +1.0 -> 101.0
        AppendU16(payload, 512U);  // +2.0 -> -48.0
        AppendU16(payload, 768U);  // +3.0 -> 28.0
        AppendU16(payload, 512U);  // +2.0 -> 102.0
        AppendU16(payload, 512U);
        AppendU16(payload, 768U);
        AppendU16(payload, 256U);
        AppendU16(payload, 1024U); // +4.0 -> -46.0
        AppendU16(payload, 768U);
        Pad4(payload);
        AppendVifCode(payload, 0x65U, 3U);
        for (int i = 0; i < 6; ++i)
            AppendS16(payload, 2048);
        AppendU32(payload, 0x4C43534DU); // MSCL flush

        // Batch 1 still inside T0 -> Q0 span (before span1_rel), must also get material_index = 2.
        AppendBatch(payload, 1.0F, 1.0F, 1.0F, 5.0F, 5.0F, 5.0F, 3U, false);
        AppendU32(payload, 0x4C43534DU);
        Pad16(payload);

        // Batch 2 starts at span1_rel (inside T1 -> Q1 grouped 256B span, material_index = 0).
        const auto span1_rel = static_cast<std::uint32_t>(payload.size());
        AppendBatch(payload, -4.0F, -4.0F, -4.0F, 4.0F, 4.0F, 4.0F, 4U, false);
        AppendU32(payload, 0x4C43534DU);
        Pad16(payload);

        const std::array<float, 4> origin{-32768.0F + 100.0F, -32768.0F - 50.0F,
                                          -32768.0F + 25.0F, 1.0F};
        const auto vum = BuildSyntheticTwoSpanVum(payload, span1_rel, 2U, 0U, origin);
        const auto decoded = omega::retail::DecodeVumVisualGeometry(vum);
        Check(decoded.has_value() && decoded->meshes.size() == 3U,
              "full VUM container decodes 3 batches across compact and grouped Q/P spans");
        if (decoded && decoded->meshes.size() == 3U)
        {
            const auto& m0 = decoded->meshes[0];
            const auto& m1 = decoded->meshes[1];
            const auto& m2 = decoded->meshes[2];
            Check(m0.positions.size() == 3U &&
                      Near(m0.positions[0].x, 101.0F, 1e-3F) &&
                      Near(m0.positions[0].y, -48.0F, 1e-3F) &&
                      Near(m0.positions[0].z, 28.0F, 1e-3F) &&
                      Near(m0.positions[1].x, 102.0F, 1e-3F) &&
                      Near(m0.positions[2].y, -46.0F, 1e-3F),
                  "USN=1 + STROW 0x47000000 with VUM header origin reconstructs world positions");
            Check(m0.material_index == std::optional<std::uint32_t>{2U} &&
                      m1.material_index == std::optional<std::uint32_t>{2U} &&
                      m2.material_index == std::optional<std::uint32_t>{0U},
                  "T-record Q/P span partitioning assigns exact provisional material indices");
        }

        // When header_origin w != 1.0F, USN=1 falls back to min(a0,a1) + (u16 - u16_min)/256.
        const std::array<float, 4> inactive_origin{-32768.0F + 100.0F, -32768.0F - 50.0F,
                                                   -32768.0F + 25.0F, 0.0F};
        const auto vum_no_origin =
            BuildSyntheticTwoSpanVum(payload, span1_rel, 2U, 0U, inactive_origin);
        const auto decoded_no_origin = omega::retail::DecodeVumVisualGeometry(vum_no_origin);
        Check(decoded_no_origin.has_value() && decoded_no_origin->meshes.size() == 3U,
              "full VUM with header_origin.w != 1.0F decodes via AABB fallback");
        if (decoded_no_origin && decoded_no_origin->meshes.size() == 3U)
        {
            const auto& m0 = decoded_no_origin->meshes[0];
            Check(Near(m0.positions[0].x, 100.0F, 1e-3F) &&
                      Near(m0.positions[0].y, -50.0F, 1e-3F) &&
                      Near(m0.positions[0].z, 25.0F, 1e-3F) &&
                      Near(m0.positions[1].x, 101.0F, 1e-3F) &&
                      Near(m0.positions[2].y, -48.0F, 1e-3F),
                  "header_origin.w != 1.0F uses min(a0,a1) + (u16 - u16_min)/256");
        }

        // Out-of-range T-record material_index (>= material_count) fails soft to std::nullopt
        // both on the first span and on subsequent spans (never inheriting the prior span's
        // material_index).
        const auto vum_oob_mat = BuildSyntheticTwoSpanVum(payload, span1_rel, 99U, 1U, origin);
        const auto decoded_oob = omega::retail::DecodeVumVisualGeometry(vum_oob_mat);
        Check(decoded_oob.has_value() && decoded_oob->meshes.size() == 3U &&
                  !decoded_oob->meshes[0].material_index.has_value() &&
                  !decoded_oob->meshes[1].material_index.has_value() &&
                  decoded_oob->meshes[2].material_index == std::optional<std::uint32_t>{1U},
              "out-of-range first T-record material index yields nullopt without affecting valid spans");

        const auto vum_oob_second = BuildSyntheticTwoSpanVum(payload, span1_rel, 1U, 99U, origin);
        const auto decoded_oob_second = omega::retail::DecodeVumVisualGeometry(vum_oob_second);
        Check(decoded_oob_second.has_value() && decoded_oob_second->meshes.size() == 3U &&
                  decoded_oob_second->meshes[0].material_index == std::optional<std::uint32_t>{1U} &&
                  decoded_oob_second->meshes[1].material_index == std::optional<std::uint32_t>{1U} &&
                  !decoded_oob_second->meshes[2].material_index.has_value(),
              "out-of-range non-first T-record preserves span boundary and yields nullopt instead of inheriting prior material");

        // Orphan pre-anchor V3-8 (PS2 GS color block) + V2-16 packets must be discarded when the
        // next V4-32 batch starts so stale colors/UVs never leak or block the real color block.
        {
            std::vector<std::byte> orphan_stream;
            // Stray PS2 GS color block + stray UVs before any V4-32 anchor.
            AppendVifCodeWithImmediate(orphan_stream, 0x05U, 0U, 0U);
            AppendVifCode(orphan_stream, 0x30U, 0U);
            AppendU32(orphan_stream, 0U);
            AppendU32(orphan_stream, 0U);
            AppendU32(orphan_stream, 0U);
            AppendU32(orphan_stream, 0x80U);
            AppendVifCode(orphan_stream, 0x6AU, 3U);
            for (int k = 0; k < 3; ++k)
            {
                AppendU8(orphan_stream, 10U);
                AppendU8(orphan_stream, 20U);
                AppendU8(orphan_stream, 30U);
            }
            Pad4(orphan_stream);
            AppendVifCode(orphan_stream, 0x65U, 3U);
            for (int k = 0; k < 3; ++k)
            {
                AppendS16(orphan_stream, 100);
                AppendS16(orphan_stream, 200);
            }
            // Followed by a valid framed batch (non-zero anchors, resets STROW) with (255, 128, 0) colors.
            AppendBatch(orphan_stream, -2.0F, -2.0F, -2.0F, 4.0F, 4.0F, 4.0F, 3U, true);
            const auto decoded_orphan = omega::retail::DecodeVumVisualGeometryBatches(orphan_stream);
            Check(decoded_orphan.has_value() && decoded_orphan->meshes.size() == 1U &&
                      decoded_orphan->meshes[0].colors.size() == 3U &&
                      Near(decoded_orphan->meshes[0].colors[0].x, 1.0F) &&
                      Near(decoded_orphan->meshes[0].colors[0].y, 0.502F) &&
                      Near(decoded_orphan->meshes[0].colors[0].z, 0.0F),
                  "orphan pre-anchor V3-8/V2-16 packets are cleared on next V4-32 batch start");
        }

        // Malformed full VUM failure keeps CheckError invariant (no byte_offset disclosed).
        auto bad_magic = vum;
        bad_magic[0] = std::byte{'X'};
        CheckError(omega::retail::DecodeVumVisualGeometry(bad_magic),
                   omega::asset::DecodeErrorCode::Malformed,
                   "DecodeVumVisualGeometry rejects malformed VUM without disclosing byte_offset");
    }

    TestHeaderStripBreakSubStripDecoding();
    {
        // GS blend hint (PRIM.ABE + middle-payload ALPHA_1 0x42) and PRIM.FGE fog-enable checks.
        constexpr std::array<std::uint32_t, 12> kSingleStripSlots{
            2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U};
        constexpr std::uint32_t kMarker4 = 0x8004U;
        constexpr std::uint32_t kGifHiFge = 1U << 20U; // bit 52
        constexpr std::uint32_t kGifHiAbe = 1U << 21U; // bit 53

        auto make_batch = [&](const std::uint32_t gif_hi) {
            auto b = BuildUsn1StripSlotBatch(4U, kSingleStripSlots, kMarker4, true);
            // VIF code (4B) + 84B into 6-qw V4-32 header -> offset 88 is gif_hi.
            WriteU32At(b, 88U, gif_hi);
            return b;
        };

        std::vector<std::byte> payload;
        // 16B DMA-END prefix
        AppendU32(payload, 0x70000000U);
        AppendU32(payload, 0U);
        AppendU32(payload, 0U);
        AppendU32(payload, 0U);
        const auto b0 = make_batch(kGifHiFge);              // ABE=0, FGE=1 -> OpaqueCutout + fog
        payload.insert(payload.end(), b0.begin(), b0.end());
        Pad16(payload);
        const auto span1_rel = static_cast<std::uint32_t>(payload.size());
        const auto b1 = make_batch(kGifHiAbe | kGifHiFge);  // ABE=1, FGE=1 -> resolved from ALPHA_1
        payload.insert(payload.end(), b1.begin(), b1.end());
        Pad16(payload);
        const auto b2 = make_batch(kGifHiAbe);              // ABE=1, FGE=0 -> resolved from ALPHA_1, no fog
        payload.insert(payload.end(), b2.begin(), b2.end());
        Pad16(payload);

        // Without ALPHA_1 in Q1 middle_payload: ABE=1 defaults to AlphaBlend, ABE=0 is OpaqueCutout.
        const auto vum_default = BuildSyntheticTwoSpanVum(payload, span1_rel, 0U, 1U, std::nullopt);
        const auto res_default = omega::retail::DecodeVumVisualGeometry(vum_default);
        Check(res_default.has_value() && res_default->meshes.size() == 3U &&
                  res_default->meshes[0].blend_hint == omega::retail::VumBlendHint::OpaqueCutout &&
                  res_default->meshes[0].gs_fog_enabled &&
                  res_default->meshes[1].blend_hint == omega::retail::VumBlendHint::AlphaBlend &&
                  res_default->meshes[1].gs_fog_enabled &&
                  res_default->meshes[2].blend_hint == omega::retail::VumBlendHint::AlphaBlend &&
                  !res_default->meshes[2].gs_fog_enabled,
              "GIFtag PRIM.ABE/FGE resolve OpaqueCutout/default AlphaBlend and gs_fog_enabled");

        // Inject ALPHA_1 A+D register at Q1 middle span offset +0x20 (544 + 32 = 576).
        auto test_alpha = [&](const std::uint32_t alpha_low,
                              const omega::retail::VumBlendHint expected_hint,
                              const std::string_view label) {
            auto vum = vum_default;
            WriteU32At(vum, 576U, alpha_low);
            WriteU32At(vum, 580U, 0U);
            WriteU32At(vum, 584U, 0x42U);
            WriteU32At(vum, 588U, 0U);
            const auto res = omega::retail::DecodeVumVisualGeometry(vum);
            Check(res.has_value() && res->meshes.size() == 3U &&
                      res->meshes[0].blend_hint == omega::retail::VumBlendHint::OpaqueCutout &&
                      res->meshes[1].blend_hint == expected_hint &&
                      res->meshes[2].blend_hint == expected_hint,
                  label);
        };
        test_alpha(0x44U, omega::retail::VumBlendHint::AlphaBlend,
                   "ALPHA_1 0x44 resolves ABE=1 span to AlphaBlend while ABE=0 stays OpaqueCutout");
        test_alpha(0x68U, omega::retail::VumBlendHint::Additive,
                   "ALPHA_1 0x68 resolves ABE=1 span to Additive while ABE=0 stays OpaqueCutout");
        test_alpha(0x48U, omega::retail::VumBlendHint::Additive,
                   "ALPHA_1 0x48 (Cs*As+Cd) resolves ABE=1 span to Additive while ABE=0 stays OpaqueCutout");
        test_alpha(0x62U, omega::retail::VumBlendHint::Subtractive,
                   "ALPHA_1 0x62 resolves ABE=1 span to Subtractive while ABE=0 stays OpaqueCutout");

        // Multi-pass Q-record middle spans retain Pass 0's ALPHA_1 blend hint (matching single-pass
        // mat.name_indices[0] base albedo) rather than overwriting with Pass 1/2 reflection/detail.
        auto write_alpha_ad = [](std::vector<std::byte>& buf, const std::size_t off,
                                 const std::uint32_t low_word, const std::uint32_t high_word = 0U) {
            WriteU32At(buf, off + 0U, low_word);
            WriteU32At(buf, off + 4U, high_word);
            WriteU32At(buf, off + 8U, 0x42U);
            WriteU32At(buf, off + 12U, 0U);
        };

        // 2-layer: Pass 0 0x44 (AlphaBlend) -> Pass 1 0x68 (Additive reflection, FIX=0x20).
        {
            auto vum_2layer = vum_default;
            write_alpha_ad(vum_2layer, 576U, 0x44U, 0U);
            write_alpha_ad(vum_2layer, 592U, 0x68U, 0x20U);
            const auto res_2layer = omega::retail::DecodeVumVisualGeometry(vum_2layer);
            Check(res_2layer.has_value() && res_2layer->meshes.size() == 3U &&
                      res_2layer->meshes[0].blend_hint ==
                          omega::retail::VumBlendHint::OpaqueCutout &&
                      !res_2layer->meshes[0].gs_fixed_alpha.has_value() &&
                      !res_2layer->meshes[0].has_additive_reflection_pass &&
                      res_2layer->meshes[0].reflection_fix_alpha == 0U &&
                      !res_2layer->meshes[0].has_micro_detail_pass &&
                      !res_2layer->meshes[0].micro_detail_add_fix_alpha.has_value() &&
                      !res_2layer->meshes[0].micro_detail_sub_fix_alpha.has_value() &&
                      res_2layer->meshes[1].blend_hint ==
                          omega::retail::VumBlendHint::AlphaBlend &&
                      !res_2layer->meshes[1].gs_fixed_alpha.has_value() &&
                      res_2layer->meshes[1].has_additive_reflection_pass &&
                      res_2layer->meshes[1].reflection_fix_alpha == 0x20U &&
                      !res_2layer->meshes[1].has_micro_detail_pass &&
                      !res_2layer->meshes[1].micro_detail_add_fix_alpha.has_value() &&
                      !res_2layer->meshes[1].micro_detail_sub_fix_alpha.has_value() &&
                      res_2layer->meshes[2].blend_hint ==
                          omega::retail::VumBlendHint::AlphaBlend &&
                      res_2layer->meshes[2].has_additive_reflection_pass &&
                      res_2layer->meshes[2].reflection_fix_alpha == 0x20U &&
                      !res_2layer->meshes[2].has_micro_detail_pass,
                  "2-layer ALPHA_1 (0x44 -> 0x68) retains Pass 0 AlphaBlend and records Pass 1 reflection FIX without micro-detail");
        }

        // 3-layer: Pass 0 0x44 (AlphaBlend) -> Pass 1 0x68 (Additive) -> Pass 2 0x62 (Subtractive).
        // Balanced +0x68/-0x62 3-layer road detail/emboss pairs must clear the 2-layer [2, 11]
        // additive reflection pass while populating has_micro_detail_pass and both clamped FIX bytes.
        {
            auto vum_3layer = vum_default;
            write_alpha_ad(vum_3layer, 576U, 0x44U, 0U);
            write_alpha_ad(vum_3layer, 592U, 0x68U, 0x34U);
            write_alpha_ad(vum_3layer, 608U, 0x62U, 0x58U);
            const auto res_3layer = omega::retail::DecodeVumVisualGeometry(vum_3layer);
            Check(res_3layer.has_value() && res_3layer->meshes.size() == 3U &&
                      res_3layer->meshes[0].blend_hint ==
                          omega::retail::VumBlendHint::OpaqueCutout &&
                      !res_3layer->meshes[0].has_micro_detail_pass &&
                      !res_3layer->meshes[0].micro_detail_add_fix_alpha.has_value() &&
                      !res_3layer->meshes[0].micro_detail_sub_fix_alpha.has_value() &&
                      res_3layer->meshes[1].blend_hint ==
                          omega::retail::VumBlendHint::AlphaBlend &&
                      !res_3layer->meshes[1].has_additive_reflection_pass &&
                      res_3layer->meshes[1].reflection_fix_alpha == 0U &&
                      res_3layer->meshes[1].has_micro_detail_pass &&
                      res_3layer->meshes[1].micro_detail_add_fix_alpha ==
                          std::optional<std::uint8_t>{static_cast<std::uint8_t>(0x34U)} &&
                      res_3layer->meshes[1].micro_detail_sub_fix_alpha ==
                          std::optional<std::uint8_t>{static_cast<std::uint8_t>(0x58U)} &&
                      res_3layer->meshes[2].blend_hint ==
                          omega::retail::VumBlendHint::AlphaBlend &&
                      !res_3layer->meshes[2].has_additive_reflection_pass &&
                      res_3layer->meshes[2].reflection_fix_alpha == 0U &&
                      res_3layer->meshes[2].has_micro_detail_pass &&
                      res_3layer->meshes[2].micro_detail_add_fix_alpha ==
                          std::optional<std::uint8_t>{static_cast<std::uint8_t>(0x34U)} &&
                      res_3layer->meshes[2].micro_detail_sub_fix_alpha ==
                          std::optional<std::uint8_t>{static_cast<std::uint8_t>(0x58U)},
                  "3-layer ALPHA_1 (0x44 -> 0x68 -> 0x62) clears reflection pass and captures +0x68/-0x62 micro-detail FIX alphas");

            // Clamping >128 FIX values on both +0x68 and -0x62 passes to 128U.
            auto vum_3layer_clamp = vum_default;
            write_alpha_ad(vum_3layer_clamp, 576U, 0x44U, 0U);
            write_alpha_ad(vum_3layer_clamp, 592U, 0x68U, 0xE0U);
            write_alpha_ad(vum_3layer_clamp, 608U, 0x62U, 0xFFU);
            const auto res_3layer_clamp = omega::retail::DecodeVumVisualGeometry(vum_3layer_clamp);
            Check(res_3layer_clamp.has_value() && res_3layer_clamp->meshes.size() == 3U &&
                      !res_3layer_clamp->meshes[1].has_additive_reflection_pass &&
                      res_3layer_clamp->meshes[1].has_micro_detail_pass &&
                      res_3layer_clamp->meshes[1].micro_detail_add_fix_alpha ==
                          std::optional<std::uint8_t>{static_cast<std::uint8_t>(128U)} &&
                      res_3layer_clamp->meshes[1].micro_detail_sub_fix_alpha ==
                          std::optional<std::uint8_t>{static_cast<std::uint8_t>(128U)},
                  "3-layer ALPHA_1 (+0x68/-0x62) clamps both Pass-1 and Pass-2 FIX bytes to 128");

            // Pass 0 0x44 followed directly by 0x62 without an intermediate 0x68 does NOT set
            // has_micro_detail_pass or has_additive_reflection_pass.
            auto vum_no_add = vum_default;
            write_alpha_ad(vum_no_add, 576U, 0x44U, 0U);
            write_alpha_ad(vum_no_add, 592U, 0x62U, 0x40U);
            const auto res_no_add = omega::retail::DecodeVumVisualGeometry(vum_no_add);
            Check(res_no_add.has_value() && res_no_add->meshes.size() == 3U &&
                      !res_no_add->meshes[1].has_additive_reflection_pass &&
                      !res_no_add->meshes[1].has_micro_detail_pass &&
                      !res_no_add->meshes[1].micro_detail_add_fix_alpha.has_value() &&
                      !res_no_add->meshes[1].micro_detail_sub_fix_alpha.has_value(),
                  "ALPHA_1 (0x44 -> 0x62) without preceding Pass-1 0x68 leaves micro-detail unset");
        }

        // Pass 0 0x64 fixed-alpha glass/lanterns: extracts clamped FIX (0..128) on ABE=1 spans,
        // leaves ABE=0 batches without gs_fixed_alpha, and supports Pass 1+ 0x68 reflection coat.
        {
            auto vum_fixed64 = vum_default;
            write_alpha_ad(vum_fixed64, 576U, 0x64U, 0x4CU);
            write_alpha_ad(vum_fixed64, 592U, 0x68U, 0xE0U); // > 128 clamps to 128
            const auto res_64 = omega::retail::DecodeVumVisualGeometry(vum_fixed64);
            Check(res_64.has_value() && res_64->meshes.size() == 3U &&
                      res_64->meshes[0].blend_hint ==
                          omega::retail::VumBlendHint::OpaqueCutout &&
                      !res_64->meshes[0].gs_fixed_alpha.has_value() &&
                      res_64->meshes[1].blend_hint ==
                          omega::retail::VumBlendHint::AlphaBlend &&
                      res_64->meshes[1].gs_fixed_alpha ==
                          std::optional<std::uint8_t>{std::uint8_t{0x4CU}} &&
                      res_64->meshes[1].has_additive_reflection_pass &&
                      res_64->meshes[1].reflection_fix_alpha == 128U &&
                      res_64->meshes[2].gs_fixed_alpha ==
                          std::optional<std::uint8_t>{std::uint8_t{0x4CU}} &&
                      res_64->meshes[2].has_additive_reflection_pass &&
                      res_64->meshes[2].reflection_fix_alpha == 128U,
                  "ALPHA_1 0x64 extracts gs_fixed_alpha on ABE=1 only and clamps Pass 1 0x68 FIX to 128");

            // ABE=0 batch inside Q1's grouped 0x64 + 0x68 span keeps OpaqueCutout with
            // gs_fixed_alpha == std::nullopt while still recording Pass 1+ 0x68 reflection.
            std::vector<std::byte> payload_q1_abe0;
            AppendU32(payload_q1_abe0, 0x70000000U);
            AppendU32(payload_q1_abe0, 0U);
            AppendU32(payload_q1_abe0, 0U);
            AppendU32(payload_q1_abe0, 0U);
            payload_q1_abe0.insert(payload_q1_abe0.end(), b0.begin(), b0.end());
            Pad16(payload_q1_abe0);
            const auto abe0_span1_rel = static_cast<std::uint32_t>(payload_q1_abe0.size());
            payload_q1_abe0.insert(payload_q1_abe0.end(), b0.begin(), b0.end()); // ABE=0 in Q1
            Pad16(payload_q1_abe0);
            auto vum_q1_abe0 =
                BuildSyntheticTwoSpanVum(payload_q1_abe0, abe0_span1_rel, 0U, 1U, std::nullopt);
            write_alpha_ad(vum_q1_abe0, 576U, 0x64U, 0x40U);
            write_alpha_ad(vum_q1_abe0, 592U, 0x68U, 0x20U);
            const auto res_q1_abe0 = omega::retail::DecodeVumVisualGeometry(vum_q1_abe0);
            Check(res_q1_abe0.has_value() && res_q1_abe0->meshes.size() == 2U &&
                      res_q1_abe0->meshes[1].blend_hint ==
                          omega::retail::VumBlendHint::OpaqueCutout &&
                      !res_q1_abe0->meshes[1].gs_fixed_alpha.has_value() &&
                      res_q1_abe0->meshes[1].has_additive_reflection_pass &&
                      res_q1_abe0->meshes[1].reflection_fix_alpha == 0x20U,
                  "ABE=0 batch inside 0x64+0x68 span stays OpaqueCutout without gs_fixed_alpha");

            auto vum_64_clamp = vum_default;
            write_alpha_ad(vum_64_clamp, 576U, 0x64U, 0xFFU);
            const auto res_64_clamp = omega::retail::DecodeVumVisualGeometry(vum_64_clamp);
            Check(res_64_clamp.has_value() && res_64_clamp->meshes.size() == 3U &&
                      res_64_clamp->meshes[1].gs_fixed_alpha ==
                          std::optional<std::uint8_t>{std::uint8_t{128U}} &&
                      !res_64_clamp->meshes[1].has_additive_reflection_pass,
                  "ALPHA_1 0x64 clamps Pass-0 gs_fixed_alpha to 128 without spurious reflection flag");

            auto vum_single_68 = vum_default;
            write_alpha_ad(vum_single_68, 576U, 0x68U, 0x40U);
            const auto res_single_68 = omega::retail::DecodeVumVisualGeometry(vum_single_68);
            Check(res_single_68.has_value() && res_single_68->meshes.size() == 3U &&
                      res_single_68->meshes[1].blend_hint ==
                          omega::retail::VumBlendHint::Additive &&
                      !res_single_68->meshes[1].gs_fixed_alpha.has_value() &&
                      !res_single_68->meshes[1].has_additive_reflection_pass,
                  "Single-pass Pass-0 0x68 Additive does not set secondary has_additive_reflection_pass");
        }
    }

    if (failures != 0)
    {
        std::cerr << failures << " vum visual geometry decoder test(s) failed\n";
        return 1;
    }
    std::cout << "vum visual geometry decoder tests passed\n";
    return 0;
}
