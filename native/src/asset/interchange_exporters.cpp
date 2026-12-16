#include "omega/asset/interchange_exporters.h"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace omega::asset
{
namespace
{
constexpr std::uint32_t kGlbMagic = 0x46546C67U;       // "glTF"
constexpr std::uint32_t kGlbVersion = 2U;
constexpr std::uint32_t kGlbChunkJson = 0x4E4F534AU;   // "JSON"
constexpr std::uint32_t kGlbChunkBin = 0x004E4942U;    // "BIN\0"
constexpr std::uint32_t kGltfComponentUnsignedInt = 5125U;
constexpr std::uint32_t kGltfComponentFloat = 5126U;
constexpr std::uint32_t kGltfTargetArrayBuffer = 34962U;
constexpr std::uint32_t kGltfTargetElementArrayBuffer = 34963U;

constexpr std::array<std::uint8_t, 8U> kPngSignature{
    0x89U, 0x50U, 0x4EU, 0x47U, 0x0DU, 0x0AU, 0x1AU, 0x0AU,
};
constexpr std::uint32_t kAdler32Modulus = 65521U;
constexpr std::size_t kZlibStoredBlockMaxBytes = 65535U;

[[nodiscard]] ExportLimits TightenLimits(const ExportLimits& requested) noexcept
{
    return ExportLimits{
        .maximum_output_bytes =
            std::min(requested.maximum_output_bytes, kInterchangeHardMaxOutputBytes),
        .maximum_vertices = std::min(requested.maximum_vertices, kInterchangeHardMaxVertices),
        .maximum_triangles = std::min(requested.maximum_triangles, kInterchangeHardMaxTriangles),
        .maximum_audio_samples =
            std::min(requested.maximum_audio_samples, kInterchangeHardMaxAudioSamples),
        .maximum_image_dimension =
            std::min(requested.maximum_image_dimension, kInterchangeHardMaxImageDimension),
    };
}

[[nodiscard]] InterchangeExportError MakeError(
    const InterchangeExportErrorCode code, const std::string_view message) noexcept
{
    try
    {
        return InterchangeExportError{
            .code = code,
            .message = std::string(message),
        };
    }
    catch (...)
    {
        return InterchangeExportError{
            .code = code,
            .message = {},
        };
    }
}

[[nodiscard]] bool CheckedAdd(
    const std::uint64_t left, const std::uint64_t right, std::uint64_t& result) noexcept
{
    if (right > std::numeric_limits<std::uint64_t>::max() - left)
        return false;
    result = left + right;
    return true;
}

[[nodiscard]] bool CheckedMul(
    const std::uint64_t left, const std::uint64_t right, std::uint64_t& result) noexcept
{
    if (left != 0U && right > std::numeric_limits<std::uint64_t>::max() / left)
        return false;
    result = left * right;
    return true;
}

[[nodiscard]] std::uint8_t ByteAt(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept
{
    return std::to_integer<std::uint8_t>(bytes[offset]);
}

[[nodiscard]] std::uint16_t ReadLe16(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept
{
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(ByteAt(bytes, offset)) |
        (static_cast<std::uint16_t>(ByteAt(bytes, offset + 1U)) << 8U));
}

[[nodiscard]] std::uint32_t ReadLe32(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept
{
    return static_cast<std::uint32_t>(ByteAt(bytes, offset)) |
           (static_cast<std::uint32_t>(ByteAt(bytes, offset + 1U)) << 8U) |
           (static_cast<std::uint32_t>(ByteAt(bytes, offset + 2U)) << 16U) |
           (static_cast<std::uint32_t>(ByteAt(bytes, offset + 3U)) << 24U);
}

[[nodiscard]] std::uint32_t ReadBe32(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept
{
    return (static_cast<std::uint32_t>(ByteAt(bytes, offset)) << 24U) |
           (static_cast<std::uint32_t>(ByteAt(bytes, offset + 1U)) << 16U) |
           (static_cast<std::uint32_t>(ByteAt(bytes, offset + 2U)) << 8U) |
           static_cast<std::uint32_t>(ByteAt(bytes, offset + 3U));
}

void AppendLe16(std::vector<std::byte>& out, const std::uint16_t value)
{
    out.push_back(static_cast<std::byte>(value & 0xFFU));
    out.push_back(static_cast<std::byte>((value >> 8U) & 0xFFU));
}

void AppendLe32(std::vector<std::byte>& out, const std::uint32_t value)
{
    out.push_back(static_cast<std::byte>(value & 0xFFU));
    out.push_back(static_cast<std::byte>((value >> 8U) & 0xFFU));
    out.push_back(static_cast<std::byte>((value >> 16U) & 0xFFU));
    out.push_back(static_cast<std::byte>((value >> 24U) & 0xFFU));
}

void AppendBe32(std::vector<std::byte>& out, const std::uint32_t value)
{
    out.push_back(static_cast<std::byte>((value >> 24U) & 0xFFU));
    out.push_back(static_cast<std::byte>((value >> 16U) & 0xFFU));
    out.push_back(static_cast<std::byte>((value >> 8U) & 0xFFU));
    out.push_back(static_cast<std::byte>(value & 0xFFU));
}

void AppendF32Le(std::vector<std::byte>& out, const float value)
{
    AppendLe32(out, std::bit_cast<std::uint32_t>(value));
}

void AppendAscii(std::vector<std::byte>& out, const std::string_view text)
{
    for (const char ch : text)
        out.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
}

[[nodiscard]] float CanonicalizeZero(const float value) noexcept
{
    return value == 0.0F ? 0.0F : value;
}

[[nodiscard]] bool FormatJsonFloat(std::string& out, float value)
{
    if (!std::isfinite(value))
        return false;
    value = CanonicalizeZero(value);
    std::array<char, 48U> buffer{};
    const auto result = std::to_chars(
        buffer.data(), buffer.data() + buffer.size(), value, std::chars_format::general, 9);
    if (result.ec != std::errc{})
        return false;
    out.append(buffer.data(), static_cast<std::size_t>(result.ptr - buffer.data()));
    return true;
}

[[nodiscard]] std::uint32_t UpdateCrc32(
    std::uint32_t crc, const std::span<const std::byte> data) noexcept
{
    for (const std::byte b : data)
    {
        crc ^= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b));
        for (unsigned bit = 0U; bit < 8U; ++bit)
        {
            const std::uint32_t mask = 0U - (crc & 1U);
            crc = (crc >> 1U) ^ (0xEDB88320U & mask);
        }
    }
    return crc;
}

[[nodiscard]] std::uint32_t ComputeCrc32(const std::span<const std::byte> data) noexcept
{
    return ~UpdateCrc32(0xFFFFFFFFU, data);
}

void AppendPngChunk(std::vector<std::byte>& out, const std::string_view type,
    const std::span<const std::byte> payload)
{
    AppendBe32(out, static_cast<std::uint32_t>(payload.size()));
    const std::size_t type_offset = out.size();
    AppendAscii(out, type);
    out.insert(out.end(), payload.begin(), payload.end());
    const std::uint32_t crc = ComputeCrc32(
        std::span<const std::byte>(out.data() + type_offset, 4U + payload.size()));
    AppendBe32(out, crc);
}

[[nodiscard]] InterchangeResult<std::vector<std::byte>> ExportIndexedTrianglesToGlb(
    const std::span<const Float3IR> positions, const std::span<const std::uint32_t> indices,
    const ExportLimits& requested_limits) noexcept
{
    const ExportLimits limits = TightenLimits(requested_limits);
    if (positions.empty() || indices.empty())
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::EmptyInput, "mesh export requires vertices and triangles"));
    }
    if ((indices.size() % 3U) != 0U)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
            "mesh triangle index count must be a multiple of three"));
    }

    const std::uint64_t vertex_count = positions.size();
    const std::uint64_t triangle_count = indices.size() / 3U;
    if (vertex_count > limits.maximum_vertices || triangle_count > limits.maximum_triangles)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
            "mesh exceeds exporter vertex or triangle budget"));
    }

    Float3IR min_bound{
        .x = std::numeric_limits<float>::infinity(),
        .y = std::numeric_limits<float>::infinity(),
        .z = std::numeric_limits<float>::infinity(),
    };
    Float3IR max_bound{
        .x = -std::numeric_limits<float>::infinity(),
        .y = -std::numeric_limits<float>::infinity(),
        .z = -std::numeric_limits<float>::infinity(),
    };
    for (const Float3IR& vertex : positions)
    {
        if (!std::isfinite(vertex.x) || !std::isfinite(vertex.y) || !std::isfinite(vertex.z))
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue,
                "mesh contains a non-finite vertex coordinate"));
        }
        min_bound.x = std::min(min_bound.x, CanonicalizeZero(vertex.x));
        min_bound.y = std::min(min_bound.y, CanonicalizeZero(vertex.y));
        min_bound.z = std::min(min_bound.z, CanonicalizeZero(vertex.z));
        max_bound.x = std::max(max_bound.x, CanonicalizeZero(vertex.x));
        max_bound.y = std::max(max_bound.y, CanonicalizeZero(vertex.y));
        max_bound.z = std::max(max_bound.z, CanonicalizeZero(vertex.z));
    }

    for (const std::uint32_t index : indices)
    {
        if (static_cast<std::uint64_t>(index) >= vertex_count)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                "mesh triangle index is out of vertex range"));
        }
    }

    std::uint64_t position_bytes = 0U;
    std::uint64_t index_bytes = 0U;
    std::uint64_t bin_unpadded_bytes = 0U;
    if (!CheckedMul(vertex_count, 12U, position_bytes) ||
        !CheckedMul(indices.size(), 4U, index_bytes) ||
        !CheckedAdd(position_bytes, index_bytes, bin_unpadded_bytes) ||
        bin_unpadded_bytes > std::numeric_limits<std::uint32_t>::max())
    {
        return std::unexpected(
            MakeError(InterchangeExportErrorCode::Overflow, "glb binary buffer size overflows"));
    }

    // Both position_bytes (multiple of 12) and index_bytes (multiple of 4) are 4-byte aligned.
    const std::uint64_t bin_padded_bytes = (bin_unpadded_bytes + 3U) & ~std::uint64_t{3U};

    try
    {
        std::string json;
        json.reserve(512U);
        json += "{\"asset\":{\"version\":\"2.0\",\"generator\":\"OpenOmega-SDK7\"},";
        json += "\"scene\":0,\"scenes\":[{\"nodes\":[0]}],";
        json += "\"nodes\":[{\"mesh\":0}],";
        json += "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1,\"mode\":4}]}],";
        json += "\"buffers\":[{\"byteLength\":";
        json += std::to_string(bin_unpadded_bytes);
        json += "}],\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":";
        json += std::to_string(position_bytes);
        json += ",\"target\":";
        json += std::to_string(kGltfTargetArrayBuffer);
        json += "},{\"buffer\":0,\"byteOffset\":";
        json += std::to_string(position_bytes);
        json += ",\"byteLength\":";
        json += std::to_string(index_bytes);
        json += ",\"target\":";
        json += std::to_string(kGltfTargetElementArrayBuffer);
        json += "}],\"accessors\":[{\"bufferView\":0,\"componentType\":";
        json += std::to_string(kGltfComponentFloat);
        json += ",\"count\":";
        json += std::to_string(vertex_count);
        json += ",\"type\":\"VEC3\",\"min\":[";
        if (!FormatJsonFloat(json, min_bound.x))
            return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue, "min.x"));
        json += ",";
        if (!FormatJsonFloat(json, min_bound.y))
            return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue, "min.y"));
        json += ",";
        if (!FormatJsonFloat(json, min_bound.z))
            return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue, "min.z"));
        json += "],\"max\":[";
        if (!FormatJsonFloat(json, max_bound.x))
            return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue, "max.x"));
        json += ",";
        if (!FormatJsonFloat(json, max_bound.y))
            return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue, "max.y"));
        json += ",";
        if (!FormatJsonFloat(json, max_bound.z))
            return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue, "max.z"));
        json += "]},{\"bufferView\":1,\"componentType\":";
        json += std::to_string(kGltfComponentUnsignedInt);
        json += ",\"count\":";
        json += std::to_string(indices.size());
        json += ",\"type\":\"SCALAR\"}]}";

        const std::uint64_t json_padded_bytes = (json.size() + 3U) & ~std::uint64_t{3U};
        std::uint64_t total_bytes = 0U;
        if (!CheckedAdd(12U + 8U, json_padded_bytes, total_bytes) ||
            !CheckedAdd(total_bytes, 8U, total_bytes) ||
            !CheckedAdd(total_bytes, bin_padded_bytes, total_bytes) ||
            total_bytes > std::numeric_limits<std::uint32_t>::max())
        {
            return std::unexpected(
                MakeError(InterchangeExportErrorCode::Overflow, "glb total byte length overflows"));
        }
        if (total_bytes > limits.maximum_output_bytes)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                "glb output exceeds exporter byte budget"));
        }

        std::vector<std::byte> out;
        out.reserve(static_cast<std::size_t>(total_bytes));

        // 12-byte GLB header.
        AppendLe32(out, kGlbMagic);
        AppendLe32(out, kGlbVersion);
        AppendLe32(out, static_cast<std::uint32_t>(total_bytes));

        // JSON chunk (space-padded to 4-byte boundary per glTF 2.0 spec).
        AppendLe32(out, static_cast<std::uint32_t>(json_padded_bytes));
        AppendLe32(out, kGlbChunkJson);
        AppendAscii(out, json);
        while (out.size() < 20U + static_cast<std::size_t>(json_padded_bytes))
            out.push_back(std::byte{0x20});

        // BIN chunk (zero-padded to 4-byte boundary per glTF 2.0 spec).
        AppendLe32(out, static_cast<std::uint32_t>(bin_padded_bytes));
        AppendLe32(out, kGlbChunkBin);
        for (const Float3IR& vertex : positions)
        {
            AppendF32Le(out, CanonicalizeZero(vertex.x));
            AppendF32Le(out, CanonicalizeZero(vertex.y));
            AppendF32Le(out, CanonicalizeZero(vertex.z));
        }
        for (const std::uint32_t index : indices)
            AppendLe32(out, index);
        while ((out.size() % 4U) != 0U)
            out.push_back(std::byte{0x00});

        return out;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::AllocationFailed, "glb exporter allocation failed"));
    }
    catch (const std::length_error&)
    {
        return std::unexpected(
            MakeError(InterchangeExportErrorCode::Overflow, "glb exporter length overflow"));
    }
    catch (...)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::InvalidGeometry, "glb exporter unexpected failure"));
    }
}
} // namespace

