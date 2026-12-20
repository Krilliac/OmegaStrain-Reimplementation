#include "omega/asset/interchange_exporters.h"
#include "omega/retail/skel_animation_decoder.h"
#include "omega/retail/skm_visual_mesh_decoder.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{
using namespace omega;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

void PushU8(std::vector<std::byte>& out, const std::uint8_t v)
{
    out.push_back(static_cast<std::byte>(v));
}

void PushU16(std::vector<std::byte>& out, const std::uint16_t v)
{
    PushU8(out, static_cast<std::uint8_t>(v & 0xFFU));
    PushU8(out, static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
}

void PushU32(std::vector<std::byte>& out, const std::uint32_t v)
{
    PushU8(out, static_cast<std::uint8_t>(v & 0xFFU));
    PushU8(out, static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    PushU8(out, static_cast<std::uint8_t>((v >> 16U) & 0xFFU));
    PushU8(out, static_cast<std::uint8_t>((v >> 24U) & 0xFFU));
}

void PushF32(std::vector<std::byte>& out, const float v)
{
    PushU32(out, std::bit_cast<std::uint32_t>(v));
}

void PushVif(std::vector<std::byte>& out, const std::uint8_t cmd, const std::uint8_t num,
             const std::uint16_t imm)
{
    PushU32(out, static_cast<std::uint32_t>(imm) | (static_cast<std::uint32_t>(num) << 16U) |
                     (static_cast<std::uint32_t>(cmd) << 24U));
}

struct SynthVertex final
{
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::int16_t z = 0;
    std::int16_t nx = 0;
    std::int16_t ny = 256;
    std::int16_t nz = 0;
    std::int16_t u = 0;
    std::int16_t v = 0;
};

struct SynthSubBatch final
{
    std::uint16_t start_vert = 0U;
    std::uint16_t count = 0U;
    std::uint16_t vu1_reg = 133U; // bone 0
    std::uint16_t weight_flag = 0U;
};

[[nodiscard]] std::vector<std::byte> BuildSkmChunkPayload(
    const bool include_model_header,
    const std::vector<SynthSubBatch>& subs,
    const std::vector<SynthVertex>& verts,
    const std::vector<float>& blend_weights,
    const std::vector<std::uint8_t>& strip_bytes)
{
    std::vector<std::byte> chunk;
    if (include_model_header)
    {
        // UNPACK V4-32 (cmd=0x6C, n=1, addr=117)
        PushVif(chunk, 0x6CU, 1U, 117U);
        PushF32(chunk, 0.0F);
        PushF32(chunk, 1.0F);
        PushF32(chunk, -1.0F);
        PushF32(chunk, 16.0F);
    }

    // Sub-batch header: UNPACK V4-16 (cmd=0x6D, usn=1 -> 0x4000, addr=104-cnt, n=cnt)
    const auto cnt = static_cast<std::uint8_t>(subs.size() + 1U);
    PushVif(chunk, 0x6DU, cnt, static_cast<std::uint16_t>(0x4000U | (104U - cnt)));
    for (const SynthSubBatch& sb : subs)
    {
        PushU16(chunk, sb.start_vert);
        PushU16(chunk, sb.count);
        PushU16(chunk, sb.vu1_reg);
        PushU16(chunk, sb.weight_flag);
    }
    PushU16(chunk, static_cast<std::uint16_t>(verts.size()));
    PushU16(chunk, static_cast<std::uint16_t>(strip_bytes.size()));
    PushU16(chunk, 1U);
    PushU16(chunk, 3U);

    // STMOD 1 + UNPACK V4-16 (usn=1, addr=4, n=2*verts.size())
    PushVif(chunk, 0x05U, 0U, 1U);
    PushVif(chunk, 0x6DU, static_cast<std::uint8_t>(verts.size() * 2U), 0x4004U);
    for (const SynthVertex& vt : verts)
    {
        PushU16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(vt.x) + 32768));
        PushU16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(vt.y) + 32768));
        PushU16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(vt.z) + 32768));
        PushU16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(vt.nz) + 32768));
        PushU16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(vt.u) + 32768));
        PushU16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(vt.v) + 32768));
        PushU16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(vt.nx) + 32768));
        PushU16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(vt.ny) + 32768));
    }

    // STMOD 0 + optional V4-32 weights
    PushVif(chunk, 0x05U, 0U, 0U);
    if (!blend_weights.empty())
    {
        const std::size_t qw = (blend_weights.size() + 3U) / 4U;
        PushVif(chunk, 0x6CU, static_cast<std::uint8_t>(qw),
                static_cast<std::uint16_t>(4U + verts.size() * 2U));
        for (std::size_t i = 0U; i < qw * 4U; ++i)
            PushF32(chunk, i < blend_weights.size() ? blend_weights[i] : 0.0F);
    }

    // UNPACK V4-8 (cmd=0x6E, usn=0) strip stream
    const std::size_t strip_qw = (strip_bytes.size() + 3U) / 4U;
    PushVif(chunk, 0x6EU, static_cast<std::uint8_t>(strip_qw), 80U);
    for (std::size_t i = 0U; i < strip_qw * 4U; ++i)
        PushU8(chunk, i < strip_bytes.size() ? strip_bytes[i] : 0U);

    // MSCAL 0x14 + 16-byte pad with NOPs
    PushVif(chunk, 0x14U, 0U, 0U);
    while ((chunk.size() % 16U) != 0U || chunk.size() < 64U)
        PushU32(chunk, 0U);
    return chunk;
}

