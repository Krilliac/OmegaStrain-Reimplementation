#include "omega/asset/interchange_exporters.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{
using omega::asset::CookedAnimationClipIR;
using omega::asset::CookedAnimationKeyframeIR;
using omega::asset::CookedAnimationTrackIR;
using omega::asset::ExportLimits;
using omega::asset::ExportModelToGlb;
using omega::asset::ExportMonoPcm16ToWav;
using omega::asset::ExportRgba8ToPng;
using omega::asset::ExportSkinnedModelToGlb;
using omega::asset::ExportSpatialMeshToGlb;
using omega::asset::ExportTexturedMeshToGlb;
using omega::asset::Float3IR;
using omega::asset::GlbImportLimits;
using omega::asset::ImportedTexturedGlbModel;
using omega::asset::ImportSkinnedModelFromGlb;
using omega::asset::ImportSpatialMeshFromGlb;
using omega::asset::ImportTexturedModelFromGlb;
using omega::asset::InterchangeExportErrorCode;
using omega::asset::InterchangeExportErrorCodeName;
using omega::asset::JointIR;
using omega::asset::kGlbSkinnedHardMaxAnimations;
using omega::asset::kGlbSkinnedHardMaxJoints;
using omega::asset::kIdentityMatrix4x4IR;
using omega::asset::Matrix4x4IR;
using omega::asset::ModelIR;
using omega::asset::MonoPcm16IR;
using omega::asset::SkeletonIR;
using omega::asset::SkinInfluenceIR;
using omega::asset::SkinnedModelGlbInput;
using omega::asset::SpatialElementKind;
using omega::asset::SpatialMeshIR;
using omega::asset::SpatialTriangleIR;
using omega::asset::TexturedMeshExportInput;
using omega::asset::TextureSampleEncoding;
using omega::asset::TextureTransferElementEncoding;
using omega::asset::ValidateAndReadWavMonoPcm16;
using omega::asset::ValidateGlbContainer;
using omega::asset::ValidatePngContainer;
using omega::asset::ValidateTexturedGlbContainer;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

SpatialMeshIR MakeUnitTriangleSpatialMesh()
{
    SpatialMeshIR mesh;
    mesh.vertices = {
        Float3IR{.x = -1.5F, .y = 0.0F, .z = -0.0F},
        Float3IR{.x = 2.5F, .y = 0.0F, .z = 0.0F},
        Float3IR{.x = 0.0F, .y = 3.0F, .z = 1.25F},
    };
    mesh.triangles = {
        SpatialTriangleIR{.vertex_indices = {0U, 1U, 2U}},
    };
    return mesh;
}

ModelIR MakeQuadModel()
{
    ModelIR model;
    model.mesh.positions = {
        Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.0F},
        Float3IR{.x = 1.0F, .y = 0.0F, .z = 0.0F},
        Float3IR{.x = 1.0F, .y = 1.0F, .z = 0.0F},
        Float3IR{.x = 0.0F, .y = 1.0F, .z = 0.0F},
    };
    model.mesh.triangle_indices = {0U, 1U, 2U, 0U, 2U, 3U};
    return model;
}

void TestGlbExportersAndValidation()
{
    const SpatialMeshIR spatial = MakeUnitTriangleSpatialMesh();
    const auto glb_a = ExportSpatialMeshToGlb(spatial);
    const auto glb_b = ExportSpatialMeshToGlb(spatial);
    Check(glb_a.has_value() && glb_b.has_value(), "spatial mesh exports to glb");
    if (glb_a && glb_b)
    {
        Check(*glb_a == *glb_b, "spatial mesh glb export is bit-exact deterministic");
        const auto summary = ValidateGlbContainer(*glb_a);
        Check(summary.has_value(), "exported spatial mesh glb validates cleanly");
        if (summary)
        {
            Check(summary->version == 2U && summary->total_bytes == glb_a->size() &&
                      (summary->json_chunk_bytes % 4U) == 0U &&
                      summary->bin_chunk_bytes == 3U * 12U + 3U * 4U,
                "spatial mesh glb header and chunk sizes match exact layout");
        }
        // Corrupt magic and declared length -> rejected.
        auto bad_magic = *glb_a;
        bad_magic[0] = std::byte{0x00};
        Check(!ValidateGlbContainer(bad_magic) &&
                  ValidateGlbContainer(bad_magic).error().code ==
                      InterchangeExportErrorCode::MalformedContainer,
            "glb with bad magic fails validation");
        auto truncated = std::vector<std::byte>(glb_a->begin(), glb_a->end() - 1);
        Check(!ValidateGlbContainer(truncated), "truncated glb fails validation");
    }

    const ModelIR model = MakeQuadModel();
    const auto model_glb = ExportModelToGlb(model);
    Check(model_glb.has_value(), "model exports to glb");
    if (model_glb)
    {
        const auto summary = ValidateGlbContainer(*model_glb);
        Check(summary.has_value() && summary->bin_chunk_bytes == 4U * 12U + 6U * 4U,
            "model glb validates with exact position and index byte length");
    }

    // Reject empty, non-finite, out-of-range index, incomplete triangle, and budget overrun.
    {
        SpatialMeshIR empty;
        const auto res = ExportSpatialMeshToGlb(empty);
        Check(!res && res.error().code == InterchangeExportErrorCode::EmptyInput,
            "empty spatial mesh rejected");
    }
    {
        SpatialMeshIR nan_mesh = spatial;
        nan_mesh.vertices[1].y = std::numeric_limits<float>::quiet_NaN();
        const auto res = ExportSpatialMeshToGlb(nan_mesh);
        Check(!res && res.error().code == InterchangeExportErrorCode::NonFiniteValue,
            "non-finite spatial vertex rejected");
    }
    {
        SpatialMeshIR bad_idx = spatial;
        bad_idx.triangles[0].vertex_indices[2] = 99U;
        const auto res = ExportSpatialMeshToGlb(bad_idx);
        Check(!res && res.error().code == InterchangeExportErrorCode::InvalidGeometry,
            "out-of-range vertex index rejected");
    }
    {
        ModelIR bad_mod = model;
        bad_mod.mesh.triangle_indices.pop_back();
        const auto res = ExportModelToGlb(bad_mod);
        Check(!res && res.error().code == InterchangeExportErrorCode::InvalidGeometry,
            "incomplete triangle index list rejected");
    }
    {
        ExportLimits tight{};
        tight.maximum_vertices = 2U;
        const auto res = ExportSpatialMeshToGlb(spatial, tight);
        Check(!res && res.error().code == InterchangeExportErrorCode::LimitExceeded,
            "mesh over maximum_vertices rejected");
    }
    {
        ExportLimits tight{};
        tight.maximum_output_bytes = 64U;
        const auto res = ExportSpatialMeshToGlb(spatial, tight);
        Check(!res && res.error().code == InterchangeExportErrorCode::LimitExceeded,
            "mesh over maximum_output_bytes rejected");
    }
}

void TestWavExporterAndRoundTrip()
{
    MonoPcm16IR audio;
    audio.sample_rate_hz = 22050U;
    audio.samples = {0, 1, -1, 16384, -16384, 32767, -32768, 42};

    const auto wav = ExportMonoPcm16ToWav(audio);
    Check(wav.has_value(), "mono pcm16 exports to wav");
    if (wav)
    {
        Check(wav->size() == 44U + audio.samples.size() * 2U, "wav byte size is exact");
        const auto roundtrip = ValidateAndReadWavMonoPcm16(*wav);
        Check(roundtrip.has_value(), "exported wav round-trips cleanly");
        if (roundtrip)
        {
            Check(roundtrip->sample_rate_hz == audio.sample_rate_hz &&
                      roundtrip->samples == audio.samples,
                "wav round-trip preserves sample rate and every sample bit-for-bit");
        }

        // Trailing byte and truncated buffer fail closed.
        auto trailing = *wav;
        trailing.push_back(std::byte{0});
        Check(!ValidateAndReadWavMonoPcm16(trailing), "wav with trailing byte rejected");
        auto short_wav = std::vector<std::byte>(wav->begin(), wav->end() - 2);
        Check(!ValidateAndReadWavMonoPcm16(short_wav), "truncated wav rejected");

        // Non-mono channel count rejected.
        auto stereo = *wav;
        stereo[22] = std::byte{2};
        Check(!ValidateAndReadWavMonoPcm16(stereo), "non-mono wav rejected");
    }

    // Invalid inputs and limits.
    Check(!ExportMonoPcm16ToWav(MonoPcm16IR{.sample_rate_hz = 0U, .samples = {1}}).has_value(),
        "zero sample rate rejected");
    Check(!ExportMonoPcm16ToWav(MonoPcm16IR{.sample_rate_hz = 22050U, .samples = {}}).has_value(),
        "empty sample buffer rejected");
    {
        ExportLimits tight{};
        tight.maximum_audio_samples = 4U;
        const auto res = ExportMonoPcm16ToWav(audio, tight);
        Check(!res && res.error().code == InterchangeExportErrorCode::LimitExceeded,
            "audio over maximum_audio_samples rejected");
    }
}

void TestPngExporterAndValidation()
{
    // Small 4x3 RGBA8 image.
    constexpr std::uint32_t kWidth = 4U;
    constexpr std::uint32_t kHeight = 3U;
    std::vector<std::uint8_t> rgba(kWidth * kHeight * 4U);
    for (std::size_t i = 0U; i < rgba.size(); ++i)
        rgba[i] = static_cast<std::uint8_t>((i * 37U + 11U) & 0xFFU);

    const auto png_a = ExportRgba8ToPng(kWidth, kHeight, rgba);
    const auto png_b = ExportRgba8ToPng(kWidth, kHeight, rgba);
    Check(png_a.has_value() && png_b.has_value(), "4x3 RGBA8 exports to png");
    if (png_a && png_b)
    {
        Check(*png_a == *png_b, "png export is deterministic");
        const auto summary = ValidatePngContainer(*png_a);
        Check(summary.has_value(), "exported png passes structural, CRC32, and Adler-32 validation");
        if (summary)
        {
            Check(summary->width == kWidth && summary->height == kHeight &&
                      summary->bit_depth == 8U && summary->color_type == 6U,
                "png summary matches IHDR");
        }

        // Flip one bit inside IDAT -> CRC32 mismatch.
        auto flipped = *png_a;
        flipped[45] ^= std::byte{0x01};
        const auto bad_crc = ValidatePngContainer(flipped);
        Check(!bad_crc && bad_crc.error().code == InterchangeExportErrorCode::ChecksumMismatch,
            "1-bit corruption inside PNG triggers ChecksumMismatch");

        // Trailing bytes after IEND -> rejected.
        auto trailing = *png_a;
        trailing.push_back(std::byte{0x00});
        Check(!ValidatePngContainer(trailing), "trailing bytes after IEND rejected");
    }

    // Multi-block zlib stored stream (> 65,535 raw filtered bytes): 200 x 100 = 80,100 bytes.
    {
        constexpr std::uint32_t kBigW = 200U;
        constexpr std::uint32_t kBigH = 100U;
        std::vector<std::uint8_t> big_rgba(kBigW * kBigH * 4U, 0x5AU);
        const auto big_png = ExportRgba8ToPng(kBigW, kBigH, big_rgba);
        Check(big_png.has_value(), "multi-block PNG (>64 KiB) exports cleanly");
        if (big_png)
        {
            const auto summary = ValidatePngContainer(*big_png);
            Check(summary.has_value() && summary->width == kBigW && summary->height == kBigH,
                "multi-block PNG validates across multiple deflate stored blocks");
        }
    }

    // Negative tests for Wave 3 review NIT #6: non-consecutive IDAT chunks, zlib CINFO > 7,
    // and invalid PNG scanline filter bytes (> 4).
    {
        auto crc32 = [](const std::span<const std::byte> data) {
            std::uint32_t crc = 0xFFFFFFFFU;
            for (const std::byte b : data)
            {
                crc ^= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b));
                for (unsigned bit = 0U; bit < 8U; ++bit)
                    crc = (crc >> 1U) ^ (0xEDB88320U & (0U - (crc & 1U)));
            }
            return ~crc;
        };
        auto append_be32 = [](std::vector<std::byte>& out, const std::uint32_t v) {
            out.push_back(static_cast<std::byte>((v >> 24U) & 0xFFU));
            out.push_back(static_cast<std::byte>((v >> 16U) & 0xFFU));
            out.push_back(static_cast<std::byte>((v >> 8U) & 0xFFU));
            out.push_back(static_cast<std::byte>(v & 0xFFU));
        };
        auto append_chunk = [&](std::vector<std::byte>& out, const std::string_view type,
                                const std::span<const std::byte> payload) {
            append_be32(out, static_cast<std::uint32_t>(payload.size()));
            const std::size_t start = out.size();
            for (const char ch : type)
                out.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
            out.insert(out.end(), payload.begin(), payload.end());
            append_be32(out, crc32(std::span<const std::byte>(out.data() + start, 4U + payload.size())));
        };
        auto build_1x1_png = [&](const std::uint8_t cmf, const std::uint8_t flg,
                                 const std::uint8_t filter_byte, const bool interleave_tEXt) {
            std::vector<std::byte> out{
                std::byte{0x89}, std::byte{0x50}, std::byte{0x4E}, std::byte{0x47},
                std::byte{0x0D}, std::byte{0x0A}, std::byte{0x1A}, std::byte{0x0A},
            };
            std::vector<std::byte> ihdr;
            append_be32(ihdr, 1U);
            append_be32(ihdr, 1U);
            ihdr.push_back(std::byte{8});
            ihdr.push_back(std::byte{6});
            ihdr.push_back(std::byte{0});
            ihdr.push_back(std::byte{0});
            ihdr.push_back(std::byte{0});
            append_chunk(out, "IHDR", ihdr);

            const std::array<std::uint8_t, 5U> scanline{filter_byte, 10U, 20U, 30U, 255U};
            std::uint32_t s1 = 1U;
            std::uint32_t s2 = 0U;
            for (const std::uint8_t v : scanline)
            {
                s1 = (s1 + v) % 65521U;
                s2 = (s2 + s1) % 65521U;
            }
            std::vector<std::byte> idat;
            idat.push_back(static_cast<std::byte>(cmf));
            idat.push_back(static_cast<std::byte>(flg));
            idat.push_back(std::byte{0x01}); // final stored block
            idat.push_back(std::byte{0x05});
            idat.push_back(std::byte{0x00});
            idat.push_back(std::byte{0xFA});
            idat.push_back(std::byte{0xFF});
            for (const std::uint8_t v : scanline)
                idat.push_back(static_cast<std::byte>(v));
            append_be32(idat, (s2 << 16U) | s1);

            if (interleave_tEXt)
            {
                const std::size_t mid = idat.size() / 2U;
                append_chunk(out, "IDAT", std::span<const std::byte>(idat.data(), mid));
                const std::array<std::byte, 4U> text_payload{
                    std::byte{'k'}, std::byte{0}, std::byte{'v'}, std::byte{'1'}};
                append_chunk(out, "tEXt", text_payload);
                append_chunk(
                    out, "IDAT", std::span<const std::byte>(idat.data() + mid, idat.size() - mid));
            }
            else
            {
                append_chunk(out, "IDAT", idat);
            }
            append_chunk(out, "IEND", {});
            return out;
        };

        // Control: valid 1x1 PNG crafted by the helper passes.
        Check(ValidatePngContainer(build_1x1_png(0x78U, 0x01U, 0U, false)).has_value(),
            "control 1x1 PNG passes validation");

        // 1. Interleaved non-IDAT chunk between two IDAT chunks -> MalformedContainer.
        const auto non_consecutive = ValidatePngContainer(build_1x1_png(0x78U, 0x01U, 0U, true));
        Check(!non_consecutive &&
                  non_consecutive.error().code == InterchangeExportErrorCode::MalformedContainer,
            "non-consecutive IDAT chunks rejected");

        // 2. Zlib CINFO=8 (0x88) with valid mod-31 FCHECK (0x880D % 31 == 0, FDICT=0) -> rejected.
        const auto bad_cinfo = ValidatePngContainer(build_1x1_png(0x88U, 0x0DU, 0U, false));
        Check(!bad_cinfo && bad_cinfo.error().code == InterchangeExportErrorCode::MalformedContainer,
            "zlib CINFO > 7 rejected even with valid FCHECK");

        // 3. Invalid PNG scanline filter byte (5) with valid CRC32 & Adler-32 -> rejected.
        const auto bad_filter = ValidatePngContainer(build_1x1_png(0x78U, 0x01U, 5U, false));
        Check(!bad_filter && bad_filter.error().code == InterchangeExportErrorCode::MalformedContainer,
            "out-of-range PNG scanline filter byte (>4) rejected");
    }

    // Invalid image dimensions, mismatched buffer, and budget limits.
    Check(!ExportRgba8ToPng(0U, 4U, {}).has_value(), "zero width rejected");
    Check(!ExportRgba8ToPng(4U, 0U, {}).has_value(), "zero height rejected");
    Check(!ExportRgba8ToPng(4U, 3U, std::span<const std::uint8_t>(rgba.data(), rgba.size() - 1U))
               .has_value(),
        "mismatched RGBA byte length rejected");
    {
        ExportLimits tight{};
        tight.maximum_image_dimension = 2U;
        const auto res = ExportRgba8ToPng(kWidth, kHeight, rgba, tight);
        Check(!res && res.error().code == InterchangeExportErrorCode::LimitExceeded,
            "image above maximum_image_dimension rejected");
    }
    Check(InterchangeExportErrorCodeName(InterchangeExportErrorCode::ChecksumMismatch) ==
              "checksum-mismatch",
        "error code diagnostic names are stable");
}