std::string_view InterchangeExportErrorCodeName(const InterchangeExportErrorCode code) noexcept
{
    switch (code)
    {
    case InterchangeExportErrorCode::EmptyInput:
        return "empty-input";
    case InterchangeExportErrorCode::InvalidGeometry:
        return "invalid-geometry";
    case InterchangeExportErrorCode::InvalidAudio:
        return "invalid-audio";
    case InterchangeExportErrorCode::InvalidImage:
        return "invalid-image";
    case InterchangeExportErrorCode::NonFiniteValue:
        return "non-finite-value";
    case InterchangeExportErrorCode::LimitExceeded:
        return "limit-exceeded";
    case InterchangeExportErrorCode::Overflow:
        return "overflow";
    case InterchangeExportErrorCode::MalformedContainer:
        return "malformed-container";
    case InterchangeExportErrorCode::ChecksumMismatch:
        return "checksum-mismatch";
    case InterchangeExportErrorCode::AllocationFailed:
        return "allocation-failed";
    }
    return "unknown";
}

InterchangeResult<std::vector<std::byte>> ExportSpatialMeshToGlb(
    const SpatialMeshIR& mesh, const ExportLimits& requested_limits) noexcept
{
    const ExportLimits limits = TightenLimits(requested_limits);
    if (mesh.vertices.empty() || mesh.triangles.empty())
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::EmptyInput,
            "spatial mesh export requires vertices and triangles"));
    }
    if (mesh.vertices.size() > limits.maximum_vertices ||
        mesh.triangles.size() > limits.maximum_triangles)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
            "spatial mesh exceeds exporter vertex or triangle budget"));
    }

    try
    {
        std::vector<std::uint32_t> flat_indices;
        flat_indices.reserve(mesh.triangles.size() * 3U);
        for (const SpatialTriangleIR& triangle : mesh.triangles)
        {
            flat_indices.push_back(triangle.vertex_indices[0]);
            flat_indices.push_back(triangle.vertex_indices[1]);
            flat_indices.push_back(triangle.vertex_indices[2]);
        }
        return ExportIndexedTrianglesToGlb(mesh.vertices, flat_indices, limits);
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::AllocationFailed, "spatial mesh glb allocation failed"));
    }
    catch (const std::length_error&)
    {
        return std::unexpected(
            MakeError(InterchangeExportErrorCode::Overflow, "spatial mesh index count overflows"));
    }
    catch (...)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::InvalidGeometry, "spatial mesh export failed"));
    }
}