[[nodiscard]] std::vector<std::byte> BuildSyntheticSkm(
    const std::vector<std::pair<std::uint8_t, std::vector<std::byte>>>& chunks)
{
    std::vector<std::byte> out;
    PushU8(out, static_cast<std::uint8_t>(chunks.size()));
    PushU8(out, 3U); // format version 3
    for (const auto& [sec, payload] : chunks)
    {
        PushU8(out, static_cast<std::uint8_t>(payload.size() / 16U));
        PushU8(out, sec);
    }
    while ((out.size() % 16U) != 0U)
        PushU8(out, 0U);
    for (const auto& [sec, payload] : chunks)
    {
        (void)sec;
        out.insert(out.end(), payload.begin(), payload.end());
    }
    return out;
}

[[nodiscard]] std::vector<std::byte> BuildSyntheticSkel(const std::uint32_t bone_count)
{
    std::vector<std::byte> out;
    PushU32(out, bone_count);
    PushU32(out, 0U);
    PushU32(out, 0U);
    PushU32(out, 0U);
    for (std::uint32_t i = 0U; i < bone_count; ++i)
    {
        const std::int8_t parent = (i == 0U) ? static_cast<std::int8_t>(-1)
                                             : static_cast<std::int8_t>(i - 1U);
        PushU8(out, static_cast<std::uint8_t>(parent));
        PushU8(out, static_cast<std::uint8_t>(i));
        PushU8(out, 0U);
        PushU8(out, 0U);
        PushU32(out, 0U);
        PushF32(out, 0.0F);
        PushF32(out, i == 0U ? 0.0F : 0.1F);
        PushF32(out, 0.0F);
        PushF32(out, 0.0F);
        PushF32(out, 0.0F);
        PushF32(out, 0.0F);
    }
    return out;
}

[[nodiscard]] std::vector<std::byte> BuildSyntheticBon(const std::size_t total_bytes)
{
    std::vector<std::byte> out;
    out.reserve(total_bytes);
    for (std::uint32_t i = 0U; i < retail::kBonExpectedBoneCount; ++i)
    {
        PushF32(out, 1.0F);
        PushF32(out, 1.0F + static_cast<float>(i) * 0.01F);
        PushF32(out, 1.0F);
        PushF32(out, 1.0F);
    }
    while (out.size() < total_bytes)
        PushU8(out, 0U);
    return out;
}