void TestTexturedGlbExporterAndValidation()
{
    const std::vector<Float3IR> positions{
        Float3IR{.x = 0.0F, .y = 0.0F, .z = -0.0F},
        Float3IR{.x = 2.0F, .y = 0.0F, .z = 0.0F},
        Float3IR{.x = 2.0F, .y = 2.0F, .z = 0.0F},
        Float3IR{.x = 0.0F, .y = 2.0F, .z = 0.0F},
    };
    const std::vector<std::array<float, 2>> uvs{
        {-0.0F, 0.0F},
        {1.0F, 0.0F},
        {1.0F, 1.0F},
        {0.0F, 1.0F},
    };
    const std::vector<std::uint32_t> indices{0U, 1U, 2U, 0U, 2U, 3U};

    constexpr std::uint32_t kTexW = 4U;
    constexpr std::uint32_t kTexH = 4U;
    std::vector<std::uint8_t> rgba(kTexW * kTexH * 4U);
    for (std::uint32_t y = 0U; y < kTexH; ++y)
    {
        for (std::uint32_t x = 0U; x < kTexW; ++x)
        {
            const std::size_t off = (static_cast<std::size_t>(y) * kTexW + x) * 4U;
            const bool light = ((x + y) % 2U) == 0U;
            rgba[off + 0U] = light ? 220U : 60U;
            rgba[off + 1U] = light ? 220U : 64U;
            rgba[off + 2U] = light ? 224U : 72U;
            rgba[off + 3U] = 255U;
        }
    }

    const TexturedMeshExportInput textured_in{
        .positions = positions,
        .uvs = uvs,
        .indices = indices,
        .rgba8_pixels = rgba,
        .texture_width = kTexW,
        .texture_height = kTexH,
    };

    const auto glb_a = ExportTexturedMeshToGlb(textured_in);
    const auto glb_b = ExportTexturedMeshToGlb(textured_in);
    Check(glb_a.has_value() && glb_b.has_value(), "textured mesh with PNG exports to glb");
    if (glb_a && glb_b)
    {
        Check(*glb_a == *glb_b, "textured glb export is bit-exact deterministic");
        const auto base_summary = ValidateGlbContainer(*glb_a);
        Check(base_summary.has_value(), "textured glb passes base ValidateGlbContainer");

        const auto tex_summary = ValidateTexturedGlbContainer(*glb_a);
        Check(tex_summary.has_value(), "textured glb passes ValidateTexturedGlbContainer");
        if (tex_summary)
        {
            Check(tex_summary->container.version == 2U &&
                      tex_summary->container.total_bytes == glb_a->size() &&
                      (tex_summary->container.json_chunk_bytes % 4U) == 0U &&
                      (tex_summary->container.bin_chunk_bytes % 4U) == 0U &&
                      tex_summary->vertex_count == 4U && tex_summary->index_count == 6U &&
                      tex_summary->has_texcoord_0 && tex_summary->has_embedded_png &&
                      tex_summary->embedded_png.width == kTexW &&
                      tex_summary->embedded_png.height == kTexH &&
                      tex_summary->embedded_png.bit_depth == 8U &&
                      tex_summary->embedded_png.color_type == 6U,
                "textured glb summary captures exact geometry and embedded PNG dimensions");

            // Verify embedded PNG slice inside BIN matches ExportRgba8ToPng bit-for-bit.
            const auto expected_png = ExportRgba8ToPng(kTexW, kTexH, rgba);
            Check(expected_png.has_value(), "reference PNG export succeeds");
            if (expected_png)
            {
                const std::size_t bin_data_start =
                    20U + static_cast<std::size_t>(tex_summary->container.json_chunk_bytes) + 8U;
                const std::size_t png_offset_in_bin =
                    positions.size() * 12U + uvs.size() * 8U + indices.size() * 4U;
                const std::size_t png_abs_offset = bin_data_start + png_offset_in_bin;
                Check(png_abs_offset + expected_png->size() <= glb_a->size() &&
                          std::memcmp(glb_a->data() + png_abs_offset, expected_png->data(),
                              expected_png->size()) == 0,
                    "embedded PNG bytes inside GLB BIN match ExportRgba8ToPng bit-for-bit");

                // Flip 1 bit inside embedded PNG payload -> ChecksumMismatch.
                auto bad_png_glb = *glb_a;
                bad_png_glb[png_abs_offset + 45U] ^= std::byte{0x01};
                const auto bad_png_res = ValidateTexturedGlbContainer(bad_png_glb);
                Check(!bad_png_res &&
                          bad_png_res.error().code == InterchangeExportErrorCode::ChecksumMismatch,
                    "1-bit corruption in embedded PNG fails ValidateTexturedGlbContainer");

                // Corrupt UV float to NaN inside BIN -> NonFiniteValue.
                auto nan_uv_glb = *glb_a;
                const std::uint32_t nan_bits =
                    std::bit_cast<std::uint32_t>(std::numeric_limits<float>::quiet_NaN());
                const std::size_t uv_abs_offset = bin_data_start + positions.size() * 12U;
                nan_uv_glb[uv_abs_offset + 0U] = static_cast<std::byte>(nan_bits & 0xFFU);
                nan_uv_glb[uv_abs_offset + 1U] = static_cast<std::byte>((nan_bits >> 8U) & 0xFFU);
                nan_uv_glb[uv_abs_offset + 2U] = static_cast<std::byte>((nan_bits >> 16U) & 0xFFU);
                nan_uv_glb[uv_abs_offset + 3U] = static_cast<std::byte>((nan_bits >> 24U) & 0xFFU);
                const auto nan_uv_res = ValidateTexturedGlbContainer(nan_uv_glb);
                Check(!nan_uv_res &&
                          nan_uv_res.error().code == InterchangeExportErrorCode::NonFiniteValue,
                    "NaN TEXCOORD_0 in BIN fails ValidateTexturedGlbContainer");

                // Corrupt POSITION float to NaN inside BIN -> NonFiniteValue.
                auto nan_pos_glb = *glb_a;
                nan_pos_glb[bin_data_start + 0U] = static_cast<std::byte>(nan_bits & 0xFFU);
                nan_pos_glb[bin_data_start + 1U] = static_cast<std::byte>((nan_bits >> 8U) & 0xFFU);
                nan_pos_glb[bin_data_start + 2U] =
                    static_cast<std::byte>((nan_bits >> 16U) & 0xFFU);
                nan_pos_glb[bin_data_start + 3U] =
                    static_cast<std::byte>((nan_bits >> 24U) & 0xFFU);
                const auto nan_pos_res = ValidateTexturedGlbContainer(nan_pos_glb);
                Check(!nan_pos_res &&
                          nan_pos_res.error().code == InterchangeExportErrorCode::NonFiniteValue,
                    "NaN POSITION in BIN fails ValidateTexturedGlbContainer");

                // Corrupt triangle index out of vertex range inside BIN -> InvalidGeometry.
                auto bad_idx_glb = *glb_a;
                const std::size_t idx_abs_offset =
                    bin_data_start + positions.size() * 12U + uvs.size() * 8U;
                bad_idx_glb[idx_abs_offset + 0U] = std::byte{99};
                bad_idx_glb[idx_abs_offset + 1U] = std::byte{0};
                bad_idx_glb[idx_abs_offset + 2U] = std::byte{0};
                bad_idx_glb[idx_abs_offset + 3U] = std::byte{0};
                const auto bad_idx_res = ValidateTexturedGlbContainer(bad_idx_glb);
                Check(!bad_idx_res &&
                          bad_idx_res.error().code == InterchangeExportErrorCode::InvalidGeometry,
                    "out-of-range index in BIN fails ValidateTexturedGlbContainer");
            }
        }

        // Validator tight byte budget -> LimitExceeded.
        ExportLimits tight{};
        tight.maximum_output_bytes = 64U;
        const auto tight_val = ValidateTexturedGlbContainer(*glb_a, tight);
        Check(!tight_val && tight_val.error().code == InterchangeExportErrorCode::LimitExceeded,
            "ValidateTexturedGlbContainer enforces maximum_output_bytes");
    }

    // Crafted GLB JSON with unicode-escaped "\u0075ri" key or duplicate object key -> rejected.
    {
        auto build_glb_from_json = [](const std::string_view json_str) {
            std::string padded(json_str);
            while ((padded.size() % 4U) != 0U)
                padded.push_back(' ');
            const std::uint32_t json_len = static_cast<std::uint32_t>(padded.size());
            const std::uint32_t bin_len = 4U;
            const std::uint32_t total = 12U + 8U + json_len + 8U + bin_len;
            std::vector<std::byte> out;
            auto put32 = [&](const std::uint32_t v) {
                out.push_back(static_cast<std::byte>(v & 0xFFU));
                out.push_back(static_cast<std::byte>((v >> 8U) & 0xFFU));
                out.push_back(static_cast<std::byte>((v >> 16U) & 0xFFU));
                out.push_back(static_cast<std::byte>((v >> 24U) & 0xFFU));
            };
            put32(0x46546C67U);
            put32(2U);
            put32(total);
            put32(json_len);
            put32(0x4E4F534AU);
            for (const char ch : padded)
                out.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
            put32(bin_len);
            put32(0x004E4942U);
            put32(0U);
            return out;
        };
        const auto escaped_uri_glb = build_glb_from_json(
            "{\"asset\":{\"version\":\"2.0\"},\"buffers\":[{\"byteLength\":4,"
            "\"\\u0075ri\":\"external.bin\"}]}");
        const auto res_uri = ValidateTexturedGlbContainer(escaped_uri_glb);
        Check(!res_uri && res_uri.error().code == InterchangeExportErrorCode::MalformedContainer,
            "unicode-escaped \\u0075ri key rejected by ValidateTexturedGlbContainer");

        const auto dup_key_glb = build_glb_from_json(
            "{\"asset\":{\"version\":\"2.0\",\"version\":\"2.0\"},\"buffers\":[{\"byteLength\":4}]}");
        const auto res_dup = ValidateTexturedGlbContainer(dup_key_glb);
        Check(!res_dup && res_dup.error().code == InterchangeExportErrorCode::MalformedContainer,
            "duplicate JSON object key rejected by ValidateTexturedGlbContainer");
    }

    // Wave 6 review regressions (IMPORTANT #4 & NIT #5): non-array images/materials/textures/
    // samplers when primitive omits material, byteStride on INDICES (ELEMENT_ARRAY_BUFFER),
    // and out-of-range textures[i].sampler index.
    {
        auto rebuild_glb_with_patched_json = [](const std::vector<std::byte>& src_glb,
                                                const std::string_view needle,
                                                const std::string_view replacement) {
            auto read32 = [&](const std::size_t off) {
                return static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(src_glb[off])) |
                       (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(src_glb[off + 1U]))
                           << 8U) |
                       (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(src_glb[off + 2U]))
                           << 16U) |
                       (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(src_glb[off + 3U]))
                           << 24U);
            };
            const std::uint32_t old_json_len = read32(12U);
            std::string json_str(
                reinterpret_cast<const char*>(src_glb.data() + 20U), old_json_len);
            const std::size_t pos = json_str.find(needle);
            Check(pos != std::string::npos, "regression test JSON patch needle found");
            if (pos != std::string::npos)
                json_str.replace(pos, needle.size(), replacement);
            while (!json_str.empty() && json_str.back() == ' ')
                json_str.pop_back();
            while ((json_str.size() % 4U) != 0U)
                json_str.push_back(' ');

            const std::size_t old_bin_hdr = 20U + static_cast<std::size_t>(old_json_len);
            const std::size_t bin_tail_bytes = src_glb.size() - old_bin_hdr;
            const std::uint32_t new_json_len = static_cast<std::uint32_t>(json_str.size());
            const std::uint32_t new_total =
                static_cast<std::uint32_t>(20U + new_json_len + bin_tail_bytes);

            std::vector<std::byte> out;
            out.reserve(new_total);
            auto put32 = [&](const std::uint32_t v) {
                out.push_back(static_cast<std::byte>(v & 0xFFU));
                out.push_back(static_cast<std::byte>((v >> 8U) & 0xFFU));
                out.push_back(static_cast<std::byte>((v >> 16U) & 0xFFU));
                out.push_back(static_cast<std::byte>((v >> 24U) & 0xFFU));
            };
            put32(0x46546C67U);
            put32(2U);
            put32(new_total);
            put32(new_json_len);
            put32(0x4E4F534AU);
            for (const char ch : json_str)
                out.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
            out.insert(
                out.end(), src_glb.begin() + static_cast<std::ptrdiff_t>(old_bin_hdr), src_glb.end());
            return out;
        };

        const auto uv_only_glb = ExportTexturedMeshToGlb(TexturedMeshExportInput{
            .positions = positions,
            .uvs = uvs,
            .indices = indices,
        });
        Check(uv_only_glb.has_value(), "uv-only baseline for review regressions exports");
        if (uv_only_glb)
        {
            const auto bad_images = rebuild_glb_with_patched_json(
                *uv_only_glb, "\"accessors\":[", "\"images\":\"bogus\",\"accessors\":[");
            const auto r_img = ValidateTexturedGlbContainer(bad_images);
            Check(!r_img && r_img.error().code == InterchangeExportErrorCode::MalformedContainer,
                "non-array images field rejected even when primitive omits material");

            const auto bad_mats = rebuild_glb_with_patched_json(
                *uv_only_glb, "\"accessors\":[", "\"materials\":123,\"accessors\":[");
            const auto r_mat = ValidateTexturedGlbContainer(bad_mats);
            Check(!r_mat && r_mat.error().code == InterchangeExportErrorCode::MalformedContainer,
                "non-array materials field rejected even when primitive omits material");

            const auto bad_texs = rebuild_glb_with_patched_json(
                *uv_only_glb, "\"accessors\":[", "\"textures\":{},\"accessors\":[");
            const auto r_tex = ValidateTexturedGlbContainer(bad_texs);
            Check(!r_tex && r_tex.error().code == InterchangeExportErrorCode::MalformedContainer,
                "non-array textures field rejected even when primitive omits material");

            const auto bad_samps = rebuild_glb_with_patched_json(
                *uv_only_glb, "\"accessors\":[", "\"samplers\":true,\"accessors\":[");
            const auto r_samp = ValidateTexturedGlbContainer(bad_samps);
            Check(!r_samp && r_samp.error().code == InterchangeExportErrorCode::MalformedContainer,
                "non-array samplers field rejected even when primitive omits material");

            const auto bad_idx_stride = rebuild_glb_with_patched_json(
                *uv_only_glb, "\"target\":34963}", "\"target\":34963,\"byteStride\":4}");
            const auto r_idx_stride = ValidateTexturedGlbContainer(bad_idx_stride);
            Check(!r_idx_stride &&
                      r_idx_stride.error().code == InterchangeExportErrorCode::MalformedContainer,
                "byteStride on INDICES (ELEMENT_ARRAY_BUFFER) rejected");

            const auto ok_pos_stride = rebuild_glb_with_patched_json(
                *uv_only_glb, "\"target\":34962}", "\"target\":34962,\"byteStride\":12}");
            Check(ValidateTexturedGlbContainer(ok_pos_stride).has_value(),
                "matching byteStride=12 on POSITION vertex bufferView still passes");
        }

        if (glb_a)
        {
            const auto oob_sampler = rebuild_glb_with_patched_json(
                *glb_a, "\"textures\":[{\"sampler\":0,\"source\":0}]",
                "\"textures\":[{\"sampler\":1,\"source\":0}]");
            const auto r_oob_sampler = ValidateTexturedGlbContainer(oob_sampler);
            Check(!r_oob_sampler &&
                      r_oob_sampler.error().code == InterchangeExportErrorCode::MalformedContainer,
                "out-of-range textures[0].sampler rejected");

            const auto bad_type_sampler = rebuild_glb_with_patched_json(
                *glb_a, "\"textures\":[{\"sampler\":0,\"source\":0}]",
                "\"textures\":[{\"sampler\":\"bad\",\"source\":0}]");
            const auto r_bad_type = ValidateTexturedGlbContainer(bad_type_sampler);
            Check(!r_bad_type &&
                      r_bad_type.error().code == InterchangeExportErrorCode::MalformedContainer,
                "non-integer textures[0].sampler rejected");
        }
    }

    // UV-only textured GLB (no embedded PNG) exports and validates with has_embedded_png=false.
    {
        const TexturedMeshExportInput uv_only{
            .positions = positions,
            .uvs = uvs,
            .indices = indices,
        };
        const auto glb = ExportTexturedMeshToGlb(uv_only);
        Check(glb.has_value(), "UV-only textured mesh exports cleanly");
        if (glb)
        {
            const auto summary = ValidateTexturedGlbContainer(*glb);
            Check(summary.has_value() && summary->has_texcoord_0 && !summary->has_embedded_png &&
                      summary->vertex_count == 4U && summary->index_count == 6U,
                "UV-only textured glb validates without embedded PNG");
        }
    }

    // Untextured GLB (missing TEXCOORD_0) fails ValidateTexturedGlbContainer.
    {
        const auto untextured = ExportSpatialMeshToGlb(MakeUnitTriangleSpatialMesh());
        Check(untextured.has_value(), "baseline untextured glb exports");
        if (untextured)
        {
            const auto res = ValidateTexturedGlbContainer(*untextured);
            Check(!res && res.error().code == InterchangeExportErrorCode::MalformedContainer,
                "untextured glb without TEXCOORD_0 fails ValidateTexturedGlbContainer");
        }
    }

    // Input rejection cases for ExportTexturedMeshToGlb.
    {
        TexturedMeshExportInput empty{};
        const auto res = ExportTexturedMeshToGlb(empty);
        Check(!res && res.error().code == InterchangeExportErrorCode::EmptyInput,
            "empty textured mesh rejected");
    }
    {
        const std::vector<std::array<float, 2>> short_uvs{{0.0F, 0.0F}, {1.0F, 0.0F}};
        const auto res = ExportTexturedMeshToGlb(TexturedMeshExportInput{
            .positions = positions,
            .uvs = short_uvs,
            .indices = indices,
        });
        Check(!res && res.error().code == InterchangeExportErrorCode::InvalidGeometry,
            "mismatched UV count rejected");
    }
    {
        auto bad_uvs = uvs;
        bad_uvs[2][1] = std::numeric_limits<float>::infinity();
        const auto res = ExportTexturedMeshToGlb(TexturedMeshExportInput{
            .positions = positions,
            .uvs = bad_uvs,
            .indices = indices,
        });
        Check(!res && res.error().code == InterchangeExportErrorCode::NonFiniteValue,
            "non-finite UV rejected");
    }
    {
        const auto res = ExportTexturedMeshToGlb(TexturedMeshExportInput{
            .positions = positions,
            .uvs = uvs,
            .indices = indices,
            .rgba8_pixels = {},
            .texture_width = 4U,
            .texture_height = 4U,
        });
        Check(!res && res.error().code == InterchangeExportErrorCode::InvalidImage,
            "partial texture spec (missing pixels) rejected");
    }
    {
        const auto res = ExportTexturedMeshToGlb(TexturedMeshExportInput{
            .positions = positions,
            .uvs = uvs,
            .indices = indices,
            .rgba8_pixels = rgba,
            .texture_width = 0U,
            .texture_height = 4U,
        });
        Check(!res && res.error().code == InterchangeExportErrorCode::InvalidImage,
            "partial texture spec (zero width) rejected");
    }
    {
        ExportLimits tight{};
        tight.maximum_image_dimension = 2U;
        const auto res = ExportTexturedMeshToGlb(textured_in, tight);
        Check(!res && res.error().code == InterchangeExportErrorCode::LimitExceeded,
            "textured mesh exceeding maximum_image_dimension rejected");
    }
    {
        ExportLimits tight{};
        tight.maximum_output_bytes = 256U;
        const auto res = ExportTexturedMeshToGlb(textured_in, tight);
        Check(!res && res.error().code == InterchangeExportErrorCode::LimitExceeded,
            "textured mesh exceeding maximum_output_bytes rejected");
    }
}