InterchangeResult<std::vector<std::byte>> ExportModelToGlb(
    const ModelIR& model, const ExportLimits& limits) noexcept
{
    return ExportIndexedTrianglesToGlb(model.mesh.positions, model.mesh.triangle_indices, limits);
}

InterchangeResult<GlbContainerSummary> ValidateGlbContainer(
    const std::span<const std::byte> glb_bytes) noexcept
{
    if (glb_bytes.size() < 20U)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::MalformedContainer, "glb container is truncated"));
    }
    const std::uint32_t magic = ReadLe32(glb_bytes, 0U);
    const std::uint32_t version = ReadLe32(glb_bytes, 4U);
    const std::uint32_t declared_length = ReadLe32(glb_bytes, 8U);
    if (magic != kGlbMagic || version != kGlbVersion)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::MalformedContainer, "glb magic or version is invalid"));
    }
    if (declared_length != glb_bytes.size() || (declared_length % 4U) != 0U)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
            "glb declared length does not match container size"));
    }

    const std::uint32_t json_length = ReadLe32(glb_bytes, 12U);
    const std::uint32_t json_type = ReadLe32(glb_bytes, 16U);
    if (json_type != kGlbChunkJson || json_length == 0U || (json_length % 4U) != 0U ||
        json_length > glb_bytes.size() - 20U)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::MalformedContainer, "glb JSON chunk header is invalid"));
    }

    const std::string_view json_text(
        reinterpret_cast<const char*>(glb_bytes.data() + 20U), json_length);
    if (json_text.find("\"version\":\"2.0\"") == std::string_view::npos ||
        json_text.find("\"uri\"") != std::string_view::npos)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
            "glb JSON chunk must declare version 2.0 with zero external URIs"));
    }

    const std::size_t cursor = 20U + static_cast<std::size_t>(json_length);
    std::uint32_t bin_length = 0U;
    if (cursor < glb_bytes.size())
    {
        if (glb_bytes.size() - cursor < 8U)
        {
            return std::unexpected(MakeError(
                InterchangeExportErrorCode::MalformedContainer, "glb BIN chunk header truncated"));
        }
        bin_length = ReadLe32(glb_bytes, cursor);
        const std::uint32_t bin_type = ReadLe32(glb_bytes, cursor + 4U);
        if (bin_type != kGlbChunkBin || (bin_length % 4U) != 0U ||
            bin_length != glb_bytes.size() - (cursor + 8U))
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "glb BIN chunk length or type is invalid"));
        }
    }

    return GlbContainerSummary{
        .version = version,
        .total_bytes = declared_length,
        .json_chunk_bytes = json_length,
        .bin_chunk_bytes = bin_length,
    };
}