[[nodiscard]] std::vector<std::byte> BuildSyntheticSka(
    const std::uint32_t frame_count, const std::uint32_t words_per_frame,
    const std::uint32_t bone_mask, const float dt, const bool bad_quat = false)
{
    std::vector<std::byte> out(112U, std::byte{0});
    auto set_u32 = [&](const std::size_t off, const std::uint32_t v) {
        out[off + 0U] = static_cast<std::byte>(v & 0xFFU);
        out[off + 1U] = static_cast<std::byte>((v >> 8U) & 0xFFU);
        out[off + 2U] = static_cast<std::byte>((v >> 16U) & 0xFFU);
        out[off + 3U] = static_cast<std::byte>((v >> 24U) & 0xFFU);
    };
    // For w08==56, InspectSkaContainer requires w10==0 (counted_group_count = w04 + 1).
    const std::uint32_t w10 = (words_per_frame == 56U) ? 0U : 1U;
    const std::uint32_t w04 = (w10 == 0U && frame_count > 0U) ? (frame_count - 1U) : frame_count;
    set_u32(0U, 3U);
    set_u32(4U, w04);
    set_u32(8U, words_per_frame);
    set_u32(12U, std::bit_cast<std::uint32_t>(dt));
    set_u32(16U, w10);
    set_u32(32U, bone_mask);

    std::uint32_t active_bones = 0U;
    for (std::uint32_t b = 0U; b < 32U; ++b)
    {
        if ((bone_mask & (1U << b)) != 0U)
            ++active_bones;
    }
    const std::uint32_t extra_root_words = words_per_frame - 4U - active_bones * 4U;

    const float s45 = 0.70710678F;
    for (std::uint32_t f = 0U; f < frame_count; ++f)
    {
        PushF32(out, static_cast<float>(f) * 0.25F);
        PushF32(out, 1.0F);
        PushF32(out, 0.0F);
        PushF32(out, 0.0F);
        for (std::uint32_t ew = 0U; ew < extra_root_words; ++ew)
            PushF32(out, 0.05F);
        for (std::uint32_t q = 0U; q < active_bones; ++q)
        {
            if (bad_quat && f == 0U && q == 0U)
            {
                PushF32(out, 2.5F);
                PushF32(out, 0.0F);
                PushF32(out, 0.0F);
                PushF32(out, 0.0F);
            }
            else if ((f & 1U) == 0U)
            {
                PushF32(out, 0.0F);
                PushF32(out, 0.0F);
                PushF32(out, 0.0F);
                PushF32(out, 1.0F);
            }
            else
            {
                PushF32(out, 0.0F);
                PushF32(out, s45);
                PushF32(out, 0.0F);
                PushF32(out, s45);
            }
        }
    }
    while ((out.size() % 16U) != 0U)
        PushU8(out, 0U);
    return out;
}