void TestGlbSpatialMeshImporter()
{
    auto read32_le = [](const std::vector<std::byte>& buf, const std::size_t off) {
        return static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(buf[off])) |
               (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(buf[off + 1U])) << 8U) |
               (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(buf[off + 2U])) << 16U) |
               (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(buf[off + 3U])) << 24U);
    };
    auto put32_le = [](std::vector<std::byte>& out, const std::uint32_t v) {
        out.push_back(static_cast<std::byte>(v & 0xFFU));
        out.push_back(static_cast<std::byte>((v >> 8U) & 0xFFU));
        out.push_back(static_cast<std::byte>((v >> 16U) & 0xFFU));
        out.push_back(static_cast<std::byte>((v >> 24U) & 0xFFU));
    };
    auto put16_le = [](std::vector<std::byte>& out, const std::uint16_t v) {
        out.push_back(static_cast<std::byte>(v & 0xFFU));
        out.push_back(static_cast<std::byte>((v >> 8U) & 0xFFU));
    };
    auto put_f32_le = [&](std::vector<std::byte>& out, const float v) {
        put32_le(out, std::bit_cast<std::uint32_t>(v));
    };
    auto assemble_glb = [&](const std::string_view json_raw,
                            const std::vector<std::byte>& bin_raw) {
        std::string json(json_raw);
        while ((json.size() % 4U) != 0U)
            json.push_back(' ');
        std::vector<std::byte> bin = bin_raw;
        while ((bin.size() % 4U) != 0U)
            bin.push_back(std::byte{0});
        const std::uint32_t total =
            static_cast<std::uint32_t>(12U + 8U + json.size() + 8U + bin.size());
        std::vector<std::byte> out;
        out.reserve(total);
        put32_le(out, 0x46546C67U);
        put32_le(out, 2U);
        put32_le(out, total);
        put32_le(out, static_cast<std::uint32_t>(json.size()));
        put32_le(out, 0x4E4F534AU);
        for (const char ch : json)
            out.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
        put32_le(out, static_cast<std::uint32_t>(bin.size()));
        put32_le(out, 0x004E4942U);
        out.insert(out.end(), bin.begin(), bin.end());
        return out;
    };

    // 1. Round-trip flat ExportSpatialMeshToGlb -> ImportSpatialMeshFromGlb -> ExportSpatialMeshToGlb.
    {
        const SpatialMeshIR original = MakeUnitTriangleSpatialMesh();
        const auto glb = ExportSpatialMeshToGlb(original);
        Check(glb.has_value(), "flat spatial mesh exports for importer round-trip");
        if (glb)
        {
            const auto imported = ImportSpatialMeshFromGlb(*glb);
            Check(imported.has_value(), "flat GLB imports cleanly into SpatialMeshIR");
            if (imported)
            {
                Check(imported->vertices.size() == 3U && imported->triangles.size() == 1U &&
                          imported->vertices[0].x == -1.5F && imported->vertices[1].x == 2.5F &&
                          imported->vertices[2].y == 3.0F && imported->vertices[2].z == 1.25F &&
                          imported->triangles[0].vertex_indices == std::array<std::uint32_t, 3>{0U, 1U, 2U},
                    "flat GLB import preserves exact vertices and triangle indices");
                Check(imported->leaves.size() == 1U && imported->root.has_value() &&
                          imported->root->kind == SpatialElementKind::Leaf &&
                          imported->root->index == 0U &&
                          imported->leaf_triangle_references.size() == 1U &&
                          imported->leaf_triangle_references[0] == 0U &&
                          imported->leaves[0].bounds.minimum == Float3IR{-1.5F, 0.0F, 0.0F} &&
                          imported->leaves[0].bounds.maximum == Float3IR{2.5F, 3.0F, 1.25F},
                    "flat GLB import populates exact AABB bounds and single-leaf topology");

                const auto reexported = ExportSpatialMeshToGlb(*imported);
                Check(reexported.has_value() && *reexported == *glb,
                    "re-exporting imported flat SpatialMeshIR yields bit-identical GLB");
            }
        }
    }

    // 2. Round-trip textured (UV + embedded PNG) ExportTexturedMeshToGlb -> ImportSpatialMeshFromGlb.
    {
        const std::vector<Float3IR> positions{
            Float3IR{.x = -2.0F, .y = 1.0F, .z = 0.0F},
            Float3IR{.x = 3.0F, .y = 1.0F, .z = 0.0F},
            Float3IR{.x = 3.0F, .y = 5.0F, .z = 2.0F},
            Float3IR{.x = -2.0F, .y = 5.0F, .z = 2.0F},
        };
        const std::vector<std::array<float, 2>> uvs{
            {0.0F, 0.0F},
            {1.0F, 0.0F},
            {1.0F, 1.0F},
            {0.0F, 1.0F},
        };
        const std::vector<std::uint32_t> indices{0U, 1U, 2U, 0U, 2U, 3U};
        const std::vector<std::uint8_t> rgba(4U * 4U * 4U, 200U);

        const auto tex_glb = ExportTexturedMeshToGlb(TexturedMeshExportInput{
            .positions = positions,
            .uvs = uvs,
            .indices = indices,
            .rgba8_pixels = rgba,
            .texture_width = 4U,
            .texture_height = 4U,
        });
        Check(tex_glb.has_value(), "textured GLB exports for importer round-trip");
        if (tex_glb)
        {
            const auto imported = ImportSpatialMeshFromGlb(*tex_glb);
            Check(imported.has_value(), "textured GLB with embedded PNG imports into SpatialMeshIR");
            if (imported)
            {
                Check(imported->vertices == positions && imported->triangles.size() == 2U &&
                          imported->triangles[0].vertex_indices == std::array<std::uint32_t, 3>{0U, 1U, 2U} &&
                          imported->triangles[1].vertex_indices == std::array<std::uint32_t, 3>{0U, 2U, 3U} &&
                          imported->leaves.size() == 1U &&
                          imported->leaves[0].bounds.minimum == Float3IR{-2.0F, 1.0F, 0.0F} &&
                          imported->leaves[0].bounds.maximum == Float3IR{3.0F, 5.0F, 2.0F} &&
                          imported->leaf_triangle_references.size() == 2U,
                    "textured GLB import preserves exact vertices, triangles, and AABB bounds");
            }

            // Inject NaN into optional TEXCOORD_0 -> NonFiniteValue.
            const std::uint32_t json_len = read32_le(*tex_glb, 12U);
            const std::size_t bin_start = 20U + static_cast<std::size_t>(json_len) + 8U;
            const std::uint32_t nan_bits =
                std::bit_cast<std::uint32_t>(std::numeric_limits<float>::quiet_NaN());
            auto bad_uv_glb = *tex_glb;
            const std::size_t uv_off = bin_start + positions.size() * 12U;
            bad_uv_glb[uv_off + 0U] = static_cast<std::byte>(nan_bits & 0xFFU);
            bad_uv_glb[uv_off + 1U] = static_cast<std::byte>((nan_bits >> 8U) & 0xFFU);
            bad_uv_glb[uv_off + 2U] = static_cast<std::byte>((nan_bits >> 16U) & 0xFFU);
            bad_uv_glb[uv_off + 3U] = static_cast<std::byte>((nan_bits >> 24U) & 0xFFU);
            const auto res_nan_uv = ImportSpatialMeshFromGlb(bad_uv_glb);
            Check(!res_nan_uv && res_nan_uv.error().code == InterchangeExportErrorCode::NonFiniteValue,
                "importer rejects NaN in optional TEXCOORD_0");

            // Inject NaN into POSITION -> NonFiniteValue.
            auto bad_pos_glb = *tex_glb;
            bad_pos_glb[bin_start + 0U] = static_cast<std::byte>(nan_bits & 0xFFU);
            bad_pos_glb[bin_start + 1U] = static_cast<std::byte>((nan_bits >> 8U) & 0xFFU);
            bad_pos_glb[bin_start + 2U] = static_cast<std::byte>((nan_bits >> 16U) & 0xFFU);
            bad_pos_glb[bin_start + 3U] = static_cast<std::byte>((nan_bits >> 24U) & 0xFFU);
            const auto res_nan_pos = ImportSpatialMeshFromGlb(bad_pos_glb);
            Check(!res_nan_pos && res_nan_pos.error().code == InterchangeExportErrorCode::NonFiniteValue,
                "importer rejects NaN in POSITION");

            // Inject OOB vertex index -> InvalidGeometry.
            auto bad_idx_glb = *tex_glb;
            const std::size_t idx_off = bin_start + positions.size() * 12U + uvs.size() * 8U;
            bad_idx_glb[idx_off + 0U] = std::byte{77};
            bad_idx_glb[idx_off + 1U] = std::byte{0};
            bad_idx_glb[idx_off + 2U] = std::byte{0};
            bad_idx_glb[idx_off + 3U] = std::byte{0};
            const auto res_oob = ImportSpatialMeshFromGlb(bad_idx_glb);
            Check(!res_oob && res_oob.error().code == InterchangeExportErrorCode::InvalidGeometry,
                "importer rejects out-of-range UNSIGNED_INT triangle index");

            // Truncated GLB -> MalformedContainer.
            const std::vector<std::byte> truncated(tex_glb->begin(), tex_glb->end() - 4);
            const auto res_trunc = ImportSpatialMeshFromGlb(truncated);
            Check(!res_trunc && res_trunc.error().code == InterchangeExportErrorCode::MalformedContainer,
                "importer rejects truncated GLB");

            // Tight limits -> LimitExceeded.
            GlbImportLimits tight_verts{};
            tight_verts.maximum_vertices = 3U;
            const auto res_vlim = ImportSpatialMeshFromGlb(*tex_glb, tight_verts);
            Check(!res_vlim && res_vlim.error().code == InterchangeExportErrorCode::LimitExceeded,
                "importer enforces maximum_vertices");

            GlbImportLimits tight_tris{};
            tight_tris.maximum_triangles = 1U;
            const auto res_tlim = ImportSpatialMeshFromGlb(*tex_glb, tight_tris);
            Check(!res_tlim && res_tlim.error().code == InterchangeExportErrorCode::LimitExceeded,
                "importer enforces maximum_triangles");

            GlbImportLimits tight_coord{};
            tight_coord.maximum_coordinate_abs = 4.0F;
            const auto res_clim = ImportSpatialMeshFromGlb(*tex_glb, tight_coord);
            Check(!res_clim && res_clim.error().code == InterchangeExportErrorCode::LimitExceeded,
                "importer enforces maximum_coordinate_abs");

            GlbImportLimits tight_bytes{};
            tight_bytes.maximum_glb_bytes = 64U;
            const auto res_blim = ImportSpatialMeshFromGlb(*tex_glb, tight_bytes);
            Check(!res_blim && res_blim.error().code == InterchangeExportErrorCode::LimitExceeded,
                "importer enforces maximum_glb_bytes");
        }
    }

    // 3. UNSIGNED_SHORT (5123) indices + interleaved byteStride=20 (POSITION + TEXCOORD_0).
    {
        std::vector<std::byte> bin;
        // 3 interleaved vertices (20 bytes each = 60 bytes): float3 pos + float2 uv
        const std::array<Float3IR, 3> vpos{
            Float3IR{0.0F, 0.0F, 0.0F},
            Float3IR{4.0F, 0.0F, 0.0F},
            Float3IR{0.0F, 6.0F, 1.0F},
        };
        for (std::size_t i = 0U; i < 3U; ++i)
        {
            put_f32_le(bin, vpos[i].x);
            put_f32_le(bin, vpos[i].y);
            put_f32_le(bin, vpos[i].z);
            put_f32_le(bin, static_cast<float>(i) * 0.5F);
            put_f32_le(bin, 1.0F);
        }
        // 3 UNSIGNED_SHORT indices (6 bytes at offset 60)
        put16_le(bin, 0U);
        put16_le(bin, 1U);
        put16_le(bin, 2U);

        const std::string_view u16_json =
            "{\"asset\":{\"version\":\"2.0\"},"
            "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"TEXCOORD_0\":1},"
            "\"indices\":2,\"mode\":4}]}],"
            "\"buffers\":[{\"byteLength\":66}],"
            "\"bufferViews\":["
            "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":60,\"byteStride\":20,\"target\":34962},"
            "{\"buffer\":0,\"byteOffset\":60,\"byteLength\":6,\"target\":34963}],"
            "\"accessors\":["
            "{\"bufferView\":0,\"byteOffset\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
            "{\"bufferView\":0,\"byteOffset\":12,\"componentType\":5126,\"count\":3,\"type\":\"VEC2\"},"
            "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}]}";
        const auto u16_glb = assemble_glb(u16_json, bin);
        const auto imported = ImportSpatialMeshFromGlb(u16_glb);
        Check(imported.has_value(),
            "UNSIGNED_SHORT + interleaved byteStride=20 GLB imports cleanly");
        if (imported)
        {
            Check(imported->vertices.size() == 3U && imported->vertices[1].x == 4.0F &&
                      imported->vertices[2].y == 6.0F && imported->vertices[2].z == 1.0F &&
                      imported->triangles.size() == 1U &&
                      imported->triangles[0].vertex_indices == std::array<std::uint32_t, 3>{0U, 1U, 2U} &&
                      imported->leaves.size() == 1U &&
                      imported->leaves[0].bounds.minimum == Float3IR{0.0F, 0.0F, 0.0F} &&
                      imported->leaves[0].bounds.maximum == Float3IR{4.0F, 6.0F, 1.0F},
                "UNSIGNED_SHORT + interleaved GLB decodes exact vertices, indices, and bounds");
        }

        // Reject byteStride on INDICES (ELEMENT_ARRAY_BUFFER).
        const std::string_view bad_stride_json =
            "{\"asset\":{\"version\":\"2.0\"},"
            "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},"
            "\"indices\":1,\"mode\":4}]}],"
            "\"buffers\":[{\"byteLength\":66}],"
            "\"bufferViews\":["
            "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":60,\"byteStride\":20,\"target\":34962},"
            "{\"buffer\":0,\"byteOffset\":60,\"byteLength\":6,\"byteStride\":4,\"target\":34963}],"
            "\"accessors\":["
            "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
            "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}]}";
        const auto bad_stride_res = ImportSpatialMeshFromGlb(assemble_glb(bad_stride_json, bin));
        Check(!bad_stride_res &&
                  bad_stride_res.error().code == InterchangeExportErrorCode::MalformedContainer,
            "importer rejects byteStride on INDICES");

        // Reject oversized vertex count DoS (count=100000 in tiny 66-byte BIN) BEFORE reserve().
        const std::string_view dos_json =
            "{\"asset\":{\"version\":\"2.0\"},"
            "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},"
            "\"indices\":1,\"mode\":4}]}],"
            "\"buffers\":[{\"byteLength\":66}],"
            "\"bufferViews\":["
            "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":60,\"target\":34962},"
            "{\"buffer\":0,\"byteOffset\":60,\"byteLength\":6,\"target\":34963}],"
            "\"accessors\":["
            "{\"bufferView\":0,\"componentType\":5126,\"count\":100000,\"type\":\"VEC3\"},"
            "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}]}";
        const auto dos_res = ImportSpatialMeshFromGlb(assemble_glb(dos_json, bin));
        Check(!dos_res && dos_res.error().code == InterchangeExportErrorCode::LimitExceeded,
            "importer rejects oversized vertex count DoS with LimitExceeded before reserve");

        // Reject sparse accessor on POSITION.
        const std::string_view sparse_json =
            "{\"asset\":{\"version\":\"2.0\"},"
            "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},"
            "\"indices\":1,\"mode\":4}]}],"
            "\"buffers\":[{\"byteLength\":66}],"
            "\"bufferViews\":["
            "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":60,\"target\":34962},"
            "{\"buffer\":0,\"byteOffset\":60,\"byteLength\":6,\"target\":34963}],"
            "\"accessors\":["
            "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\",\"sparse\":{}},"
            "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}]}";
        const auto sparse_res = ImportSpatialMeshFromGlb(assemble_glb(sparse_json, bin));
        Check(!sparse_res &&
                  sparse_res.error().code == InterchangeExportErrorCode::MalformedContainer,
            "importer rejects unsupported sparse accessor");

        // Reject empty input and invalid caller limits.
        const auto empty_res = ImportSpatialMeshFromGlb({});
        Check(!empty_res && empty_res.error().code == InterchangeExportErrorCode::EmptyInput,
            "importer rejects empty input");

        GlbImportLimits nan_lim{};
        nan_lim.maximum_coordinate_abs = std::numeric_limits<float>::quiet_NaN();
        const auto nan_lim_res = ImportSpatialMeshFromGlb(u16_glb, nan_lim);
        Check(!nan_lim_res && nan_lim_res.error().code == InterchangeExportErrorCode::NonFiniteValue,
            "importer rejects NaN maximum_coordinate_abs limit");

        GlbImportLimits zero_lim{};
        zero_lim.maximum_vertices = 0U;
        const auto zero_lim_res = ImportSpatialMeshFromGlb(u16_glb, zero_lim);
        Check(!zero_lim_res && zero_lim_res.error().code == InterchangeExportErrorCode::LimitExceeded,
            "importer rejects zero maximum_vertices limit");

        // Pretty-printed external/Blender-style JSON with whitespace around "version" : "2.0"
        // imports cleanly through both ValidateGlbContainer and ImportSpatialMeshFromGlb (NIT #2).
        const std::string_view pretty_json =
            "{\n"
            "  \"asset\" : {\n"
            "    \"version\" : \"2.0\",\n"
            "    \"generator\" : \"External-Pretty-GLB\"\n"
            "  },\n"
            "  \"meshes\" : [\n"
            "    {\n"
            "      \"primitives\" : [\n"
            "        {\n"
            "          \"attributes\" : { \"POSITION\" : 0 },\n"
            "          \"indices\" : 1,\n"
            "          \"mode\" : 4\n"
            "        }\n"
            "      ]\n"
            "    }\n"
            "  ],\n"
            "  \"buffers\" : [ { \"byteLength\" : 66 } ],\n"
            "  \"bufferViews\" : [\n"
            "    { \"buffer\" : 0, \"byteOffset\" : 0, \"byteLength\" : 60, \"byteStride\" : 20, \"target\" : 34962 },\n"
            "    { \"buffer\" : 0, \"byteOffset\" : 60, \"byteLength\" : 6, \"target\" : 34963 }\n"
            "  ],\n"
            "  \"accessors\" : [\n"
            "    { \"bufferView\" : 0, \"componentType\" : 5126, \"count\" : 3, \"type\" : \"VEC3\" },\n"
            "    { \"bufferView\" : 1, \"componentType\" : 5123, \"count\" : 3, \"type\" : \"SCALAR\" }\n"
            "  ]\n"
            "}";
        const auto pretty_glb = assemble_glb(pretty_json, bin);
        Check(ValidateGlbContainer(pretty_glb).has_value(),
            "pretty-printed GLB with whitespace around version: 2.0 passes ValidateGlbContainer");
        const auto pretty_imported = ImportSpatialMeshFromGlb(pretty_glb);
        Check(pretty_imported.has_value() && pretty_imported->vertices.size() == 3U &&
                  pretty_imported->triangles.size() == 1U &&
                  pretty_imported->leaves.size() == 1U &&
                  pretty_imported->leaves[0].bounds.minimum == Float3IR{0.0F, 0.0F, 0.0F} &&
                  pretty_imported->leaves[0].bounds.maximum == Float3IR{4.0F, 6.0F, 1.0F},
            "pretty-printed external GLB imports cleanly with exact vertices, triangles, and bounds");
    }
}