InterchangeResult<std::vector<std::byte>> ExportMonoPcm16ToWav(
    const MonoPcm16IR& audio, const ExportLimits& requested_limits) noexcept
{
    const ExportLimits limits = TightenLimits(requested_limits);
    if (audio.sample_rate_hz == 0U || audio.samples.empty())
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidAudio,
            "wav export requires a positive sample rate and at least one sample"));
    }
    if (audio.samples.size() > limits.maximum_audio_samples)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::LimitExceeded, "audio exceeds exporter sample budget"));
    }

    std::uint64_t data_bytes = 0U;
    std::uint64_t total_bytes = 0U;
    if (!CheckedMul(audio.samples.size(), 2U, data_bytes) ||
        !CheckedAdd(44U, data_bytes, total_bytes) ||
        total_bytes - 8U > std::numeric_limits<std::uint32_t>::max())
    {
        return std::unexpected(
            MakeError(InterchangeExportErrorCode::Overflow, "wav byte size overflows"));
    }
    if (total_bytes > limits.maximum_output_bytes)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::LimitExceeded, "wav output exceeds exporter byte budget"));
    }
    const std::uint64_t byte_rate = static_cast<std::uint64_t>(audio.sample_rate_hz) * 2U;
    if (byte_rate > std::numeric_limits<std::uint32_t>::max())
    {
        return std::unexpected(
            MakeError(InterchangeExportErrorCode::Overflow, "wav byte rate overflows"));
    }

    try
    {
        std::vector<std::byte> out;
        out.reserve(static_cast<std::size_t>(total_bytes));
        AppendAscii(out, "RIFF");
        AppendLe32(out, static_cast<std::uint32_t>(total_bytes - 8U));
        AppendAscii(out, "WAVE");
        AppendAscii(out, "fmt ");
        AppendLe32(out, 16U);                                        // PCM fmt chunk size
        AppendLe16(out, 1U);                                         // AudioFormat = PCM
        AppendLe16(out, 1U);                                         // NumChannels = mono
        AppendLe32(out, audio.sample_rate_hz);                       // SampleRate
        AppendLe32(out, static_cast<std::uint32_t>(byte_rate));      // ByteRate
        AppendLe16(out, 2U);                                         // BlockAlign
        AppendLe16(out, 16U);                                        // BitsPerSample
        AppendAscii(out, "data");
        AppendLe32(out, static_cast<std::uint32_t>(data_bytes));
        for (const std::int16_t sample : audio.samples)
            AppendLe16(out, static_cast<std::uint16_t>(sample));
        return out;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::AllocationFailed, "wav exporter allocation failed"));
    }
    catch (...)
    {
        return std::unexpected(
            MakeError(InterchangeExportErrorCode::InvalidAudio, "wav exporter unexpected failure"));
    }
}