void TestSkmVisualMeshDecoder()
{
    // Two chunks using the 38-slot VU1 cache:
    // Chunk 0 writes 4 vertices to slots 0..3 (bone 0 -> reg 133), emitting 2 triangles (quad).
    // Chunk 1 writes 2 vertices to slots 4..5 (bones 1 & 2 -> regs 140, 147 + blend weights) and
    // references cached slot 2 from chunk 0 + new slots 4, 5 to stitch 1 cross-chunk triangle!
    const std::vector<SynthVertex> c0_verts{
        {.x = 0, .y = 0, .z = 0, .nx = 0, .ny = 256, .nz = 0, .u = 0, .v = 0},
        {.x = 256, .y = 0, .z = 0, .nx = 0, .ny = 256, .nz = 0, .u = 256, .v = 0},
        {.x = 0, .y = 256, .z = 0, .nx = 0, .ny = 256, .nz = 0, .u = 0, .v = 256},
        {.x = 256, .y = 256, .z = 0, .nx = 0, .ny = 256, .nz = 0, .u = 256, .v = 256},
    };
    const std::vector<std::uint8_t> c0_strip{0x80U, 0x81U, 0x02U, 0x03U};
    const auto c0_payload = BuildSkmChunkPayload(
        true, {SynthSubBatch{.start_vert = 0U, .count = 4U, .vu1_reg = 133U, .weight_flag = 0U}},
        c0_verts, {}, c0_strip);

    const std::vector<SynthVertex> c1_verts{
        {.x = 512, .y = 0, .z = 0, .nx = 256, .ny = 0, .nz = 0, .u = -128, .v = 64},
        {.x = 512, .y = 256, .z = 0, .nx = 256, .ny = 0, .nz = 0, .u = 384, .v = 4096},
    };
    const std::vector<std::uint8_t> c1_strip{0x82U, 0x84U, 0x05U};
    // Retail V4-32 blend weights are stored in REVERSE sub-batch order (N-1..0), each padded
    // to a 4-float qword boundary, regardless of sub-batch col3 (`weight_flag == 0`).
    const auto c1_payload = BuildSkmChunkPayload(
        false,
        {
            SynthSubBatch{.start_vert = 4U, .count = 2U, .vu1_reg = 140U, .weight_flag = 0U},
            SynthSubBatch{.start_vert = 4U, .count = 2U, .vu1_reg = 147U, .weight_flag = 0U},
        },
        c1_verts, {0.25F, 0.4F, 0.0F, 0.0F, 0.75F, 0.6F, 0.0F, 0.0F}, c1_strip);

    const auto skm_bytes = BuildSyntheticSkm({
        {std::uint8_t{4U}, c0_payload},
        {std::uint8_t{2U}, c1_payload},
    });
    const auto decoded = retail::DecodeSkmVisualMesh(skm_bytes);
    Check(decoded.has_value(), "synthetic 2-chunk SKM decodes cleanly");
    if (decoded)
    {
        Check(decoded->chunk_count == 2U && decoded->vertex_count == 6U &&
                  decoded->triangle_count == 3U && decoded->positions.size() == 6U &&
                  decoded->normals.size() == 6U && decoded->uvs.size() == 6U &&
                  decoded->skin_influences.size() == 6U && decoded->has_model_header_qword &&
                  decoded->model_header_qword[3] == 16.0F,
            "SKM decode produces exact vertex/triangle/header counts across cached chunks");
        Check(decoded->positions[1] == asset::Float3IR{1.0F, 0.0F, 0.0F} &&
                  decoded->positions[4] == asset::Float3IR{2.0F, 0.0F, 0.0F} &&
                  decoded->uvs.size() == 6U &&
                  decoded->uvs[1] == std::array<float, 2>{1.0F, 0.0F} &&
                  decoded->uvs[2] == std::array<float, 2>{0.0F, 1.0F} &&
                  decoded->uvs[3] == std::array<float, 2>{1.0F, 1.0F},
            "SKM positions and UVs span one unit at 256 fixed-point steps");
        Check(decoded->uvs.size() == 6U &&
                  decoded->uvs[4] == std::array<float, 2>{-0.5F, 0.25F} &&
                  decoded->uvs[5] == std::array<float, 2>{1.5F, 16.0F},
            "SKM preserves signed fractions and tiling across the next chunk");
        Check(decoded->skin_influences[4].used_influences == 2U &&
                  decoded->skin_influences[4].joint_indices[0] == 2U &&
                  decoded->skin_influences[4].joint_indices[1] == 1U &&
                  std::fabs(decoded->skin_influences[4].weights[0] - 0.25F) < 1e-4F &&
                  std::fabs(decoded->skin_influences[4].weights[1] - 0.75F) < 1e-4F &&
                  decoded->skin_influences[5].used_influences == 2U &&
                  std::fabs(decoded->skin_influences[5].weights[0] - 0.40F) < 1e-4F &&
                  std::fabs(decoded->skin_influences[5].weights[1] - 0.60F) < 1e-4F,
            "SKM reverse-ordered 4-float-padded weights decode even when weight_flag == 0");
    }

    // Regression: 3-vertex sub-batches padded to 4 floats, zero-weight skipping, and all-zero
    // vertex falling back cleanly to root bone 0 with weight 1.0.
    {
        const std::vector<SynthVertex> w_verts{
            {.x = 0, .y = 0, .z = 0},
            {.x = 256, .y = 0, .z = 0},
            {.x = 0, .y = 256, .z = 0},
        };
        // Sub-batch 1 (bone 3, reg 154) weights: [0.0, 0.2, 0.0] + pad 0.0
        // Sub-batch 0 (bone 1, reg 140) weights: [1.0, 0.8, 0.0] + pad 0.0
        // Vertex 0: bone 1 only (bone 3 weight 0.0 skipped!)
        // Vertex 1: bone 3 (0.2) + bone 1 (0.8)
        // Vertex 2: all weights 0.0 -> falls back to root bone 0 (weight 1.0)
        const auto w_chunk = BuildSkmChunkPayload(
            true,
            {
                SynthSubBatch{.start_vert = 0U, .count = 3U, .vu1_reg = 140U, .weight_flag = 0U},
                SynthSubBatch{.start_vert = 0U, .count = 3U, .vu1_reg = 154U, .weight_flag = 0U},
            },
            w_verts, {0.0F, 0.2F, 0.0F, 0.0F, 1.0F, 0.8F, 0.0F, 0.0F}, {0x80U, 0x81U, 0x02U});
        const auto w_skm = BuildSyntheticSkm({{std::uint8_t{3U}, w_chunk}});
        const auto w_dec = retail::DecodeSkmVisualMesh(w_skm);
        Check(w_dec.has_value() && w_dec->skin_influences.size() == 3U,
            "SKM reverse 4-float-padded zero-weight regression decodes cleanly");
        if (w_dec && w_dec->skin_influences.size() == 3U)
        {
            const auto& i0 = w_dec->skin_influences[0];
            const auto& i1 = w_dec->skin_influences[1];
            const auto& i2 = w_dec->skin_influences[2];
            Check(i0.used_influences == 1U && i0.joint_indices[0] == 1U &&
                      std::fabs(i0.weights[0] - 1.0F) < 1e-4F,
                "SKM skips zero-weight sub-batch entry instead of assigning 1.0");
            Check(i1.used_influences == 2U && i1.joint_indices[0] == 3U &&
                      i1.joint_indices[1] == 1U && std::fabs(i1.weights[0] - 0.2F) < 1e-4F &&
                      std::fabs(i1.weights[1] - 0.8F) < 1e-4F,
                "SKM advances 3-vertex sub-batch weight cursor by 4-float qword boundary");
            Check(i2.used_influences == 1U && i2.joint_indices[0] == 0U &&
                      std::fabs(i2.weights[0] - 1.0F) < 1e-4F,
                "SKM vertex with all-zero weights falls back to root bone 0 with weight 1.0");
        }
    }

    // Reject unpopulated VU1 slot reference.
    {
        const auto bad_chunk = BuildSkmChunkPayload(
            true, {SynthSubBatch{.start_vert = 0U, .count = 4U, .vu1_reg = 133U}}, c0_verts, {},
            {0x80U, 0x81U, 0x0FU}); // slot 15 never populated
        const auto bad_skm = BuildSyntheticSkm({{std::uint8_t{4U}, bad_chunk}});
        const auto res = retail::DecodeSkmVisualMesh(bad_skm);
        Check(!res && res.error().code == asset::DecodeErrorCode::Malformed,
            "SKM rejects strip referencing unpopulated VU1 vertex slot");
    }

    // Tight DecodeLimits rejected fail-closed.
    {
        asset::DecodeLimits tight{};
        tight.maximum_items = 2U;
        const auto res = retail::DecodeSkmVisualMesh(skm_bytes, tight);
        Check(!res && res.error().code == asset::DecodeErrorCode::LimitExceeded,
            "SKM enforces tight DecodeLimits::maximum_items");
    }
}