void TestMultiPrimitiveAndTexturedGlbImporter()
{
    auto read32_le = [](const std::vector<std::byte>& buf, const std::size_t off) {
        return static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(buf[off])) |
               (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(buf[off + 1U])) << 8U) |
               (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(buf[off + 2U])) << 16U) |
               (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(buf[off + 3U])) << 24U);
    };
    auto read32_be = [](const std::span<const std::byte> buf, const std::size_t off) {
        return (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(buf[off])) << 24U) |
               (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(buf[off + 1U])) << 16U) |
               (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(buf[off + 2U])) << 8U) |
               static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(buf[off + 3U]));
    };
    auto put32_le = [](std::vector<std::byte>& out, const std::uint32_t v) {
        out.push_back(static_cast<std::byte>(v & 0xFFU));
        out.push_back(static_cast<std::byte>((v >> 8U) & 0xFFU));
        out.push_back(static_cast<std::byte>((v >> 16U) & 0xFFU));
        out.push_back(static_cast<std::byte>((v >> 24U) & 0xFFU));
    };
    auto put16_le = [](std::vector<std::byte>& out, const std::uint16_t v) {
        out.push_back(static_cast<std::byte>(v & 0xFFU));
        out.push_back(static_cast<std::byte>((v >> 8U) & 0xFFU));
    };
    auto put_f32_le = [&](std::vector<std::byte>& out, const float v) {
        put32_le(out, std::bit_cast<std::uint32_t>(v));
    };
    auto put32_be = [](std::vector<std::byte>& out, const std::uint32_t v) {
        out.push_back(static_cast<std::byte>((v >> 24U) & 0xFFU));
        out.push_back(static_cast<std::byte>((v >> 16U) & 0xFFU));
        out.push_back(static_cast<std::byte>((v >> 8U) & 0xFFU));
        out.push_back(static_cast<std::byte>(v & 0xFFU));
    };
    auto write32_be_at = [](std::vector<std::byte>& buf, const std::size_t off,
                            const std::uint32_t v) {
        buf[off + 0U] = static_cast<std::byte>((v >> 24U) & 0xFFU);
        buf[off + 1U] = static_cast<std::byte>((v >> 16U) & 0xFFU);
        buf[off + 2U] = static_cast<std::byte>((v >> 8U) & 0xFFU);
        buf[off + 3U] = static_cast<std::byte>(v & 0xFFU);
    };
    auto crc32 = [](const std::span<const std::byte> data) {
        std::uint32_t crc = 0xFFFFFFFFU;
        for (const std::byte b : data)
        {
            crc ^= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b));
            for (unsigned bit = 0U; bit < 8U; ++bit)
                crc = (crc >> 1U) ^ (0xEDB88320U & (0U - (crc & 1U)));
        }
        return ~crc;
    };
    auto assemble_glb = [&](const std::string_view json_raw,
                            const std::vector<std::byte>& bin_raw) {
        std::string json(json_raw);
        while ((json.size() % 4U) != 0U)
            json.push_back(' ');
        std::vector<std::byte> bin = bin_raw;
        while ((bin.size() % 4U) != 0U)
            bin.push_back(std::byte{0});
        const std::uint32_t total =
            static_cast<std::uint32_t>(12U + 8U + json.size() + 8U + bin.size());
        std::vector<std::byte> out;
        out.reserve(total);
        put32_le(out, 0x46546C67U);
        put32_le(out, 2U);
        put32_le(out, total);
        put32_le(out, static_cast<std::uint32_t>(json.size()));
        put32_le(out, 0x4E4F534AU);
        for (const char ch : json)
            out.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
        put32_le(out, static_cast<std::uint32_t>(bin.size()));
        put32_le(out, 0x004E4942U);
        out.insert(out.end(), bin.begin(), bin.end());
        return out;
    };

    // 1. Multi-mesh & multi-primitive GLB (2 meshes, 3 primitives -> 10 vertices, 4 triangles).
    //    Mesh 0 / Prim 0: 3 verts, 1 tri (UNSIGNED_SHORT), min x=-5
    //    Mesh 0 / Prim 1: 4 verts, 2 tris (UNSIGNED_INT), max y=9
    //    Mesh 1 / Prim 2: 3 verts, 1 tri (UNSIGNED_SHORT), min z=-4, max x=8, max z=7
    {
        std::vector<std::byte> bin;
        // BV 0: Prim 0 positions (3 * 12 = 36 bytes, offset 0)
        const std::size_t bv0_off = bin.size();
        const std::array<Float3IR, 3> p0{
            Float3IR{-5.0F, 0.0F, 0.0F},
            Float3IR{-2.0F, 0.0F, 0.0F},
            Float3IR{-3.0F, 2.0F, 1.0F},
        };
        for (const Float3IR& v : p0)
        {
            put_f32_le(bin, v.x);
            put_f32_le(bin, v.y);
            put_f32_le(bin, v.z);
        }
        // BV 1: Prim 0 U16 indices (3 * 2 = 6 bytes, offset 36, padded to 44)
        const std::size_t bv1_off = bin.size();
        put16_le(bin, 0U);
        put16_le(bin, 1U);
        put16_le(bin, 2U);
        put16_le(bin, 0U); // pad to 4-byte boundary (offset 44)

        // BV 2: Prim 1 positions (4 * 12 = 48 bytes, offset 44)
        const std::size_t bv2_off = bin.size();
        const std::array<Float3IR, 4> p1{
            Float3IR{0.0F, 1.0F, 0.0F},
            Float3IR{2.0F, 1.0F, 0.0F},
            Float3IR{2.0F, 9.0F, 0.0F},
            Float3IR{0.0F, 9.0F, 0.0F},
        };
        for (const Float3IR& v : p1)
        {
            put_f32_le(bin, v.x);
            put_f32_le(bin, v.y);
            put_f32_le(bin, v.z);
        }
        // BV 3: Prim 1 U32 indices (6 * 4 = 24 bytes, offset 92)
        const std::size_t bv3_off = bin.size();
        for (const std::uint32_t idx : std::array<std::uint32_t, 6>{0U, 1U, 2U, 0U, 2U, 3U})
            put32_le(bin, idx);

        // BV 4: Prim 2 positions (3 * 12 = 36 bytes, offset 116)
        const std::size_t bv4_off = bin.size();
        const std::array<Float3IR, 3> p2{
            Float3IR{4.0F, -1.0F, -4.0F},
            Float3IR{8.0F, -1.0F, 2.0F},
            Float3IR{6.0F, 3.0F, 7.0F},
        };
        for (const Float3IR& v : p2)
        {
            put_f32_le(bin, v.x);
            put_f32_le(bin, v.y);
            put_f32_le(bin, v.z);
        }
        // BV 5: Prim 2 U16 indices (3 * 2 = 6 bytes, offset 152)
        const std::size_t bv5_off = bin.size();
        put16_le(bin, 2U);
        put16_le(bin, 1U);
        put16_le(bin, 0U);

        // BV 6: Prim 0 UVs (3 * 8 = 24 bytes, offset 160 after 2-byte pad)
        put16_le(bin, 0U);
        const std::size_t bv6_off = bin.size();
        for (std::size_t i = 0U; i < 3U; ++i)
        {
            put_f32_le(bin, static_cast<float>(i) * 0.25F);
            put_f32_le(bin, 0.5F);
        }

        const std::size_t declared_bin_len = bin.size(); // 184
        const std::string multi_json =
            "{\"asset\":{\"version\":\"2.0\"},"
            "\"meshes\":["
            "{\"primitives\":["
            "{\"attributes\":{\"POSITION\":0,\"TEXCOORD_0\":6},\"indices\":1,\"mode\":4},"
            "{\"attributes\":{\"POSITION\":2},\"indices\":3,\"mode\":4}]},"
            "{\"primitives\":["
            "{\"attributes\":{\"POSITION\":4},\"indices\":5}]}],"
            "\"buffers\":[{\"byteLength\":" +
            std::to_string(declared_bin_len) +
            "}],"
            "\"bufferViews\":["
            "{\"buffer\":0,\"byteOffset\":" + std::to_string(bv0_off) + ",\"byteLength\":36,\"target\":34962},"
            "{\"buffer\":0,\"byteOffset\":" + std::to_string(bv1_off) + ",\"byteLength\":6,\"target\":34963},"
            "{\"buffer\":0,\"byteOffset\":" + std::to_string(bv2_off) + ",\"byteLength\":48,\"target\":34962},"
            "{\"buffer\":0,\"byteOffset\":" + std::to_string(bv3_off) + ",\"byteLength\":24,\"target\":34963},"
            "{\"buffer\":0,\"byteOffset\":" + std::to_string(bv4_off) + ",\"byteLength\":36,\"target\":34962},"
            "{\"buffer\":0,\"byteOffset\":" + std::to_string(bv5_off) + ",\"byteLength\":6,\"target\":34963},"
            "{\"buffer\":0,\"byteOffset\":" + std::to_string(bv6_off) + ",\"byteLength\":24,\"target\":34962}],"
            "\"accessors\":["
            "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
            "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"},"
            "{\"bufferView\":2,\"componentType\":5126,\"count\":4,\"type\":\"VEC3\"},"
            "{\"bufferView\":3,\"componentType\":5125,\"count\":6,\"type\":\"SCALAR\"},"
            "{\"bufferView\":4,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
            "{\"bufferView\":5,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"},"
            "{\"bufferView\":6,\"componentType\":5126,\"count\":3,\"type\":\"VEC2\"}]}";

        const auto multi_glb = assemble_glb(multi_json, bin);

        const auto spatial = ImportSpatialMeshFromGlb(multi_glb);
        Check(spatial.has_value(), "multi-mesh multi-primitive GLB imports into SpatialMeshIR");
        if (spatial)
        {
            Check(spatial->vertices.size() == 10U && spatial->triangles.size() == 4U &&
                      spatial->leaf_triangle_references ==
                          std::vector<std::uint32_t>{0U, 1U, 2U, 3U},
                "multi-primitive GLB merges exact 10 vertices, 4 triangles, and leaf refs");
            Check(spatial->triangles[0].vertex_indices == std::array<std::uint32_t, 3>{0U, 1U, 2U} &&
                      spatial->triangles[1].vertex_indices ==
                          std::array<std::uint32_t, 3>{3U, 4U, 5U} &&
                      spatial->triangles[2].vertex_indices ==
                          std::array<std::uint32_t, 3>{3U, 5U, 6U} &&
                      spatial->triangles[3].vertex_indices ==
                          std::array<std::uint32_t, 3>{9U, 8U, 7U},
                "multi-primitive GLB offsets triangle indices accurately per primitive");
            Check(spatial->leaves.size() == 1U && spatial->root.has_value() &&
                      spatial->root->kind == SpatialElementKind::Leaf &&
                      spatial->leaves[0].bounds.minimum == Float3IR{-5.0F, -1.0F, -4.0F} &&
                      spatial->leaves[0].bounds.maximum == Float3IR{8.0F, 9.0F, 7.0F} &&
                      spatial->leaves[0].triangle_reference_count == 4U,
                "multi-primitive GLB computes exact overall AABB bounds across all meshes");
        }

        // ImportTexturedModelFromGlb on partial TEXCOORD_0 (only prim 0 has UVs) -> uvs empty.
        const auto model = ImportTexturedModelFromGlb(multi_glb);
        Check(model.has_value(), "multi-primitive GLB imports cleanly via ImportTexturedModelFromGlb");
        if (model)
        {
            Check(model->mesh_count == 2U && model->primitive_count == 3U &&
                      !model->has_texcoord_0 && model->uvs.empty() &&
                      !model->has_embedded_texture && !model->embedded_texture.has_value() &&
                      !model->material_catalog.has_value() &&
                      spatial.has_value() && model->spatial_mesh == *spatial,
                "multi-primitive ImportTexturedModelFromGlb reports counts and leaves partial UVs empty");
        }

        // Combined limit enforcement BEFORE allocation:
        // Each primitive has <= 4 verts and <= 2 tris, but combined totals are 10 verts and 4 tris.
        GlbImportLimits tight_verts{};
        tight_verts.maximum_vertices = 9U;
        const auto r_vsum = ImportSpatialMeshFromGlb(multi_glb, tight_verts);
        Check(!r_vsum && r_vsum.error().code == InterchangeExportErrorCode::LimitExceeded,
            "multi-primitive combined vertex sum exceeding maximum_vertices rejected");

        GlbImportLimits tight_tris{};
        tight_tris.maximum_triangles = 3U;
        const auto r_tsum = ImportSpatialMeshFromGlb(multi_glb, tight_tris);
        Check(!r_tsum && r_tsum.error().code == InterchangeExportErrorCode::LimitExceeded,
            "multi-primitive combined triangle sum exceeding maximum_triangles rejected");

        GlbImportLimits tight_prims{};
        tight_prims.maximum_primitives = 2U;
        const auto r_plim = ImportSpatialMeshFromGlb(multi_glb, tight_prims);
        Check(!r_plim && r_plim.error().code == InterchangeExportErrorCode::LimitExceeded,
            "multi-primitive count exceeding maximum_primitives rejected");

        GlbImportLimits zero_prims{};
        zero_prims.maximum_primitives = 0U;
        const auto r_pzero = ImportTexturedModelFromGlb(multi_glb, zero_prims);
        Check(!r_pzero && r_pzero.error().code == InterchangeExportErrorCode::LimitExceeded,
            "zero maximum_primitives limit rejected");

        // Reject non-TRIANGLES primitive mode (e.g. mode=5 TRIANGLE_STRIP on 2nd primitive).
        std::string bad_mode_json = multi_json;
        const std::size_t mode_pos = bad_mode_json.find("\"indices\":3,\"mode\":4");
        Check(mode_pos != std::string::npos, "multi-primitive mode patch target found");
        if (mode_pos != std::string::npos)
            bad_mode_json.replace(mode_pos, 20U, "\"indices\":3,\"mode\":5");
        const auto r_bad_mode = ImportSpatialMeshFromGlb(assemble_glb(bad_mode_json, bin));
        Check(!r_bad_mode && r_bad_mode.error().code == InterchangeExportErrorCode::MalformedContainer,
            "primitive with mode != 4 (TRIANGLE_STRIP) rejected");

        std::string points_mode_json = multi_json;
        const std::size_t mode0_pos = points_mode_json.find("\"indices\":1,\"mode\":4");
        if (mode0_pos != std::string::npos)
            points_mode_json.replace(mode0_pos, 20U, "\"indices\":1,\"mode\":0");
        const auto r_points_mode = ImportTexturedModelFromGlb(assemble_glb(points_mode_json, bin));
        Check(!r_points_mode &&
                  r_points_mode.error().code == InterchangeExportErrorCode::MalformedContainer,
            "primitive with mode=0 (POINTS) rejected");
    }

    // 2. Full round-trip ExportTexturedMeshToGlb (4x4 RGBA8 checkerboard + UVs) ->
    //    ImportTexturedModelFromGlb verifying positions, UVs, decoded TextureStorageIR, and
    //    clean-room MaterialCatalogIR.
    {
        const std::vector<Float3IR> positions{
            Float3IR{.x = -1.0F, .y = 0.0F, .z = -0.0F},
            Float3IR{.x = 3.0F, .y = 0.0F, .z = 0.0F},
            Float3IR{.x = 3.0F, .y = 2.5F, .z = 1.5F},
            Float3IR{.x = -1.0F, .y = 2.5F, .z = 1.5F},
        };
        const std::vector<std::array<float, 2>> uvs{
            {0.0F, 0.0F},
            {1.0F, 0.0F},
            {1.0F, 1.0F},
            {0.0F, 1.0F},
        };
        const std::vector<std::uint32_t> indices{0U, 1U, 2U, 0U, 2U, 3U};

        constexpr std::uint32_t kTexW = 4U;
        constexpr std::uint32_t kTexH = 4U;
        std::vector<std::uint8_t> rgba(kTexW * kTexH * 4U);
        for (std::uint32_t y = 0U; y < kTexH; ++y)
        {
            for (std::uint32_t x = 0U; x < kTexW; ++x)
            {
                const std::size_t off = (static_cast<std::size_t>(y) * kTexW + x) * 4U;
                const bool light = ((x + y) % 2U) == 0U;
                rgba[off + 0U] = light ? 230U : 45U;
                rgba[off + 1U] = light ? 210U : 55U;
                rgba[off + 2U] = light ? 240U : 75U;
                rgba[off + 3U] = 255U;
            }
        }

        const auto tex_glb = ExportTexturedMeshToGlb(TexturedMeshExportInput{
            .positions = positions,
            .uvs = uvs,
            .indices = indices,
            .rgba8_pixels = rgba,
            .texture_width = kTexW,
            .texture_height = kTexH,
        });
        Check(tex_glb.has_value(), "4x4 textured mesh exports to GLB for round-trip");
        if (tex_glb)
        {
            const auto imported = ImportTexturedModelFromGlb(*tex_glb);
            Check(imported.has_value(),
                "4x4 textured GLB imports cleanly via ImportTexturedModelFromGlb");
            if (imported)
            {
                const ImportedTexturedGlbModel& loaded = *imported;
                Check(loaded.mesh_count == 1U && loaded.primitive_count == 1U &&
                          loaded.has_texcoord_0 && loaded.has_embedded_texture,
                    "4x4 textured import flags and counts match");
                Check(imported->spatial_mesh.vertices.size() == 4U &&
                          imported->spatial_mesh.vertices[0] == Float3IR{-1.0F, 0.0F, 0.0F} &&
                          imported->spatial_mesh.vertices[2] == Float3IR{3.0F, 2.5F, 1.5F} &&
                          imported->spatial_mesh.triangles.size() == 2U &&
                          imported->spatial_mesh.leaves.size() == 1U &&
                          imported->spatial_mesh.leaves[0].bounds.minimum ==
                              Float3IR{-1.0F, 0.0F, 0.0F} &&
                          imported->spatial_mesh.leaves[0].bounds.maximum ==
                              Float3IR{3.0F, 2.5F, 1.5F},
                    "4x4 textured import preserves exact vertex positions, triangles, and bounds");
                Check(imported->uvs == uvs, "4x4 textured import preserves exact TEXCOORD_0 UVs");

                Check(imported->material_catalog.has_value(),
                    "4x4 textured import populates MaterialCatalogIR");
                if (imported->material_catalog.has_value())
                {
                    const auto& cat = *imported->material_catalog;
                    Check(cat.names == std::vector<std::string>{"mat_0", "tex_0"} &&
                              cat.materials.size() == 1U && cat.materials[0].name_count == 2U &&
                              cat.materials[0].name_indices ==
                                  std::array<std::uint32_t, 3>{0U, 1U, 0U},
                        "MaterialCatalogIR contains deterministic clean-room names mat_0 / tex_0");
                }

                Check(imported->embedded_texture.has_value(),
                    "4x4 textured import decodes embedded PNG into TextureStorageIR");
                if (imported->embedded_texture.has_value())
                {
                    const auto& tex = *imported->embedded_texture;
                    Check(tex.width == kTexW && tex.height == kTexH &&
                              tex.sample_encoding == TextureSampleEncoding::Packed32 &&
                              tex.blocks.size() == 1U && !tex.blocks[0].palette.has_value() &&
                              tex.blocks[0].planes.size() == 1U &&
                              tex.blocks[0].planes[0].width == kTexW &&
                              tex.blocks[0].planes[0].height == kTexH &&
                              tex.blocks[0].planes[0].element_encoding ==
                                  TextureTransferElementEncoding::Packed32 &&
                              tex.blocks[0].planes[0].bytes.size() == rgba.size(),
                        "decoded TextureStorageIR has Packed32 encoding, 1 block, 1 plane of 64 bytes");
                    bool pixels_exact = tex.blocks[0].planes[0].bytes.size() == rgba.size();
                    for (std::size_t i = 0U; pixels_exact && i < rgba.size(); ++i)
                    {
                        if (std::to_integer<std::uint8_t>(tex.blocks[0].planes[0].bytes[i]) !=
                            rgba[i])
                        {
                            pixels_exact = false;
                        }
                    }
                    Check(pixels_exact,
                        "decoded TextureStorageIR RGBA8 pixel bytes match checkerboard bit-for-bit");
                }
            }

            // Tight image dimension limit rejected.
            GlbImportLimits tight_dim{};
            tight_dim.maximum_image_dimension = 2U;
            const auto r_dim = ImportTexturedModelFromGlb(*tex_glb, tight_dim);
            Check(!r_dim && r_dim.error().code == InterchangeExportErrorCode::LimitExceeded,
                "embedded PNG exceeding maximum_image_dimension rejected");

            // Negative: 1-bit corruption in embedded PNG -> CRC32 ChecksumMismatch.
            const std::uint32_t json_len = read32_le(*tex_glb, 12U);
            const std::size_t bin_start = 20U + static_cast<std::size_t>(json_len) + 8U;
            const std::size_t png_offset_in_bin =
                positions.size() * 12U + uvs.size() * 8U + indices.size() * 4U;
            const std::size_t png_abs = bin_start + png_offset_in_bin;
            {
                auto bad_crc_glb = *tex_glb;
                bad_crc_glb[png_abs + 45U] ^= std::byte{0x01};
                const auto r_crc = ImportTexturedModelFromGlb(bad_crc_glb);
                Check(!r_crc && r_crc.error().code == InterchangeExportErrorCode::ChecksumMismatch,
                    "corrupted embedded PNG chunk CRC32 fails ImportTexturedModelFromGlb");
            }

            // Negative: corrupted Adler-32 with recomputed valid IDAT CRC32 -> ChecksumMismatch.
            {
                auto bad_adler_glb = *tex_glb;
                // Locate IDAT chunk inside embedded PNG (right after 8-byte sig + 25-byte IHDR = 33).
                const std::size_t idat_off = png_abs + 33U;
                const std::uint32_t idat_len =
                    read32_be(std::span<const std::byte>(bad_adler_glb), idat_off);
                // Flip 1 bit in the last byte of the IDAT payload (Adler-32 trailer).
                bad_adler_glb[idat_off + 8U + static_cast<std::size_t>(idat_len) - 1U] ^=
                    std::byte{0x01};
                // Recompute IDAT chunk CRC32 so chunk framing passes and Adler-32 check fires!
                const std::uint32_t new_crc = crc32(std::span<const std::byte>(
                    bad_adler_glb.data() + idat_off + 4U, 4U + static_cast<std::size_t>(idat_len)));
                write32_be_at(
                    bad_adler_glb, idat_off + 8U + static_cast<std::size_t>(idat_len), new_crc);
                const auto r_adler = ImportTexturedModelFromGlb(bad_adler_glb);
                Check(!r_adler && r_adler.error().code == InterchangeExportErrorCode::ChecksumMismatch,
                    "corrupted embedded PNG Adler-32 (valid chunk CRC) fails ImportTexturedModelFromGlb");
            }

            // Negative: malformed zlib stored-block LEN/~NLEN complement mismatch (valid chunk CRC).
            {
                auto bad_nlen_glb = *tex_glb;
                const std::size_t idat_off = png_abs + 33U;
                const std::uint32_t idat_len =
                    read32_be(std::span<const std::byte>(bad_nlen_glb), idat_off);
                // IDAT payload: [0..1] zlib CMF/FLG, [2] deflate hdr, [3..4] LEN, [5..6] NLEN.
                bad_nlen_glb[idat_off + 8U + 5U] ^= std::byte{0x01};
                const std::uint32_t new_crc = crc32(std::span<const std::byte>(
                    bad_nlen_glb.data() + idat_off + 4U, 4U + static_cast<std::size_t>(idat_len)));
                write32_be_at(
                    bad_nlen_glb, idat_off + 8U + static_cast<std::size_t>(idat_len), new_crc);
                const auto r_nlen = ImportTexturedModelFromGlb(bad_nlen_glb);
                Check(!r_nlen && r_nlen.error().code == InterchangeExportErrorCode::MalformedContainer,
                    "malformed zlib LEN/~NLEN complement mismatch fails ImportTexturedModelFromGlb");
            }

            // Negative: non-zero PNG scanline filter byte (filter=1 Sub, valid Adler-32 & CRC32).
            {
                auto bad_filter_glb = *tex_glb;
                const std::size_t idat_off = png_abs + 33U;
                const std::uint32_t idat_len =
                    read32_be(std::span<const std::byte>(bad_filter_glb), idat_off);
                const std::size_t scanlines_begin = idat_off + 8U + 7U;
                const std::size_t scanlines_len = static_cast<std::size_t>(idat_len) - 11U;
                bad_filter_glb[scanlines_begin] = std::byte{0x01};
                std::uint32_t s1 = 1U;
                std::uint32_t s2 = 0U;
                for (std::size_t i = 0U; i < scanlines_len; ++i)
                {
                    s1 = (s1 + std::to_integer<std::uint8_t>(bad_filter_glb[scanlines_begin + i])) %
                         65521U;
                    s2 = (s2 + s1) % 65521U;
                }
                write32_be_at(bad_filter_glb,
                    idat_off + 8U + static_cast<std::size_t>(idat_len) - 4U, (s2 << 16U) | s1);
                const std::uint32_t new_crc = crc32(std::span<const std::byte>(
                    bad_filter_glb.data() + idat_off + 4U, 4U + static_cast<std::size_t>(idat_len)));
                write32_be_at(
                    bad_filter_glb, idat_off + 8U + static_cast<std::size_t>(idat_len), new_crc);
                const auto r_filter = ImportTexturedModelFromGlb(bad_filter_glb);
                Check(!r_filter && r_filter.error().code == InterchangeExportErrorCode::InvalidImage,
                    "non-zero PNG scanline filter byte fails ImportTexturedModelFromGlb");
            }

            // Negative: compressed deflate block (BTYPE != 0, fixed Huffman bit 0x02 set).
            {
                auto bad_btype_glb = *tex_glb;
                const std::size_t idat_off = png_abs + 33U;
                const std::uint32_t idat_len =
                    read32_be(std::span<const std::byte>(bad_btype_glb), idat_off);
                bad_btype_glb[idat_off + 8U + 2U] |= std::byte{0x02};
                const std::uint32_t new_crc = crc32(std::span<const std::byte>(
                    bad_btype_glb.data() + idat_off + 4U, 4U + static_cast<std::size_t>(idat_len)));
                write32_be_at(
                    bad_btype_glb, idat_off + 8U + static_cast<std::size_t>(idat_len), new_crc);
                const auto r_btype = ImportTexturedModelFromGlb(bad_btype_glb);
                Check(!r_btype && r_btype.error().code == InterchangeExportErrorCode::InvalidImage,
                    "compressed deflate block (BTYPE != 0) fails ImportTexturedModelFromGlb");
            }
        }

        // Multi-block (>64 KiB) stored-block PNG inside GLB decodes bit-for-bit across blocks.
        {
            constexpr std::uint32_t kBigW = 128U;
            constexpr std::uint32_t kBigH = 130U;
            std::vector<std::uint8_t> big_rgba(kBigW * kBigH * 4U);
            for (std::size_t i = 0U; i < big_rgba.size(); ++i)
                big_rgba[i] = static_cast<std::uint8_t>((i * 29U + 7U) & 0xFFU);

            const auto big_glb = ExportTexturedMeshToGlb(TexturedMeshExportInput{
                .positions = positions,
                .uvs = uvs,
                .indices = indices,
                .rgba8_pixels = big_rgba,
                .texture_width = kBigW,
                .texture_height = kBigH,
            });
            Check(big_glb.has_value(), "multi-block (>64 KiB) textured GLB exports cleanly");
            if (big_glb)
            {
                const auto big_imp = ImportTexturedModelFromGlb(*big_glb);
                Check(big_imp.has_value() && big_imp->embedded_texture.has_value() &&
                          big_imp->embedded_texture->width == kBigW &&
                          big_imp->embedded_texture->height == kBigH &&
                          big_imp->embedded_texture->blocks.size() == 1U &&
                          big_imp->embedded_texture->blocks[0].planes.size() == 1U &&
                          big_imp->embedded_texture->blocks[0].planes[0].bytes.size() ==
                              big_rgba.size(),
                    "multi-block stored-block PNG inside GLB decodes with exact dimensions");
                if (big_imp && big_imp->embedded_texture.has_value())
                {
                    const auto& decoded_bytes = big_imp->embedded_texture->blocks[0].planes[0].bytes;
                    bool match = decoded_bytes.size() == big_rgba.size();
                    for (std::size_t i = 0U; match && i < big_rgba.size(); ++i)
                    {
                        if (std::to_integer<std::uint8_t>(decoded_bytes[i]) != big_rgba[i])
                            match = false;
                    }
                    Check(match,
                        "multi-block stored-block PNG inside GLB decodes every pixel bit-for-bit");
                }
            }
        }

        // UV-only GLB (no embedded PNG or materials): uvs populated, catalog & texture nullopt.
        {
            const auto uv_only_glb = ExportTexturedMeshToGlb(TexturedMeshExportInput{
                .positions = positions,
                .uvs = uvs,
                .indices = indices,
            });
            Check(uv_only_glb.has_value(), "UV-only GLB exports cleanly for textured importer");
            if (uv_only_glb)
            {
                const auto imp = ImportTexturedModelFromGlb(*uv_only_glb);
                Check(imp.has_value() && imp->has_texcoord_0 && imp->uvs == uvs &&
                          !imp->has_embedded_texture && !imp->embedded_texture.has_value() &&
                          !imp->material_catalog.has_value(),
                    "UV-only GLB populates uvs without fabricating material_catalog or texture");
            }
        }
    }

    // 3. External image URI rejection & clean-room material naming (never leaks host paths).
    {
        std::vector<std::byte> bin;
        for (const Float3IR& v : std::array<Float3IR, 3>{
                 Float3IR{0.0F, 0.0F, 0.0F},
                 Float3IR{1.0F, 0.0F, 0.0F},
                 Float3IR{0.0F, 1.0F, 0.0F},
             })
        {
            put_f32_le(bin, v.x);
            put_f32_le(bin, v.y);
            put_f32_le(bin, v.z);
        }
        put16_le(bin, 0U);
        put16_le(bin, 1U);
        put16_le(bin, 2U);
        put16_le(bin, 0U); // align to 44

        // External image URI rejected.
        const std::string ext_img_uri_json =
            "{\"asset\":{\"version\":\"2.0\"},"
            "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1,\"mode\":4}]}],"
            "\"images\":[{\"uri\":\"file:///C:/secret/tex.png\"}],"
            "\"buffers\":[{\"byteLength\":42}],"
            "\"bufferViews\":["
            "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36,\"target\":34962},"
            "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":6,\"target\":34963}],"
            "\"accessors\":["
            "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
            "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}]}";
        const auto r_uri = ImportTexturedModelFromGlb(assemble_glb(ext_img_uri_json, bin));
        Check(!r_uri && r_uri.error().code == InterchangeExportErrorCode::MalformedContainer,
            "external image URI rejected by ImportTexturedModelFromGlb");

        // Host path in glTF material name never leaks into MaterialCatalogIR.
        const std::string leaky_mat_json =
            "{\"asset\":{\"version\":\"2.0\"},"
            "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1,\"material\":0,\"mode\":4}]}],"
            "\"materials\":[{\"name\":\"C:/" "Users/canary_host_leak/secret.png\"}],"
            "\"buffers\":[{\"byteLength\":42}],"
            "\"bufferViews\":["
            "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36,\"target\":34962},"
            "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":6,\"target\":34963}],"
            "\"accessors\":["
            "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
            "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}]}";
        const auto r_mat = ImportTexturedModelFromGlb(assemble_glb(leaky_mat_json, bin));
        Check(r_mat.has_value() && r_mat->material_catalog.has_value() &&
                  r_mat->material_catalog->names == std::vector<std::string>{"mat_0"} &&
                  r_mat->material_catalog->materials.size() == 1U &&
                  r_mat->material_catalog->materials[0].name_count == 1U &&
                  r_mat->material_catalog->materials[0].name_indices ==
                      std::array<std::uint32_t, 3>{0U, 0U, 0U},
            "glTF untrusted material name is replaced by clean-room mat_0 without leaking host paths");

        // Unsupported image mimeType (image/jpeg) rejected with InvalidImage.
        std::vector<std::byte> jpeg_bin = bin;
        put32_be(jpeg_bin, 0xFFD8FFE0U);
        const std::string jpeg_json =
            "{\"asset\":{\"version\":\"2.0\"},"
            "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1,\"mode\":4}]}],"
            "\"images\":[{\"bufferView\":2,\"mimeType\":\"image/jpeg\"}],"
            "\"buffers\":[{\"byteLength\":48}],"
            "\"bufferViews\":["
            "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36,\"target\":34962},"
            "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":6,\"target\":34963},"
            "{\"buffer\":0,\"byteOffset\":44,\"byteLength\":4}],"
            "\"accessors\":["
            "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
            "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}]}";
        const auto r_jpeg = ImportTexturedModelFromGlb(assemble_glb(jpeg_json, jpeg_bin));
        Check(!r_jpeg && r_jpeg.error().code == InterchangeExportErrorCode::InvalidImage,
            "non-PNG embedded image mimeType rejected by ImportTexturedModelFromGlb");

        // Out-of-bounds embedded image bufferView rejected with MalformedContainer.
        const std::string oob_img_json =
            "{\"asset\":{\"version\":\"2.0\"},"
            "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1,\"mode\":4}]}],"
            "\"images\":[{\"bufferView\":2,\"mimeType\":\"image/png\"}],"
            "\"buffers\":[{\"byteLength\":48}],"
            "\"bufferViews\":["
            "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36,\"target\":34962},"
            "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":6,\"target\":34963},"
            "{\"buffer\":0,\"byteOffset\":44,\"byteLength\":64}],"
            "\"accessors\":["
            "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
            "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}]}";
        const auto r_oob_img = ImportTexturedModelFromGlb(assemble_glb(oob_img_json, jpeg_bin));
        Check(!r_oob_img &&
                  r_oob_img.error().code == InterchangeExportErrorCode::MalformedContainer,
            "out-of-bounds embedded image bufferView rejected by ImportTexturedModelFromGlb");
    }

    // 4. Deduplicated aliased images[] entries pass cleanly while corrupt non-chosen unique
    //    secondary image slices are still rejected by both importer and validator.
    {
        const std::array<std::uint8_t, 16U> rgba2x2{
            255U, 0U, 0U, 255U, 0U, 255U, 0U, 255U,
            0U, 0U, 255U, 255U, 255U, 255U, 255U, 255U,
        };
        const auto png_valid = ExportRgba8ToPng(2U, 2U, rgba2x2);
        Check(png_valid.has_value(), "2x2 PNG exports cleanly for aliased/secondary image tests");
        if (png_valid)
        {
            std::vector<std::byte> geom_bin;
            for (const Float3IR& v : std::array<Float3IR, 3>{
                     Float3IR{0.0F, 0.0F, 0.0F},
                     Float3IR{1.0F, 0.0F, 0.0F},
                     Float3IR{0.0F, 1.0F, 0.0F},
                 })
            {
                put_f32_le(geom_bin, v.x);
                put_f32_le(geom_bin, v.y);
                put_f32_le(geom_bin, v.z);
            }
            for (const std::array<float, 2>& uv : std::array<std::array<float, 2>, 3>{
                     std::array<float, 2>{0.0F, 0.0F},
                     std::array<float, 2>{1.0F, 0.0F},
                     std::array<float, 2>{0.0F, 1.0F},
                 })
            {
                put_f32_le(geom_bin, uv[0]);
                put_f32_le(geom_bin, uv[1]);
            }
            put32_le(geom_bin, 0U);
            put32_le(geom_bin, 1U);
            put32_le(geom_bin, 2U);

            // Aliased images[0..7] pointing to the same valid PNG bufferView.
            std::vector<std::byte> aliased_bin = geom_bin;
            const std::size_t png0_off = aliased_bin.size();
            aliased_bin.insert(aliased_bin.end(), png_valid->begin(), png_valid->end());
            std::string aliased_images = "[";
            for (std::size_t i = 0U; i < 8U; ++i)
            {
                if (i > 0U)
                    aliased_images += ",";
                aliased_images += "{\"bufferView\":3,\"mimeType\":\"image/png\"}";
            }
            aliased_images += "]";
            const std::string aliased_json =
                "{\"asset\":{\"version\":\"2.0\"},"
                "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"TEXCOORD_0\":1},"
                "\"indices\":2,\"material\":0,\"mode\":4}]}],"
                "\"materials\":[{\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":0}}}],"
                "\"textures\":[{\"source\":5}],"
                "\"images\":" + aliased_images + ","
                "\"buffers\":[{\"byteLength\":" + std::to_string(aliased_bin.size()) + "}],"
                "\"bufferViews\":["
                "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36,\"target\":34962},"
                "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":24,\"target\":34962},"
                "{\"buffer\":0,\"byteOffset\":60,\"byteLength\":12,\"target\":34963},"
                "{\"buffer\":0,\"byteOffset\":" + std::to_string(png0_off) +
                ",\"byteLength\":" + std::to_string(png_valid->size()) + "}],"
                "\"accessors\":["
                "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
                "{\"bufferView\":1,\"componentType\":5126,\"count\":3,\"type\":\"VEC2\"},"
                "{\"bufferView\":2,\"componentType\":5125,\"count\":3,\"type\":\"SCALAR\"}]}";
            const auto aliased_glb = assemble_glb(aliased_json, aliased_bin);
            const auto val_aliased = ValidateTexturedGlbContainer(aliased_glb);
            const auto imp_aliased = ImportTexturedModelFromGlb(aliased_glb);
            Check(val_aliased.has_value() && val_aliased->has_embedded_png,
                "aliased images[] sharing one PNG slice passes ValidateTexturedGlbContainer");
            Check(imp_aliased.has_value() && imp_aliased->has_embedded_texture &&
                      imp_aliased->embedded_texture.has_value() &&
                      imp_aliased->embedded_texture->width == 2U &&
                      imp_aliased->embedded_texture->height == 2U,
                "aliased images[] with non-zero chosen_img decodes once cleanly in ImportTexturedModelFromGlb");

            // Corrupt non-chosen unique secondary image slice is still rejected.
            std::vector<std::byte> two_png_bin = aliased_bin;
            const std::size_t png1_off = two_png_bin.size();
            two_png_bin.insert(two_png_bin.end(), png_valid->begin(), png_valid->end());
            two_png_bin.back() ^= std::byte{0x01};
            const std::string two_png_json =
                "{\"asset\":{\"version\":\"2.0\"},"
                "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"TEXCOORD_0\":1},"
                "\"indices\":2,\"material\":0,\"mode\":4}]}],"
                "\"materials\":[{\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":0}}}],"
                "\"textures\":[{\"source\":0}],"
                "\"images\":["
                "{\"bufferView\":3,\"mimeType\":\"image/png\"},"
                "{\"bufferView\":4,\"mimeType\":\"image/png\"}],"
                "\"buffers\":[{\"byteLength\":" + std::to_string(two_png_bin.size()) + "}],"
                "\"bufferViews\":["
                "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36,\"target\":34962},"
                "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":24,\"target\":34962},"
                "{\"buffer\":0,\"byteOffset\":60,\"byteLength\":12,\"target\":34963},"
                "{\"buffer\":0,\"byteOffset\":" + std::to_string(png0_off) +
                ",\"byteLength\":" + std::to_string(png_valid->size()) + "},"
                "{\"buffer\":0,\"byteOffset\":" + std::to_string(png1_off) +
                ",\"byteLength\":" + std::to_string(png_valid->size()) + "}],"
                "\"accessors\":["
                "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
                "{\"bufferView\":1,\"componentType\":5126,\"count\":3,\"type\":\"VEC2\"},"
                "{\"bufferView\":2,\"componentType\":5125,\"count\":3,\"type\":\"SCALAR\"}]}";
            const auto two_png_glb = assemble_glb(two_png_json, two_png_bin);
            const auto val_corrupt_sec = ValidateTexturedGlbContainer(two_png_glb);
            const auto imp_corrupt_sec = ImportTexturedModelFromGlb(two_png_glb);
            Check(!val_corrupt_sec &&
                      val_corrupt_sec.error().code == InterchangeExportErrorCode::ChecksumMismatch,
                "corrupt non-chosen unique image rejected by ValidateTexturedGlbContainer");
            Check(!imp_corrupt_sec &&
                      imp_corrupt_sec.error().code == InterchangeExportErrorCode::ChecksumMismatch,
                "corrupt non-chosen unique image rejected by ImportTexturedModelFromGlb");
        }
    }
}

