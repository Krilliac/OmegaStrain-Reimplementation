#include "omega/asset/interchange_exporters.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <span>
#include <string_view>
#include <vector>

namespace
{
using omega::asset::ExportLimits;
using omega::asset::ExportModelToGlb;
using omega::asset::ExportMonoPcm16ToWav;
using omega::asset::ExportRgba8ToPng;
using omega::asset::ExportSpatialMeshToGlb;
using omega::asset::Float3IR;
using omega::asset::InterchangeExportErrorCode;
using omega::asset::InterchangeExportErrorCodeName;
using omega::asset::ModelIR;
using omega::asset::MonoPcm16IR;
using omega::asset::SpatialMeshIR;
using omega::asset::SpatialTriangleIR;
using omega::asset::ValidateAndReadWavMonoPcm16;
using omega::asset::ValidateGlbContainer;
using omega::asset::ValidatePngContainer;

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
} // namespace

int main()
{
    TestGlbExportersAndValidation();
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