InterchangeResult<MonoPcm16IR> ValidateAndReadWavMonoPcm16(
    const std::span<const std::byte> wav_bytes, const ExportLimits& requested_limits) noexcept
{
    const ExportLimits limits = TightenLimits(requested_limits);
    if (wav_bytes.size() > limits.maximum_output_bytes)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::LimitExceeded, "wav container exceeds byte budget"));
    }
    if (wav_bytes.size() < 44U)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::MalformedContainer, "wav header is truncated"));
    }
    const auto match_tag = [&](const std::size_t offset, const std::string_view tag) noexcept {
        for (std::size_t i = 0U; i < tag.size(); ++i)
        {
            if (ByteAt(wav_bytes, offset + i) != static_cast<std::uint8_t>(tag[i]))
                return false;
        }
        return true;
    };

    if (!match_tag(0U, "RIFF") || !match_tag(8U, "WAVE") || !match_tag(12U, "fmt ") ||
        !match_tag(36U, "data"))
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::MalformedContainer, "wav chunk signatures are invalid"));
    }

    const std::uint32_t riff_size = ReadLe32(wav_bytes, 4U);
    const std::uint32_t fmt_size = ReadLe32(wav_bytes, 16U);
    const std::uint16_t audio_format = ReadLe16(wav_bytes, 20U);
    const std::uint16_t channels = ReadLe16(wav_bytes, 22U);
    const std::uint32_t sample_rate = ReadLe32(wav_bytes, 24U);
    const std::uint32_t byte_rate = ReadLe32(wav_bytes, 28U);
    const std::uint16_t block_align = ReadLe16(wav_bytes, 32U);
    const std::uint16_t bits_per_sample = ReadLe16(wav_bytes, 34U);
    const std::uint32_t data_bytes = ReadLe32(wav_bytes, 40U);

    if (fmt_size != 16U || audio_format != 1U || channels != 1U || sample_rate == 0U ||
        block_align != 2U || bits_per_sample != 16U ||
        static_cast<std::uint64_t>(byte_rate) != static_cast<std::uint64_t>(sample_rate) * 2U)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
            "wav format is not 16-bit mono PCM"));
    }
    if ((data_bytes % 2U) != 0U || data_bytes == 0U ||
        static_cast<std::uint64_t>(riff_size) + 8U != wav_bytes.size() ||
        static_cast<std::uint64_t>(data_bytes) + 44U != wav_bytes.size())
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
            "wav payload size does not match container bounds"));
    }

    const std::uint32_t sample_count = data_bytes / 2U;
    if (sample_count > limits.maximum_audio_samples)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::LimitExceeded, "wav sample count exceeds budget"));
    }

    try
    {
        MonoPcm16IR decoded;
        decoded.sample_rate_hz = sample_rate;
        decoded.samples.reserve(sample_count);
        for (std::uint32_t index = 0U; index < sample_count; ++index)
        {
            const std::uint16_t raw = ReadLe16(wav_bytes, 44U + static_cast<std::size_t>(index) * 2U);
            decoded.samples.push_back(static_cast<std::int16_t>(raw));
        }
        return decoded;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::AllocationFailed, "wav reader allocation failed"));
    }
    catch (...)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::MalformedContainer, "wav reader unexpected failure"));
    }
}