void TestSkinnedGlbExportAndImport()
{
    auto make_translation_matrix = [](const float tx, const float ty, const float tz) {
        Matrix4x4IR m = kIdentityMatrix4x4IR;
        m.row_major[3] = tx;
        m.row_major[7] = ty;
        m.row_major[11] = tz;
        return m;
    };

    SkinnedModelGlbInput input{};
    input.model.mesh.positions = {
        Float3IR{0.0F, 0.0F, 0.0F},
        Float3IR{1.0F, 0.0F, 0.0F},
        Float3IR{1.0F, 2.0F, 0.0F},
        Float3IR{0.0F, 2.0F, 0.0F},
    };
    input.model.mesh.triangle_indices = {0U, 1U, 2U, 0U, 2U, 3U};

    SkeletonIR skel{};
    skel.joints = {
        JointIR{
            .name = "root",
            .parent_index = std::nullopt,
            .local_bind_transform = make_translation_matrix(0.0F, 0.0F, 0.0F),
        },
        JointIR{
            .name = "spine",
            .parent_index = 0U,
            .local_bind_transform = make_translation_matrix(0.0F, 1.0F, 0.0F),
        },
        JointIR{
            .name = "arm_r",
            .parent_index = 1U,
            .local_bind_transform = make_translation_matrix(0.5F, 0.5F, 0.0F),
        },
    };
    input.model.skeleton = skel;

    std::vector<SkinInfluenceIR> influences(4U);
    influences[0] = SkinInfluenceIR{
        .joint_indices = {0U, 0U, 0U, 0U},
        .weights = {1.0F, 0.0F, 0.0F, 0.0F},
        .used_influences = 1U,
    };
    influences[1] = SkinInfluenceIR{
        .joint_indices = {0U, 1U, 0U, 0U},
        .weights = {0.75F, 0.25F, 0.0F, 0.0F},
        .used_influences = 2U,
    };
    influences[2] = SkinInfluenceIR{
        .joint_indices = {1U, 2U, 0U, 0U},
        .weights = {0.5F, 0.5F, 0.0F, 0.0F},
        .used_influences = 2U,
    };
    influences[3] = SkinInfluenceIR{
        .joint_indices = {2U, 0U, 0U, 0U},
        .weights = {1.0F, 0.0F, 0.0F, 0.0F},
        .used_influences = 1U,
    };
    input.model.skin_influences = influences;

    const float s45 = 0.70710678F;
    CookedAnimationClipIR walk_clip{};
    walk_clip.clip_name = "walk_cycle";
    walk_clip.duration_seconds = 1.5F;
    walk_clip.looping = true;
    walk_clip.joint_count = 3U;
    walk_clip.tracks = {
        CookedAnimationTrackIR{
            .joint_index = 1U,
            .keyframes = {
                CookedAnimationKeyframeIR{
                    .time_seconds = 0.0F,
                    .translation = {0.0F, 1.0F, 0.0F},
                    .rotation_xyzw = {0.0F, 0.0F, 0.0F, 1.0F},
                    .scale = {1.0F, 1.0F, 1.0F},
                },
                CookedAnimationKeyframeIR{
                    .time_seconds = 1.0F,
                    .translation = {0.0F, 1.25F, 0.1F},
                    .rotation_xyzw = {0.0F, s45, 0.0F, s45},
                    .scale = {1.0F, 1.0F, 1.0F},
                },
            },
        },
        CookedAnimationTrackIR{
            .joint_index = 2U,
            .keyframes = {
                CookedAnimationKeyframeIR{
                    .time_seconds = 0.0F,
                    .translation = {0.5F, 0.5F, 0.0F},
                    .rotation_xyzw = {0.0F, 0.0F, 0.0F, 1.0F},
                    .scale = {1.0F, 1.0F, 1.0F},
                },
                CookedAnimationKeyframeIR{
                    .time_seconds = 0.75F,
                    .translation = {0.5F, 0.75F, -0.25F},
                    .rotation_xyzw = {s45, 0.0F, 0.0F, s45},
                    .scale = {1.0F, 1.1F, 1.0F},
                },
            },
        },
    };
    input.animations.push_back(walk_clip);

    // 1. Full export -> container validation -> import -> deterministic re-export round-trip.
    {
        const auto glb = ExportSkinnedModelToGlb(input);
        Check(glb.has_value(), "ExportSkinnedModelToGlb succeeds on valid skinned + animated model");
        if (glb)
        {
            const auto summary = ValidateGlbContainer(*glb);
            Check(summary.has_value(), "skinned GLB passes ValidateGlbContainer");

            const auto imported = ImportSkinnedModelFromGlb(*glb);
            Check(imported.has_value(), "ImportSkinnedModelFromGlb succeeds on exported skinned GLB");
            if (imported)
            {
                Check(imported->has_skin, "imported skinned GLB sets has_skin=true");
                Check(imported->model == input.model,
                    "imported skinned GLB preserves exact mesh, skeleton, and skin influences");
                Check(imported->animations == input.animations,
                    "imported skinned GLB preserves exact animation clips and TRS keyframes");

                const auto reexported = ExportSkinnedModelToGlb(SkinnedModelGlbInput{
                    .model = imported->model,
                    .animations = imported->animations,
                });
                Check(reexported.has_value() && *reexported == *glb,
                    "re-exporting imported skinned model yields bit-identical GLB");
            }
        }
    }

    // 2. Static GLB imports cleanly via ImportSkinnedModelFromGlb with has_skin=false.
    {
        const auto static_glb = ExportModelToGlb(ModelIR{.mesh = input.model.mesh});
        Check(static_glb.has_value(), "static ModelIR exports cleanly");
        if (static_glb)
        {
            const auto imported = ImportSkinnedModelFromGlb(*static_glb);
            Check(imported.has_value() && !imported->has_skin &&
                      !imported->model.skeleton.has_value() &&
                      !imported->model.skin_influences.has_value() &&
                      imported->animations.empty() &&
                      imported->model.mesh == input.model.mesh,
                "static GLB imports via ImportSkinnedModelFromGlb with has_skin=false");
        }
    }

    // 3. Export rejection checks.
    {
        SkinnedModelGlbInput bad = input;
        bad.model.skeleton.reset();
        const auto res = ExportSkinnedModelToGlb(bad);
        Check(!res && res.error().code == InterchangeExportErrorCode::InvalidGeometry,
            "skinned export rejects skin influences / animations without skeleton");
    }
    {
        SkinnedModelGlbInput bad = input;
        bad.model.skeleton->joints[1].local_bind_transform = Matrix4x4IR{}; // zero matrix -> singular
        const auto res = ExportSkinnedModelToGlb(bad);
        Check(!res && res.error().code == InterchangeExportErrorCode::InvalidGeometry,
            "skinned export rejects singular joint bind matrix");
    }
    {
        SkinnedModelGlbInput bad = input;
        bad.model.skin_influences->at(0).joint_indices[0] = 9U;
        const auto res = ExportSkinnedModelToGlb(bad);
        Check(!res && res.error().code == InterchangeExportErrorCode::InvalidGeometry,
            "skinned export rejects out-of-range skin influence joint index");
    }
    {
        SkinnedModelGlbInput bad = input;
        bad.model.skin_influences->at(0).weights[0] = std::numeric_limits<float>::quiet_NaN();
        const auto res = ExportSkinnedModelToGlb(bad);
        Check(!res && res.error().code == InterchangeExportErrorCode::NonFiniteValue,
            "skinned export rejects NaN skin weight");
    }
    {
        SkinnedModelGlbInput bad = input;
        bad.animations[0].tracks[0].keyframes[0].rotation_xyzw = {2.0F, 0.0F, 0.0F, 0.0F};
        const auto res = ExportSkinnedModelToGlb(bad);
        Check(!res && res.error().code == InterchangeExportErrorCode::InvalidGeometry,
            "skinned export rejects unnormalized animation quaternion");
    }
    {
        SkinnedModelGlbInput bad = input;
        bad.animations.clear();
        bad.model.skeleton->joints.clear();
        for (std::uint32_t j = 0U; j <= kGlbSkinnedHardMaxJoints; ++j)
        {
            bad.model.skeleton->joints.push_back(JointIR{
                .name = "j" + std::to_string(j),
                .parent_index = std::nullopt,
                .local_bind_transform = kIdentityMatrix4x4IR,
            });
        }
        const auto res = ExportSkinnedModelToGlb(bad);
        Check(!res && res.error().code == InterchangeExportErrorCode::LimitExceeded,
            "skinned export rejects skeleton exceeding 256 joints");
    }
    {
        SkinnedModelGlbInput bad = input;
        bad.animations.assign(kGlbSkinnedHardMaxAnimations + 1U, walk_clip);
        const auto res = ExportSkinnedModelToGlb(bad);
        Check(!res && res.error().code == InterchangeExportErrorCode::LimitExceeded,
            "skinned export rejects animation count exceeding 32 clips");
    }

    // 4. Hand-crafted malformed GLB import rejection checks (cyclic hierarchy, OOB joint, bad quat, NaN weight).
    auto put32_le = [](std::vector<std::byte>& out, const std::uint32_t v) {
        out.push_back(static_cast<std::byte>(v & 0xFFU));
        out.push_back(static_cast<std::byte>((v >> 8U) & 0xFFU));
        out.push_back(static_cast<std::byte>((v >> 16U) & 0xFFU));
        out.push_back(static_cast<std::byte>((v >> 24U) & 0xFFU));
    };
    auto put_f32_le = [&](std::vector<std::byte>& out, const float v) {
        put32_le(out, std::bit_cast<std::uint32_t>(v));
    };
    auto assemble_glb = [&](const std::string_view json_raw,
                            const std::vector<std::byte>& bin_raw) {
        std::string json(json_raw);
        while ((json.size() % 4U) != 0U)
            json.push_back(' ');
        std::vector<std::byte> bin = bin_raw;
        while ((bin.size() % 4U) != 0U)
            bin.push_back(std::byte{0});
        const std::uint32_t total =
            static_cast<std::uint32_t>(12U + 8U + json.size() + 8U + bin.size());
        std::vector<std::byte> out;
        out.reserve(total);
        put32_le(out, 0x46546C67U);
        put32_le(out, 2U);
        put32_le(out, total);
        put32_le(out, static_cast<std::uint32_t>(json.size()));
        put32_le(out, 0x4E4F534AU);
        for (const char ch : json)
            out.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
        put32_le(out, static_cast<std::uint32_t>(bin.size()));
        put32_le(out, 0x004E4942U);
        out.insert(out.end(), bin.begin(), bin.end());
        return out;
    };

    // Minimal 1-triangle BIN: 3 pos (36B) + 3 u32 idx (12B) + 3x4 u8 joints (12B) + 3x4 f32 weights (48B) = 108B.
    auto make_minimal_bin = [&](const std::uint8_t j0, const float w0) {
        std::vector<std::byte> bin;
        for (const Float3IR& p : std::array<Float3IR, 3>{
                 Float3IR{0.0F, 0.0F, 0.0F},
                 Float3IR{1.0F, 0.0F, 0.0F},
                 Float3IR{0.0F, 1.0F, 0.0F},
             })
        {
            put_f32_le(bin, p.x);
            put_f32_le(bin, p.y);
            put_f32_le(bin, p.z);
        }
        put32_le(bin, 0U);
        put32_le(bin, 1U);
        put32_le(bin, 2U);
        for (std::size_t i = 0U; i < 3U; ++i)
        {
            bin.push_back(static_cast<std::byte>(j0));
            bin.push_back(std::byte{0});
            bin.push_back(std::byte{0});
            bin.push_back(std::byte{0});
        }
        for (std::size_t i = 0U; i < 3U; ++i)
        {
            put_f32_le(bin, w0);
            put_f32_le(bin, 0.0F);
            put_f32_le(bin, 0.0F);
            put_f32_le(bin, 0.0F);
        }
        return bin;
    };

    // 4a. Cyclic node graph (node 1 -> child 2 -> child 1) rejected.
    {
        const auto bin = make_minimal_bin(0U, 1.0F);
        const std::string_view cyclic_json =
            "{\"asset\":{\"version\":\"2.0\"},"
            "\"nodes\":[{\"mesh\":0,\"skin\":0},{\"name\":\"a\",\"children\":[2]},{\"name\":\"b\",\"children\":[1]}],"
            "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"JOINTS_0\":2,\"WEIGHTS_0\":3},\"indices\":1,\"mode\":4}]}],"
            "\"skins\":[{\"joints\":[1,2]}],"
            "\"buffers\":[{\"byteLength\":108}],"
            "\"bufferViews\":["
            "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
            "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":12},"
            "{\"buffer\":0,\"byteOffset\":48,\"byteLength\":12},"
            "{\"buffer\":0,\"byteOffset\":60,\"byteLength\":48}],"
            "\"accessors\":["
            "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
            "{\"bufferView\":1,\"componentType\":5125,\"count\":3,\"type\":\"SCALAR\"},"
            "{\"bufferView\":2,\"componentType\":5121,\"count\":3,\"type\":\"VEC4\"},"
            "{\"bufferView\":3,\"componentType\":5126,\"count\":3,\"type\":\"VEC4\"}]}";
        const auto res = ImportSkinnedModelFromGlb(assemble_glb(cyclic_json, bin));
        Check(!res && res.error().code == InterchangeExportErrorCode::InvalidGeometry,
            "skinned importer rejects cyclic joint parent hierarchy");
    }

    // 4b. Out-of-range JOINTS_0 joint index rejected.
    {
        const auto bin = make_minimal_bin(5U, 1.0F);
        const std::string_view valid_skin_json =
            "{\"asset\":{\"version\":\"2.0\"},"
            "\"nodes\":[{\"mesh\":0,\"skin\":0},{\"name\":\"root\",\"translation\":[0,1,0]}],"
            "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"JOINTS_0\":2,\"WEIGHTS_0\":3},\"indices\":1,\"mode\":4}]}],"
            "\"skins\":[{\"joints\":[1]}],"
            "\"buffers\":[{\"byteLength\":108}],"
            "\"bufferViews\":["
            "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
            "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":12},"
            "{\"buffer\":0,\"byteOffset\":48,\"byteLength\":12},"
            "{\"buffer\":0,\"byteOffset\":60,\"byteLength\":48}],"
            "\"accessors\":["
            "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
            "{\"bufferView\":1,\"componentType\":5125,\"count\":3,\"type\":\"SCALAR\"},"
            "{\"bufferView\":2,\"componentType\":5121,\"count\":3,\"type\":\"VEC4\"},"
            "{\"bufferView\":3,\"componentType\":5126,\"count\":3,\"type\":\"VEC4\"}]}";
        const auto res = ImportSkinnedModelFromGlb(assemble_glb(valid_skin_json, bin));
        Check(!res && res.error().code == InterchangeExportErrorCode::InvalidGeometry,
            "skinned importer rejects out-of-range JOINTS_0 index");

        // 4c. NaN weight rejected.
        const auto nan_bin = make_minimal_bin(0U, std::numeric_limits<float>::quiet_NaN());
        const auto res_nan = ImportSkinnedModelFromGlb(assemble_glb(valid_skin_json, nan_bin));
        Check(!res_nan && res_nan.error().code == InterchangeExportErrorCode::NonFiniteValue,
            "skinned importer rejects NaN weight in WEIGHTS_0");

        // 4d. Valid UBYTE JOINTS_0 + TRS node succeeds!
        const auto ok_bin = make_minimal_bin(0U, 1.0F);
        const auto res_ok = ImportSkinnedModelFromGlb(assemble_glb(valid_skin_json, ok_bin));
        Check(res_ok.has_value() && res_ok->has_skin && res_ok->model.skeleton.has_value() &&
                  res_ok->model.skeleton->joints.size() == 1U &&
                  res_ok->model.skeleton->joints[0].local_bind_transform.row_major[7] == 1.0F,
            "skinned importer supports UBYTE JOINTS_0 and TRS joint nodes");
    }

    // 4e. Unnormalized node TRS quaternion rejected.
    {
        const auto bin = make_minimal_bin(0U, 1.0F);
        const std::string_view bad_quat_json =
            "{\"asset\":{\"version\":\"2.0\"},"
            "\"nodes\":[{\"mesh\":0,\"skin\":0},{\"name\":\"root\",\"rotation\":[0,0,0,2]}],"
            "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"JOINTS_0\":2,\"WEIGHTS_0\":3},\"indices\":1,\"mode\":4}]}],"
            "\"skins\":[{\"joints\":[1]}],"
            "\"buffers\":[{\"byteLength\":108}],"
            "\"bufferViews\":["
            "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
            "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":12},"
            "{\"buffer\":0,\"byteOffset\":48,\"byteLength\":12},"
            "{\"buffer\":0,\"byteOffset\":60,\"byteLength\":48}],"
            "\"accessors\":["
            "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
            "{\"bufferView\":1,\"componentType\":5125,\"count\":3,\"type\":\"SCALAR\"},"
            "{\"bufferView\":2,\"componentType\":5121,\"count\":3,\"type\":\"VEC4\"},"
            "{\"bufferView\":3,\"componentType\":5126,\"count\":3,\"type\":\"VEC4\"}]}";
        const auto res = ImportSkinnedModelFromGlb(assemble_glb(bad_quat_json, bin));
        Check(!res && res.error().code == InterchangeExportErrorCode::InvalidGeometry,
            "skinned importer rejects unnormalized joint rotation quaternion");
    }
}
} // namespace

int main()
{
    TestGlbExportersAndValidation();
    TestTexturedGlbExporterAndValidation();
    TestGlbSpatialMeshImporter();
    TestMultiPrimitiveAndTexturedGlbImporter();
    TestSkinnedGlbExportAndImport();
    TestWavExporterAndRoundTrip();
    TestPngExporterAndValidation();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " interchange exporter test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_interchange_exporters_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