void TestSkelBonSklSkaDecodersAndGlbRoundTrip()
{
    // 1. .SKEL decoder
    const auto skel_bytes = BuildSyntheticSkel(21U);
    const auto skel = retail::DecodeSkelSkeleton(skel_bytes);
    Check(skel.has_value() && skel->skeleton.joints.size() == 21U &&
              skel->mirror_bones.size() == 21U &&
              !skel->skeleton.joints[0].parent_index.has_value() &&
              skel->skeleton.joints[1].parent_index == std::optional<std::uint32_t>{0U} &&
              std::fabs(skel->skeleton.joints[1].local_bind_transform.row_major[7] - 0.1F) < 1e-5F,
        "DecodeSkelSkeleton decodes 21-bone hierarchy and bind offsets");
    {
        auto cyclic = skel_bytes;
        cyclic[16U + 0U] = std::byte{1}; // bone 0 parent = 1 (cyclic / out-of-order)
        const auto res = retail::DecodeSkelSkeleton(cyclic);
        Check(!res && res.error().code == asset::DecodeErrorCode::Malformed,
            "DecodeSkelSkeleton rejects cyclic / non-topological parent index");
    }
    {
        auto bad_tail = skel_bytes;
        bad_tail.push_back(std::byte{1});
        const auto res = retail::DecodeSkelSkeleton(bad_tail);
        Check(!res && res.error().code == asset::DecodeErrorCode::Malformed,
            "DecodeSkelSkeleton rejects non-zero trailing bytes");
    }

    // 2. .BON decoder (exact 336B and 2048B zero-padded)
    {
        const auto bon336 = retail::DecodeBonScales(BuildSyntheticBon(336U));
        const auto bon2048 = retail::DecodeBonScales(BuildSyntheticBon(2048U));
        Check(bon336.has_value() && bon336->bone_scales.size() == 21U &&
                  bon2048.has_value() && *bon2048 == *bon336,
            "DecodeBonScales decodes exact 336B and sector-padded 2048B files identically");

        auto bad_bon = BuildSyntheticBon(2048U);
        bad_bon.back() = std::byte{0x42};
        const auto res = retail::DecodeBonScales(bad_bon);
        Check(!res && res.error().code == asset::DecodeErrorCode::Malformed,
            "DecodeBonScales rejects non-zero trailing padding");
    }

    // 3. .SKL manifest decoder
    {
        const std::string skl_text =
            "AGENT_BON\r\n"
            "PRESET_A\r\n"
            "SHADOW_BODY\r\n"
            "HUMANOID.SKEL\r\n"
            "HEAD_PART\r\n"
            "HEAD_TEX\r\n"
            "TORSO_PART\r\n"
            "TORSO_TEX\r\n"
            "LEGS_PART\r\n"
            "LEGS_TEX\r\n"
            "TRAIL_FLAG\r\n";
        std::vector<std::byte> skl_bytes;
        for (const char ch : skl_text)
            skl_bytes.push_back(static_cast<std::byte>(ch));
        const auto man = retail::DecodeSklManifest(skl_bytes);
        Check(man.has_value() && man->bon_stem == "AGENT_BON" && man->preset_token == "PRESET_A" &&
                  man->shadow_skm == "SHADOW_BODY" && man->skel_filename == "HUMANOID.SKEL" &&
                  man->parts.size() == 3U && man->parts[0].skm_name == "HEAD_PART" &&
                  man->parts[0].tdx_name == "HEAD_TEX" &&
                  man->trailing_token == std::optional<std::string>{"TRAIL_FLAG"},
            "DecodeSklManifest parses header, paired (skm, tdx) bindings, and odd trailing token");

        asset::DecodeLimits tight_str{};
        tight_str.maximum_string_bytes = 5U;
        const auto res = retail::DecodeSklManifest(skl_bytes, tight_str);
        Check(!res && res.error().code == asset::DecodeErrorCode::LimitExceeded,
            "DecodeSklManifest enforces maximum_string_bytes");
    }

    // 4. .SKA decoder (w08=88 [21 bones], w08=56 [13 bones], w08=92 [2 root vec4 + 21 bones])
    const auto ska88 = retail::DecodeSkaAnimation(
        BuildSyntheticSka(4U, 88U, 0x1FFFFFU, 1.0F / 30.0F));
    const auto ska56 = retail::DecodeSkaAnimation(
        BuildSyntheticSka(4U, 56U, 0x1EE725U, 1.0F / 30.0F));
    const auto ska92 = retail::DecodeSkaAnimation(
        BuildSyntheticSka(4U, 92U, 0x1FFFFFU, 1.0F / 60.0F));
    Check(ska88.has_value() && ska88->frames.size() == 4U && ska88->bone_channel_count == 21U &&
              ska88->active_bone_indices.size() == 21U,
        "DecodeSkaAnimation decodes 21-bone w08=88 clip");
    Check(ska56.has_value() && ska56->frames.size() == 4U && ska56->bone_channel_count == 13U &&
              ska56->active_bone_indices.size() == 13U,
        "DecodeSkaAnimation decodes 13-bone masked w08=56 clip");
    Check(ska92.has_value() && ska92->frames.size() == 4U && ska92->bone_channel_count == 21U,
        "DecodeSkaAnimation decodes dual-root-vec4 w08=92 clip");

    {
        const auto bad_q = retail::DecodeSkaAnimation(
            BuildSyntheticSka(4U, 88U, 0x1FFFFFU, 1.0F / 30.0F, /*bad_quat=*/true));
        Check(!bad_q && bad_q.error().code == asset::DecodeErrorCode::Malformed,
            "DecodeSkaAnimation rejects unnormalized bone quaternion");
    }
    {
        const auto bad_dt = retail::DecodeSkaAnimation(
            BuildSyntheticSka(4U, 88U, 0x1FFFFFU, 0.0F));
        Check(!bad_dt && bad_dt.error().code == asset::DecodeErrorCode::Malformed,
            "DecodeSkaAnimation rejects zero frame delta-time");
    }

    // 5. End-to-end SKM + SKEL + SKA -> ModelIR + CookedAnimationClipIR -> GLB export/import round-trip!
    if (skel && ska88)
    {
        const std::vector<SynthVertex> verts{
            {.x = 0, .y = 0, .z = 0},
            {.x = 256, .y = 0, .z = 0},
            {.x = 0, .y = 256, .z = 0},
            {.x = 256, .y = 256, .z = 0},
        };
        const auto chunk = BuildSkmChunkPayload(
            true, {SynthSubBatch{.start_vert = 0U, .count = 4U, .vu1_reg = 140U}}, verts, {},
            {0x80U, 0x81U, 0x02U, 0x03U});
        const auto skm =
            retail::DecodeSkmVisualMesh(BuildSyntheticSkm({{std::uint8_t{4U}, chunk}}));
        Check(skm.has_value(), "SKM for end-to-end GLB bridge decodes");
        if (skm)
        {
            const asset::ModelIR model = retail::BuildModelIrFromSkm(*skm, skel->skeleton);
            const asset::CookedAnimationClipIR clip =
                ska88->ToCookedAnimationClipIR("synth_walk", 21U, true);
            const auto glb = asset::ExportSkinnedModelToGlb(asset::SkinnedModelGlbInput{
                .model = model,
                .animations = {clip},
            });
            Check(glb.has_value(), "SKM + SKEL + SKA exports cleanly to glTF 2.0 skinned GLB");
            if (glb)
            {
                const auto imported = asset::ImportSkinnedModelFromGlb(*glb);
                Check(imported.has_value() && imported->has_skin && imported->model == model &&
                          imported->animations.size() == 1U && imported->animations[0] == clip,
                    "SKM + SKEL + SKA round-trips identically through ExportSkinnedModelToGlb/ImportSkinnedModelFromGlb");
            }
        }
    }
}
} // namespace

int main()
{
    TestSkmVisualMeshDecoder();
    TestSkelBonSklSkaDecodersAndGlbRoundTrip();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " skm/ska/skel decoder test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_skm_ska_skel_decoder_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