InterchangeResult<std::vector<std::byte>> ExportRgba8ToPng(const std::uint32_t width,
    const std::uint32_t height, const std::span<const std::uint8_t> rgba,
    const ExportLimits& requested_limits) noexcept
{
    const ExportLimits limits = TightenLimits(requested_limits);
    if (width == 0U || height == 0U)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::InvalidImage, "png dimensions must be positive"));
    }
    if (width > limits.maximum_image_dimension || height > limits.maximum_image_dimension)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::LimitExceeded, "png dimensions exceed exporter budget"));
    }

    std::uint64_t row_bytes = 0U;
    std::uint64_t expected_rgba_bytes = 0U;
    std::uint64_t scanline_stride = 0U;
    std::uint64_t raw_filtered_bytes = 0U;
    if (!CheckedMul(width, 4U, row_bytes) ||
        !CheckedMul(row_bytes, height, expected_rgba_bytes) ||
        !CheckedAdd(row_bytes, 1U, scanline_stride) ||
        !CheckedMul(scanline_stride, height, raw_filtered_bytes))
    {
        return std::unexpected(
            MakeError(InterchangeExportErrorCode::Overflow, "png image byte size overflows"));
    }
    if (rgba.size() != expected_rgba_bytes)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidImage,
            "rgba buffer size does not match width * height * 4"));
    }

    const std::uint64_t stored_block_count =
        (raw_filtered_bytes + kZlibStoredBlockMaxBytes - 1U) / kZlibStoredBlockMaxBytes;
    std::uint64_t block_header_bytes = 0U;
    std::uint64_t zlib_bytes = 0U;
    std::uint64_t total_png_bytes = 0U;
    if (!CheckedMul(stored_block_count, 5U, block_header_bytes) ||
        !CheckedAdd(2U + 4U, block_header_bytes, zlib_bytes) ||
        !CheckedAdd(zlib_bytes, raw_filtered_bytes, zlib_bytes) ||
        zlib_bytes > std::numeric_limits<std::uint32_t>::max() ||
        !CheckedAdd(8U + 25U + 12U + 12U, zlib_bytes, total_png_bytes))
    {
        return std::unexpected(
            MakeError(InterchangeExportErrorCode::Overflow, "png container byte size overflows"));
    }
    if (total_png_bytes > limits.maximum_output_bytes)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::LimitExceeded, "png output exceeds exporter byte budget"));
    }

    try
    {
        // Build filtered scanlines (filter type 0 = None per row) and compute exact Adler-32.
        std::vector<std::byte> filtered;
        filtered.reserve(static_cast<std::size_t>(raw_filtered_bytes));
        std::uint32_t adler_s1 = 1U;
        std::uint32_t adler_s2 = 0U;
        auto feed_adler = [&](const std::uint8_t value) noexcept {
            adler_s1 = (adler_s1 + value) % kAdler32Modulus;
            adler_s2 = (adler_s2 + adler_s1) % kAdler32Modulus;
        };

        for (std::uint32_t y = 0U; y < height; ++y)
        {
            filtered.push_back(std::byte{0x00}); // Filter 0: None
            feed_adler(0U);
            const std::size_t row_offset = static_cast<std::size_t>(y) * static_cast<std::size_t>(row_bytes);
            for (std::size_t x = 0U; x < static_cast<std::size_t>(row_bytes); ++x)
            {
                const std::uint8_t pixel_byte = rgba[row_offset + x];
                filtered.push_back(static_cast<std::byte>(pixel_byte));
                feed_adler(pixel_byte);
            }
        }

        // Build RFC 1950 zlib stream with uncompressed RFC 1951 stored blocks.
        std::vector<std::byte> idat;
        idat.reserve(static_cast<std::size_t>(zlib_bytes));
        idat.push_back(std::byte{0x78}); // CMF: deflate, 32K window
        idat.push_back(std::byte{0x01}); // FLG: (0x7801 % 31 == 0), no dict, fastest

        std::size_t cursor = 0U;
        while (cursor < filtered.size())
        {
            const std::size_t remaining = filtered.size() - cursor;
            const std::size_t chunk_len = std::min(remaining, kZlibStoredBlockMaxBytes);
            const bool is_final = (cursor + chunk_len) == filtered.size();
            idat.push_back(static_cast<std::byte>(is_final ? 0x01U : 0x00U));
            const std::uint16_t len16 = static_cast<std::uint16_t>(chunk_len);
            const std::uint16_t nlen16 = static_cast<std::uint16_t>(~len16);
            AppendLe16(idat, len16);
            AppendLe16(idat, nlen16);
            idat.insert(idat.end(),
                filtered.begin() + static_cast<std::ptrdiff_t>(cursor),
                filtered.begin() + static_cast<std::ptrdiff_t>(cursor + chunk_len));
            cursor += chunk_len;
        }
        const std::uint32_t adler32 = (adler_s2 << 16U) | adler_s1;
        AppendBe32(idat, adler32);

        // Assemble PNG container: signature + IHDR + IDAT + IEND.
        std::vector<std::byte> out;
        out.reserve(static_cast<std::size_t>(total_png_bytes));
        for (const std::uint8_t sig : kPngSignature)
            out.push_back(static_cast<std::byte>(sig));

        std::vector<std::byte> ihdr;
        ihdr.reserve(13U);
        AppendBe32(ihdr, width);
        AppendBe32(ihdr, height);
        ihdr.push_back(std::byte{8});  // bit depth = 8
        ihdr.push_back(std::byte{6});  // color type = 6 (RGBA)
        ihdr.push_back(std::byte{0});  // compression = deflate
        ihdr.push_back(std::byte{0});  // filter = adaptive
        ihdr.push_back(std::byte{0});  // interlace = none
        AppendPngChunk(out, "IHDR", ihdr);
        AppendPngChunk(out, "IDAT", idat);
        AppendPngChunk(out, "IEND", {});
        return out;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::AllocationFailed, "png exporter allocation failed"));
    }
    catch (...)
    {
        return std::unexpected(
            MakeError(InterchangeExportErrorCode::InvalidImage, "png exporter unexpected failure"));
    }
}

InterchangeResult<PngContainerSummary> ValidatePngContainer(
    const std::span<const std::byte> png_bytes, const ExportLimits& requested_limits) noexcept
{
    const ExportLimits limits = TightenLimits(requested_limits);
    if (png_bytes.size() > limits.maximum_output_bytes)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::LimitExceeded, "png container exceeds byte budget"));
    }
    if (png_bytes.size() < 8U + 25U + 12U)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::MalformedContainer, "png container is truncated"));
    }
    for (std::size_t i = 0U; i < kPngSignature.size(); ++i)
    {
        if (ByteAt(png_bytes, i) != kPngSignature[i])
        {
            return std::unexpected(MakeError(
                InterchangeExportErrorCode::MalformedContainer, "png signature is invalid"));
        }
    }

    std::size_t cursor = 8U;
    bool seen_ihdr = false;
    bool seen_idat = false;
    bool idat_closed = false;
    bool seen_iend = false;
    PngContainerSummary summary{};
    std::vector<std::byte> combined_idat;

    try
    {
        while (cursor < png_bytes.size())
        {
            if (seen_iend)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "png container has trailing bytes after IEND"));
            }
            if (png_bytes.size() - cursor < 12U)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "png chunk header is truncated"));
            }
            const std::uint32_t length = ReadBe32(png_bytes, cursor);
            if (length > png_bytes.size() - cursor - 12U)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "png chunk payload exceeds container size"));
            }
            const std::string_view chunk_type(
                reinterpret_cast<const char*>(png_bytes.data() + cursor + 4U), 4U);
            const std::span<const std::byte> crc_span(
                png_bytes.data() + cursor + 4U, 4U + static_cast<std::size_t>(length));
            const std::uint32_t expected_crc =
                ReadBe32(png_bytes, cursor + 8U + static_cast<std::size_t>(length));
            if (ComputeCrc32(crc_span) != expected_crc)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::ChecksumMismatch,
                    "png chunk CRC32 mismatch"));
            }

            const std::span<const std::byte> payload(
                png_bytes.data() + cursor + 8U, static_cast<std::size_t>(length));

            if (!seen_ihdr)
            {
                if (chunk_type != "IHDR" || payload.size() != 13U)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "png must begin with a 13-byte IHDR chunk"));
                }
                summary.width = ReadBe32(payload, 0U);
                summary.height = ReadBe32(payload, 4U);
                summary.bit_depth = ByteAt(payload, 8U);
                summary.color_type = ByteAt(payload, 9U);
                const std::uint8_t compression = ByteAt(payload, 10U);
                const std::uint8_t filter = ByteAt(payload, 11U);
                const std::uint8_t interlace = ByteAt(payload, 12U);
                if (summary.width == 0U || summary.height == 0U ||
                    summary.width > limits.maximum_image_dimension ||
                    summary.height > limits.maximum_image_dimension ||
                    summary.bit_depth != 8U || summary.color_type != 6U ||
                    compression != 0U || filter != 0U || interlace != 0U)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "png IHDR fields are unsupported or out of bounds"));
                }
                seen_ihdr = true;
            }
            else if (chunk_type == "IDAT")
            {
                if (idat_closed)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "png IDAT chunks must be consecutive"));
                }
                seen_idat = true;
                summary.idat_payload_bytes += payload.size();
                if (summary.idat_payload_bytes > limits.maximum_output_bytes)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                        "png IDAT payload exceeds budget"));
                }
                combined_idat.insert(combined_idat.end(), payload.begin(), payload.end());
            }
            else if (chunk_type == "IEND")
            {
                if (!payload.empty())
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "png IEND chunk must be empty"));
                }
                if (seen_idat)
                    idat_closed = true;
                seen_iend = true;
            }
            else
            {
                if (seen_idat)
                    idat_closed = true;
            }
            cursor += 12U + static_cast<std::size_t>(length);
        }
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::AllocationFailed, "png validator allocation failed"));
    }

    if (!seen_ihdr || !seen_iend || combined_idat.size() < 6U)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
            "png container missing required IHDR, IDAT, or IEND chunks"));
    }

    // Validate RFC 1950 header (CM=8 deflate, CINFO<=7, FCHECK mod 31 == 0, FDICT=0) and
    // RFC 1951 stored blocks + Adler-32 + PNG scanline filter bytes (0..4).
    const std::uint8_t cmf = ByteAt(combined_idat, 0U);
    const std::uint8_t flg = ByteAt(combined_idat, 1U);
    const std::uint8_t cinfo = static_cast<std::uint8_t>((cmf >> 4U) & 0x0FU);
    if ((cmf & 0x0FU) != 8U || cinfo > 7U ||
        ((static_cast<std::uint16_t>(cmf) << 8U) | flg) % 31U != 0U || (flg & 0x20U) != 0U)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
            "png zlib header is invalid"));
    }

    std::uint64_t expected_filtered = 0U;
    std::uint64_t row_bytes = 0U;
    std::uint64_t scanline_stride = 0U;
    if (!CheckedMul(summary.width, 4U, row_bytes) ||
        !CheckedAdd(row_bytes, 1U, scanline_stride) ||
        !CheckedMul(scanline_stride, summary.height, expected_filtered))
    {
        return std::unexpected(
            MakeError(InterchangeExportErrorCode::Overflow, "png expected scanline size overflows"));
    }

    std::size_t zcursor = 2U;
    const std::size_t zdata_end = combined_idat.size() - 4U;
    std::uint64_t decoded_bytes = 0U;
    std::uint32_t adler_s1 = 1U;
    std::uint32_t adler_s2 = 0U;
    bool seen_final_block = false;

    while (zcursor < zdata_end)
    {
        if (seen_final_block || zdata_end - zcursor < 5U)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "png stored deflate block framing is invalid"));
        }
        const std::uint8_t header = ByteAt(combined_idat, zcursor);
        const std::uint8_t btype = (header >> 1U) & 0x03U;
        if (btype != 0U || (header & 0xF8U) != 0U)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "png validator supports uncompressed stored deflate blocks only"));
        }
        seen_final_block = (header & 0x01U) != 0U;
        const std::uint16_t len = ReadLe16(combined_idat, zcursor + 1U);
        const std::uint16_t nlen = ReadLe16(combined_idat, zcursor + 3U);
        if (static_cast<std::uint16_t>(len ^ nlen) != 0xFFFFU ||
            static_cast<std::size_t>(len) > zdata_end - (zcursor + 5U))
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "png stored deflate block length complement mismatch"));
        }
        zcursor += 5U;
        for (std::uint16_t i = 0U; i < len; ++i)
        {
            const std::uint8_t value = ByteAt(combined_idat, zcursor + i);
            if (((decoded_bytes + i) % scanline_stride) == 0U && value > 4U)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "png scanline filter byte is out of range"));
            }
            adler_s1 = (adler_s1 + value) % kAdler32Modulus;
            adler_s2 = (adler_s2 + adler_s1) % kAdler32Modulus;
        }
        decoded_bytes += len;
        zcursor += len;
    }

    if (!seen_final_block || decoded_bytes != expected_filtered)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
            "png decoded scanline byte count does not match IHDR"));
    }

    const std::uint32_t stored_adler = ReadBe32(combined_idat, zdata_end);
    const std::uint32_t computed_adler = (adler_s2 << 16U) | adler_s1;
    if (stored_adler != computed_adler)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::ChecksumMismatch, "png zlib Adler-32 checksum mismatch"));
    }

    return summary;
}
} // namespace omega::asset
