#include "omega/asset/interchange_exporters.h"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <optional>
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
constexpr std::uint32_t kGltfComponentUnsignedByte = 5121U;
constexpr std::uint32_t kGltfComponentUnsignedShort = 5123U;
constexpr std::uint32_t kGltfComponentUnsignedInt = 5125U;
constexpr std::uint32_t kGltfComponentFloat = 5126U;
constexpr std::uint32_t kGltfTargetArrayBuffer = 34962U;
constexpr std::uint32_t kGltfTargetElementArrayBuffer = 34963U;
constexpr std::uint32_t kGltfFilterLinear = 9729U;
constexpr std::uint32_t kGltfWrapRepeat = 10497U;
constexpr std::size_t kMaxGlbJsonDepth = 16U;
constexpr std::size_t kMaxGlbJsonNodes = 8192U;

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

[[nodiscard]] float ReadF32Le(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept
{
    return std::bit_cast<float>(ReadLe32(bytes, offset));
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

struct JsonValue final
{
    enum class Kind : std::uint8_t
    {
        Null = 0U,
        Bool,
        Uint,
        Number,
        String,
        Array,
        Object,
    };

    Kind kind = Kind::Null;
    bool bool_value = false;
    std::uint64_t uint_value = 0U;
    double number_value = 0.0;
    std::string string_value;
    std::vector<JsonValue> array_value;
    std::vector<std::pair<std::string, JsonValue>> object_value;
};

class BoundedJsonParser final
{
public:
    explicit BoundedJsonParser(const std::string_view input) noexcept : text_(input) {}

    [[nodiscard]] bool ParseRoot(JsonValue& out)
    {
        SkipWs();
        if (!ParseValue(out, 0U))
            return false;
        SkipWs();
        return pos_ == text_.size();
    }

private:
    std::string_view text_;
    std::size_t pos_ = 0U;
    std::size_t node_count_ = 0U;

    void SkipWs() noexcept
    {
        while (pos_ < text_.size())
        {
            const char ch = text_[pos_];
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n')
                ++pos_;
            else
                break;
        }
    }

    [[nodiscard]] bool ConsumeNodeBudget() noexcept
    {
        if (node_count_ >= kMaxGlbJsonNodes)
            return false;
        ++node_count_;
        return true;
    }

    [[nodiscard]] static bool HexDigit(const char ch, std::uint32_t& digit) noexcept
    {
        if (ch >= '0' && ch <= '9')
        {
            digit = static_cast<std::uint32_t>(ch - '0');
            return true;
        }
        if (ch >= 'a' && ch <= 'f')
        {
            digit = 10U + static_cast<std::uint32_t>(ch - 'a');
            return true;
        }
        if (ch >= 'A' && ch <= 'F')
        {
            digit = 10U + static_cast<std::uint32_t>(ch - 'A');
            return true;
        }
        return false;
    }

    [[nodiscard]] bool ParseString(std::string& out)
    {
        if (pos_ >= text_.size() || text_[pos_] != '"')
            return false;
        ++pos_;
        out.clear();
        while (pos_ < text_.size())
        {
            const char ch = text_[pos_++];
            if (ch == '"')
                return true;
            if (static_cast<unsigned char>(ch) < 0x20U)
                return false;
            if (ch == '\\')
            {
                if (pos_ >= text_.size())
                    return false;
                const char esc = text_[pos_++];
                switch (esc)
                {
                case '"':
                case '\\':
                case '/':
                    out.push_back(esc);
                    break;
                case 'b':
                    out.push_back('\b');
                    break;
                case 'f':
                    out.push_back('\f');
                    break;
                case 'n':
                    out.push_back('\n');
                    break;
                case 'r':
                    out.push_back('\r');
                    break;
                case 't':
                    out.push_back('\t');
                    break;
                case 'u':
                {
                    if (text_.size() - pos_ < 4U)
                        return false;
                    std::uint32_t code = 0U;
                    for (std::size_t i = 0U; i < 4U; ++i)
                    {
                        std::uint32_t d = 0U;
                        if (!HexDigit(text_[pos_++], d))
                            return false;
                        code = (code << 4U) | d;
                    }
                    out.push_back(code < 0x80U ? static_cast<char>(code) : '?');
                    break;
                }
                default:
                    return false;
                }
            }
            else
            {
                out.push_back(ch);
            }
        }
        return false;
    }

    [[nodiscard]] bool ParseNumber(JsonValue& out)
    {
        const std::size_t start = pos_;
        bool is_negative = false;
        if (pos_ < text_.size() && text_[pos_] == '-')
        {
            is_negative = true;
            ++pos_;
        }
        if (pos_ >= text_.size())
            return false;
        if (text_[pos_] == '0')
        {
            ++pos_;
            if (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9')
                return false;
        }
        else if (text_[pos_] >= '1' && text_[pos_] <= '9')
        {
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9')
                ++pos_;
        }
        else
        {
            return false;
        }

        bool has_fraction_or_exp = false;
        if (pos_ < text_.size() && text_[pos_] == '.')
        {
            has_fraction_or_exp = true;
            ++pos_;
            if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9')
                return false;
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9')
                ++pos_;
        }
        if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E'))
        {
            has_fraction_or_exp = true;
            ++pos_;
            if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-'))
                ++pos_;
            if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9')
                return false;
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9')
                ++pos_;
        }

        const char* begin = text_.data() + start;
        const char* end = text_.data() + pos_;
        if (!is_negative && !has_fraction_or_exp)
        {
            std::uint64_t uval = 0U;
            const auto res = std::from_chars(begin, end, uval);
            if (res.ec == std::errc{} && res.ptr == end)
            {
                out.kind = JsonValue::Kind::Uint;
                out.uint_value = uval;
                return true;
            }
        }
        double dval = 0.0;
        const auto res = std::from_chars(begin, end, dval);
        if (res.ec != std::errc{} || res.ptr != end || !std::isfinite(dval))
            return false;
        out.kind = JsonValue::Kind::Number;
        out.number_value = dval;
        return true;
    }

    [[nodiscard]] bool ParseValue(JsonValue& out, const std::size_t depth)
    {
        if (depth > kMaxGlbJsonDepth || !ConsumeNodeBudget())
            return false;
        SkipWs();
        if (pos_ >= text_.size())
            return false;
        const char ch = text_[pos_];
        if (ch == '{')
        {
            ++pos_;
            out.kind = JsonValue::Kind::Object;
            SkipWs();
            if (pos_ < text_.size() && text_[pos_] == '}')
            {
                ++pos_;
                return true;
            }
            while (true)
            {
                SkipWs();
                std::string key;
                if (!ParseString(key))
                    return false;
                SkipWs();
                if (pos_ >= text_.size() || text_[pos_] != ':')
                    return false;
                ++pos_;
                JsonValue val;
                if (!ParseValue(val, depth + 1U))
                    return false;
                for (const auto& [existing_key, _] : out.object_value)
                {
                    if (existing_key == key)
                        return false;
                }
                out.object_value.emplace_back(std::move(key), std::move(val));
                SkipWs();
                if (pos_ >= text_.size())
                    return false;
                if (text_[pos_] == '}')
                {
                    ++pos_;
                    return true;
                }
                if (text_[pos_] != ',')
                    return false;
                ++pos_;
            }
        }
        if (ch == '[')
        {
            ++pos_;
            out.kind = JsonValue::Kind::Array;
            SkipWs();
            if (pos_ < text_.size() && text_[pos_] == ']')
            {
                ++pos_;
                return true;
            }
            while (true)
            {
                JsonValue elem;
                if (!ParseValue(elem, depth + 1U))
                    return false;
                out.array_value.push_back(std::move(elem));
                SkipWs();
                if (pos_ >= text_.size())
                    return false;
                if (text_[pos_] == ']')
                {
                    ++pos_;
                    return true;
                }
                if (text_[pos_] != ',')
                    return false;
                ++pos_;
            }
        }
        if (ch == '"')
        {
            out.kind = JsonValue::Kind::String;
            return ParseString(out.string_value);
        }
        if (ch == '-' || (ch >= '0' && ch <= '9'))
        {
            return ParseNumber(out);
        }
        if (text_.substr(pos_).starts_with("true"))
        {
            pos_ += 4U;
            out.kind = JsonValue::Kind::Bool;
            out.bool_value = true;
            return true;
        }
        if (text_.substr(pos_).starts_with("false"))
        {
            pos_ += 5U;
            out.kind = JsonValue::Kind::Bool;
            out.bool_value = false;
            return true;
        }
        if (text_.substr(pos_).starts_with("null"))
        {
            pos_ += 4U;
            out.kind = JsonValue::Kind::Null;
            return true;
        }
        return false;
    }
};

[[nodiscard]] const JsonValue* FindObjectField(
    const JsonValue& obj, const std::string_view key) noexcept
{
    if (obj.kind != JsonValue::Kind::Object)
        return nullptr;
    for (const auto& [k, v] : obj.object_value)
    {
        if (k == key)
            return &v;
    }
    return nullptr;
}

[[nodiscard]] bool ContainsUriKey(const JsonValue& value) noexcept
{
    if (value.kind == JsonValue::Kind::Object)
    {
        for (const auto& [k, v] : value.object_value)
        {
            if (k == "uri" || ContainsUriKey(v))
                return true;
        }
    }
    else if (value.kind == JsonValue::Kind::Array)
    {
        for (const JsonValue& elem : value.array_value)
        {
            if (ContainsUriKey(elem))
                return true;
        }
    }
    return false;
}

[[nodiscard]] bool ReadRequiredUint(
    const JsonValue& obj, const std::string_view key, std::uint64_t& out) noexcept
{
    const JsonValue* const field = FindObjectField(obj, key);
    if (field == nullptr || field->kind != JsonValue::Kind::Uint)
        return false;
    out = field->uint_value;
    return true;
}

[[nodiscard]] bool ReadOptionalUint(const JsonValue& obj, const std::string_view key,
    const std::uint64_t default_val, std::uint64_t& out) noexcept
{
    const JsonValue* const field = FindObjectField(obj, key);
    if (field == nullptr)
    {
        out = default_val;
        return true;
    }
    if (field->kind != JsonValue::Kind::Uint)
        return false;
    out = field->uint_value;
    return true;
}

[[nodiscard]] bool ReadRequiredString(
    const JsonValue& obj, const std::string_view key, std::string_view& out) noexcept
{
    const JsonValue* const field = FindObjectField(obj, key);
    if (field == nullptr || field->kind != JsonValue::Kind::String)
        return false;
    out = field->string_value;
    return true;
}
[[nodiscard]] InterchangeResult<GlbContainerSummary> ValidateGlbBinaryFraming(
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

[[nodiscard]] bool HasJsonGltfVersion2Token(const std::string_view json_text) noexcept
{
    constexpr std::string_view kKey = "\"version\"";
    constexpr std::string_view kVal = "\"2.0\"";
    std::size_t search_pos = 0U;
    while (search_pos < json_text.size())
    {
        const std::size_t found = json_text.find(kKey, search_pos);
        if (found == std::string_view::npos)
            return false;
        std::size_t p = found + kKey.size();
        while (p < json_text.size() &&
               (json_text[p] == ' ' || json_text[p] == '\t' || json_text[p] == '\r' ||
                   json_text[p] == '\n'))
        {
            ++p;
        }
        if (p < json_text.size() && json_text[p] == ':')
        {
            ++p;
            while (p < json_text.size() &&
                   (json_text[p] == ' ' || json_text[p] == '\t' || json_text[p] == '\r' ||
                       json_text[p] == '\n'))
            {
                ++p;
            }
            if (json_text.substr(p).starts_with(kVal))
                return true;
        }
        search_pos = found + kKey.size();
    }
    return false;
}

[[nodiscard]] InterchangeResult<TextureStorageIR> DecodeUncompressedRgba8Png(
    const std::span<const std::byte> png_bytes,
    const std::uint32_t max_dimension,
    const std::uint64_t max_input_bytes) noexcept
{
    if (max_dimension == 0U || max_input_bytes == 0U)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
            "png decoder limits must be positive"));
    }
    const std::uint32_t clamped_dim =
        std::min(max_dimension, kGlbImportHardMaxTextureDimension);
    const std::uint64_t clamped_bytes = std::min(max_input_bytes, kGlbImportHardMaxBytes);
    if (png_bytes.size() > clamped_bytes)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
            "png payload exceeds decoder byte budget"));
    }
    if (png_bytes.size() < 8U + 25U + 12U)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
            "png container is truncated"));
    }
    for (std::size_t i = 0U; i < kPngSignature.size(); ++i)
    {
        if (ByteAt(png_bytes, i) != kPngSignature[i])
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "png signature is invalid"));
        }
    }

    try
    {
        std::size_t cursor = 8U;
        bool seen_ihdr = false;
        bool seen_idat = false;
        bool idat_closed = false;
        bool seen_iend = false;
        std::uint32_t width = 0U;
        std::uint32_t height = 0U;
        std::uint64_t idat_payload_bytes = 0U;
        std::vector<std::byte> combined_idat;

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
                width = ReadBe32(payload, 0U);
                height = ReadBe32(payload, 4U);
                const std::uint8_t bit_depth = ByteAt(payload, 8U);
                const std::uint8_t color_type = ByteAt(payload, 9U);
                const std::uint8_t compression = ByteAt(payload, 10U);
                const std::uint8_t filter = ByteAt(payload, 11U);
                const std::uint8_t interlace = ByteAt(payload, 12U);
                if (width == 0U || height == 0U)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidImage,
                        "png dimensions must be positive"));
                }
                if (width > clamped_dim || height > clamped_dim)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                        "png dimensions exceed decoder budget"));
                }
                if (bit_depth != 8U || color_type != 6U || compression != 0U || filter != 0U ||
                    interlace != 0U)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidImage,
                        "png decoder requires 8-bit non-interlaced RGBA8 format"));
                }
                seen_ihdr = true;
            }
            else if (chunk_type == "IHDR")
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "png container contains duplicate IHDR chunk"));
            }
            else if (chunk_type == "IDAT")
            {
                if (idat_closed)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "png IDAT chunks must be consecutive"));
                }
                seen_idat = true;
                std::uint64_t next_idat = 0U;
                if (!CheckedAdd(idat_payload_bytes, payload.size(), next_idat) ||
                    next_idat > clamped_bytes)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                        "png IDAT payload exceeds decoder budget"));
                }
                idat_payload_bytes = next_idat;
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

        if (!seen_ihdr || !seen_iend || !seen_idat || combined_idat.size() < 6U)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "png container missing required IHDR, IDAT, or IEND chunks"));
        }

        const std::uint8_t cmf = ByteAt(combined_idat, 0U);
        const std::uint8_t flg = ByteAt(combined_idat, 1U);
        const std::uint8_t cinfo = static_cast<std::uint8_t>((cmf >> 4U) & 0x0FU);
        if ((cmf & 0x0FU) != 8U || cinfo > 7U ||
            ((static_cast<std::uint16_t>(cmf) << 8U) | flg) % 31U != 0U || (flg & 0x20U) != 0U)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "png zlib header is invalid"));
        }

        std::uint64_t row_bytes = 0U;
        std::uint64_t expected_rgba_bytes = 0U;
        std::uint64_t scanline_stride = 0U;
        std::uint64_t expected_filtered = 0U;
        if (!CheckedMul(width, 4U, row_bytes) ||
            !CheckedMul(row_bytes, height, expected_rgba_bytes) ||
            !CheckedAdd(row_bytes, 1U, scanline_stride) ||
            !CheckedMul(scanline_stride, height, expected_filtered) ||
            expected_rgba_bytes > std::numeric_limits<std::uint32_t>::max())
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::Overflow,
                "png decoded byte size overflows"));
        }

        const std::size_t zdata_end = combined_idat.size() - 4U;
        // Stored deflate blocks (BTYPE=00) never compress data, so raw filtered
        // byte count cannot exceed the available deflate stream payload bytes.
        if (expected_filtered > static_cast<std::uint64_t>(zdata_end - 2U))
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "png stored deflate stream is smaller than IHDR scanline payload"));
        }

        std::vector<std::byte> pixels;
        pixels.reserve(static_cast<std::size_t>(expected_rgba_bytes));

        std::size_t zcursor = 2U;
        std::uint64_t decoded_bytes = 0U;
        std::uint64_t pos_in_scanline = 0U;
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
            const std::uint8_t btype = static_cast<std::uint8_t>((header >> 1U) & 0x03U);
            if (btype != 0U || (header & 0xF8U) != 0U)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidImage,
                    "png decoder supports uncompressed stored deflate blocks only"));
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
            if (static_cast<std::uint64_t>(len) > expected_filtered - decoded_bytes)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "png stored deflate payload exceeds IHDR scanline bytes"));
            }
            for (std::size_t i = 0U; i < static_cast<std::size_t>(len); ++i)
            {
                const std::uint8_t value = ByteAt(combined_idat, zcursor + i);
                adler_s1 = (adler_s1 + value) % kAdler32Modulus;
                adler_s2 = (adler_s2 + adler_s1) % kAdler32Modulus;
                if (pos_in_scanline == 0U)
                {
                    if (value > 4U)
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::MalformedContainer,
                            "png scanline filter byte is out of range"));
                    }
                    if (value != 0U)
                    {
                        return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidImage,
                            "png decoder supports filter type 0 scanlines only"));
                    }
                }
                else
                {
                    pixels.push_back(static_cast<std::byte>(value));
                }
                ++pos_in_scanline;
                if (pos_in_scanline == scanline_stride)
                    pos_in_scanline = 0U;
            }
            decoded_bytes += len;
            zcursor += len;
        }

        if (!seen_final_block || decoded_bytes != expected_filtered ||
            pixels.size() != expected_rgba_bytes)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "png decoded scanline byte count does not match IHDR"));
        }

        const std::uint32_t stored_adler = ReadBe32(combined_idat, zdata_end);
        const std::uint32_t computed_adler = (adler_s2 << 16U) | adler_s1;
        if (stored_adler != computed_adler)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::ChecksumMismatch,
                "png zlib Adler-32 checksum mismatch"));
        }

        TextureStoragePlaneIR plane{};
        plane.width = width;
        plane.height = height;
        plane.element_encoding = TextureTransferElementEncoding::Packed32;
        plane.bytes = std::move(pixels);

        TextureStorageBlockIR block{};
        block.planes.push_back(std::move(plane));

        TextureStorageIR texture{};
        texture.width = width;
        texture.height = height;
        texture.sample_encoding = TextureSampleEncoding::Packed32;
        texture.blocks.push_back(std::move(block));
        return texture;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::AllocationFailed,
            "png decoder allocation failed"));
    }
    catch (const std::length_error&)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::Overflow,
            "png decoder length overflow"));
    }
    catch (...)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
            "png decoder unexpected failure"));
    }
}

[[nodiscard]] InterchangeResult<ImportedTexturedGlbModel> ImportGlbModelInternal(
    const std::span<const std::byte> glb_bytes,
    const GlbImportLimits& requested_limits,
    const bool decode_materials_and_textures) noexcept
{
    if (!std::isfinite(requested_limits.maximum_coordinate_abs))
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue,
            "glb import maximum_coordinate_abs must be finite"));
    }
    if (requested_limits.maximum_glb_bytes == 0U || requested_limits.maximum_vertices == 0U ||
        requested_limits.maximum_triangles == 0U || !(requested_limits.maximum_coordinate_abs > 0.0F) ||
        requested_limits.maximum_primitives == 0U ||
        requested_limits.maximum_image_dimension == 0U)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
            "glb import limits must be positive"));
    }

    const GlbImportLimits limits{
        .maximum_glb_bytes = std::min(requested_limits.maximum_glb_bytes, kGlbImportHardMaxBytes),
        .maximum_vertices = std::min(requested_limits.maximum_vertices, kGlbImportHardMaxVertices),
        .maximum_triangles =
            std::min(requested_limits.maximum_triangles, kGlbImportHardMaxTriangles),
        .maximum_coordinate_abs =
            std::min(requested_limits.maximum_coordinate_abs, kGlbImportHardMaxCoordinateAbs),
        .maximum_primitives =
            std::min(requested_limits.maximum_primitives, kGlbImportHardMaxPrimitives),
        .maximum_image_dimension = std::min(
            requested_limits.maximum_image_dimension, kGlbImportHardMaxTextureDimension),
    };

    if (glb_bytes.empty())
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::EmptyInput, "glb importer input is empty"));
    }
    if (glb_bytes.size() > limits.maximum_glb_bytes)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
            "glb input exceeds importer byte budget"));
    }

    const auto base = ValidateGlbBinaryFraming(glb_bytes);
    if (!base)
        return std::unexpected(base.error());
    if (base->bin_chunk_bytes == 0U)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
            "glb container requires a BIN chunk for mesh import"));
    }

    const std::string_view json_text(
        reinterpret_cast<const char*>(glb_bytes.data() + 20U), base->json_chunk_bytes);
    const std::span<const std::byte> bin_span(
        glb_bytes.data() + 20U + static_cast<std::size_t>(base->json_chunk_bytes) + 8U,
        static_cast<std::size_t>(base->bin_chunk_bytes));

    try
    {
        JsonValue root;
        BoundedJsonParser parser(json_text);
        if (!parser.ParseRoot(root) || root.kind != JsonValue::Kind::Object)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "glb JSON chunk is malformed"));
        }
        if (ContainsUriKey(root))
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "glb JSON must not contain external URI keys"));
        }

        const JsonValue* const asset_obj = FindObjectField(root, "asset");
        std::string_view asset_version;
        if (asset_obj == nullptr || !ReadRequiredString(*asset_obj, "version", asset_version) ||
            asset_version != "2.0")
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "glb asset.version must be 2.0"));
        }

        const JsonValue* const buffers = FindObjectField(root, "buffers");
        const JsonValue* const buffer_views = FindObjectField(root, "bufferViews");
        const JsonValue* const accessors = FindObjectField(root, "accessors");
        const JsonValue* const meshes = FindObjectField(root, "meshes");
        const JsonValue* const images = FindObjectField(root, "images");
        const JsonValue* const materials = FindObjectField(root, "materials");
        const JsonValue* const textures = FindObjectField(root, "textures");
        const JsonValue* const samplers = FindObjectField(root, "samplers");
        if (buffers == nullptr || buffers->kind != JsonValue::Kind::Array ||
            buffers->array_value.empty() || buffer_views == nullptr ||
            buffer_views->kind != JsonValue::Kind::Array || accessors == nullptr ||
            accessors->kind != JsonValue::Kind::Array || meshes == nullptr ||
            meshes->kind != JsonValue::Kind::Array || meshes->array_value.empty() ||
            (images != nullptr && images->kind != JsonValue::Kind::Array) ||
            (materials != nullptr && materials->kind != JsonValue::Kind::Array) ||
            (textures != nullptr && textures->kind != JsonValue::Kind::Array) ||
            (samplers != nullptr && samplers->kind != JsonValue::Kind::Array))
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "glb JSON missing or invalid top-level glTF tables"));
        }

        std::uint64_t declared_buffer_bytes = 0U;
        if (!ReadRequiredUint(buffers->array_value[0], "byteLength", declared_buffer_bytes) ||
            declared_buffer_bytes == 0U || declared_buffer_bytes > bin_span.size())
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "glb buffer byteLength exceeds BIN chunk"));
        }

        struct ImportBufferView final
        {
            std::uint64_t offset = 0U;
            std::uint64_t length = 0U;
            std::uint64_t stride = 0U;
            bool has_stride = false;
            bool has_target = false;
        };
        auto resolve_view = [&](const std::uint64_t view_idx, ImportBufferView& out_view) -> bool {
            if (view_idx >= buffer_views->array_value.size())
                return false;
            const JsonValue& bv = buffer_views->array_value[static_cast<std::size_t>(view_idx)];
            std::uint64_t buffer_idx = 0U;
            std::uint64_t byte_offset = 0U;
            std::uint64_t byte_length = 0U;
            std::uint64_t byte_stride = 0U;
            if (!ReadRequiredUint(bv, "buffer", buffer_idx) || buffer_idx != 0U ||
                !ReadOptionalUint(bv, "byteOffset", 0U, byte_offset) ||
                !ReadRequiredUint(bv, "byteLength", byte_length) || byte_length == 0U ||
                !ReadOptionalUint(bv, "byteStride", 0U, byte_stride))
            {
                return false;
            }
            std::uint64_t end = 0U;
            if (!CheckedAdd(byte_offset, byte_length, end) || end > declared_buffer_bytes)
                return false;
            out_view.offset = byte_offset;
            out_view.length = byte_length;
            out_view.stride = byte_stride;
            out_view.has_stride = FindObjectField(bv, "byteStride") != nullptr;
            out_view.has_target = FindObjectField(bv, "target") != nullptr;
            return true;
        };

        struct ImportAccessor final
        {
            std::uint64_t data_offset = 0U;
            std::uint64_t stride = 0U;
            std::uint64_t count = 0U;
            std::uint64_t component_type = 0U;
        };
        auto resolve_accessor = [&](const std::uint64_t acc_idx, const std::string_view want_type,
                                    const bool allow_u16_or_u32,
                                    const std::uint64_t want_component,
                                    const std::uint64_t elem_bytes_if_fixed,
                                    const bool allow_byte_stride,
                                    const std::uint64_t max_allowed_count)
            -> InterchangeResult<ImportAccessor> {
            if (acc_idx >= accessors->array_value.size())
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "glb accessor index out of range"));
            }
            const JsonValue& acc = accessors->array_value[static_cast<std::size_t>(acc_idx)];
            if (FindObjectField(acc, "sparse") != nullptr)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "glb sparse accessors are not supported"));
            }
            std::uint64_t bv_idx = 0U;
            std::uint64_t acc_offset = 0U;
            std::uint64_t comp_type = 0U;
            std::uint64_t count = 0U;
            std::string_view type_name;
            if (!ReadRequiredUint(acc, "bufferView", bv_idx) ||
                !ReadOptionalUint(acc, "byteOffset", 0U, acc_offset) ||
                !ReadRequiredUint(acc, "componentType", comp_type) ||
                !ReadRequiredUint(acc, "count", count) ||
                !ReadRequiredString(acc, "type", type_name))
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "glb accessor missing required fields"));
            }
            if (type_name != want_type || count == 0U)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "glb accessor type or count is invalid"));
            }

            std::uint64_t elem_bytes = elem_bytes_if_fixed;
            std::uint64_t align_bytes = 4U;
            if (allow_u16_or_u32)
            {
                if (comp_type == kGltfComponentUnsignedShort)
                {
                    elem_bytes = 2U;
                    align_bytes = 2U;
                }
                else if (comp_type == kGltfComponentUnsignedInt)
                {
                    elem_bytes = 4U;
                    align_bytes = 4U;
                }
                else
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "glb index accessor must be UNSIGNED_SHORT or UNSIGNED_INT"));
                }
            }
            else if (comp_type != want_component)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "glb attribute accessor componentType is unsupported"));
            }

            if (count > max_allowed_count)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                    "glb accessor element count exceeds importer budget"));
            }

            ImportBufferView view{};
            if (!resolve_view(bv_idx, view))
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "glb accessor bufferView is invalid"));
            }
            if (view.has_stride)
            {
                if (!allow_byte_stride || view.stride < elem_bytes || view.stride > 252U ||
                    (view.stride % 4U) != 0U)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "glb bufferView byteStride is invalid"));
                }
            }

            const std::uint64_t effective_stride = view.has_stride ? view.stride : elem_bytes;
            std::uint64_t step_bytes = 0U;
            std::uint64_t needed_bytes = 0U;
            std::uint64_t acc_end_in_view = 0U;
            std::uint64_t abs_offset = 0U;
            if (!CheckedMul(count - 1U, effective_stride, step_bytes) ||
                !CheckedAdd(step_bytes, elem_bytes, needed_bytes) ||
                !CheckedAdd(acc_offset, needed_bytes, acc_end_in_view) ||
                acc_end_in_view > view.length ||
                !CheckedAdd(view.offset, acc_offset, abs_offset) ||
                (abs_offset % align_bytes) != 0U)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "glb accessor byte range or alignment is invalid"));
            }

            return ImportAccessor{
                .data_offset = abs_offset,
                .stride = effective_stride,
                .count = count,
                .component_type = comp_type,
            };
        };

        struct ResolvedPrimitive final
        {
            ImportAccessor pos_acc{};
            ImportAccessor idx_acc{};
            std::optional<ImportAccessor> uv_acc;
        };

        const std::uint64_t max_indices = static_cast<std::uint64_t>(limits.maximum_triangles) * 3U;
        std::vector<ResolvedPrimitive> resolved_primitives;
        std::uint64_t total_vertices = 0U;
        std::uint64_t total_triangles = 0U;
        std::uint64_t primitive_count = 0U;

        for (const JsonValue& mesh_entry : meshes->array_value)
        {
            if (mesh_entry.kind != JsonValue::Kind::Object)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "glb mesh entry must be a JSON object"));
            }
            const JsonValue* const primitives = FindObjectField(mesh_entry, "primitives");
            if (primitives == nullptr || primitives->kind != JsonValue::Kind::Array ||
                primitives->array_value.empty())
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "glb mesh missing primitives"));
            }

            for (const JsonValue& prim : primitives->array_value)
            {
                if (prim.kind != JsonValue::Kind::Object)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "glb primitive entry must be a JSON object"));
                }
                ++primitive_count;
                if (primitive_count > limits.maximum_primitives)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                        "glb primitive count exceeds importer budget"));
                }

                std::uint64_t mode = 4U;
                if (!ReadOptionalUint(prim, "mode", 4U, mode) || mode != 4U)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "glb primitive mode must be TRIANGLES (4)"));
                }

                if (FindObjectField(prim, "material") != nullptr)
                {
                    std::uint64_t mat_idx = 0U;
                    if (!ReadRequiredUint(prim, "material", mat_idx) || materials == nullptr ||
                        mat_idx >= materials->array_value.size())
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::MalformedContainer,
                            "glb primitive material index is out of bounds"));
                    }
                }

                const JsonValue* const attributes = FindObjectField(prim, "attributes");
                std::uint64_t pos_acc_idx = 0U;
                std::uint64_t idx_acc_idx = 0U;
                if (attributes == nullptr ||
                    !ReadRequiredUint(*attributes, "POSITION", pos_acc_idx) ||
                    !ReadRequiredUint(prim, "indices", idx_acc_idx))
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "glb primitive must declare POSITION and indices"));
                }

                const auto pos_acc = resolve_accessor(pos_acc_idx, "VEC3",
                    /*allow_u16_or_u32=*/false, kGltfComponentFloat, 12U,
                    /*allow_byte_stride=*/true, limits.maximum_vertices);
                if (!pos_acc)
                    return std::unexpected(pos_acc.error());

                const auto idx_acc = resolve_accessor(idx_acc_idx, "SCALAR",
                    /*allow_u16_or_u32=*/true, 0U, 0U,
                    /*allow_byte_stride=*/false, max_indices);
                if (!idx_acc)
                    return std::unexpected(idx_acc.error());
                if ((idx_acc->count % 3U) != 0U)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                        "glb triangle index count must be a multiple of three"));
                }

                std::optional<ImportAccessor> uv_acc_opt;
                if (FindObjectField(*attributes, "TEXCOORD_0") != nullptr)
                {
                    std::uint64_t uv_acc_idx = 0U;
                    if (!ReadRequiredUint(*attributes, "TEXCOORD_0", uv_acc_idx))
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::MalformedContainer,
                            "glb TEXCOORD_0 attribute index is invalid"));
                    }
                    const auto uv_acc = resolve_accessor(uv_acc_idx, "VEC2",
                        /*allow_u16_or_u32=*/false, kGltfComponentFloat, 8U,
                        /*allow_byte_stride=*/true, limits.maximum_vertices);
                    if (!uv_acc)
                        return std::unexpected(uv_acc.error());
                    if (uv_acc->count != pos_acc->count)
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::InvalidGeometry,
                            "glb TEXCOORD_0 count must match POSITION count"));
                    }
                    uv_acc_opt = *uv_acc;
                }

                const std::uint64_t prim_tris = idx_acc->count / 3U;
                std::uint64_t next_vertices = 0U;
                std::uint64_t next_triangles = 0U;
                if (!CheckedAdd(total_vertices, pos_acc->count, next_vertices) ||
                    !CheckedAdd(total_triangles, prim_tris, next_triangles))
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::Overflow,
                        "glb combined vertex or triangle count overflows"));
                }
                if (next_vertices > limits.maximum_vertices ||
                    next_triangles > limits.maximum_triangles)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                        "glb combined vertex or triangle count exceeds importer budget"));
                }
                total_vertices = next_vertices;
                total_triangles = next_triangles;

                resolved_primitives.push_back(ResolvedPrimitive{
                    .pos_acc = *pos_acc,
                    .idx_acc = *idx_acc,
                    .uv_acc = uv_acc_opt,
                });
            }
        }

        if (resolved_primitives.empty() || total_vertices == 0U || total_triangles == 0U)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "glb container contains no importable triangle primitives"));
        }

        bool all_have_uvs = true;
        for (const ResolvedPrimitive& rp : resolved_primitives)
        {
            if (!rp.uv_acc.has_value())
            {
                all_have_uvs = false;
                break;
            }
        }

        ImportedTexturedGlbModel out_model{};
        out_model.mesh_count = static_cast<std::uint32_t>(meshes->array_value.size());
        out_model.primitive_count = static_cast<std::uint32_t>(resolved_primitives.size());

        const bool store_uvs = decode_materials_and_textures && all_have_uvs;
        if (store_uvs)
        {
            out_model.uvs.reserve(static_cast<std::size_t>(total_vertices));
            out_model.has_texcoord_0 = true;
        }

        SpatialMeshIR& mesh = out_model.spatial_mesh;
        mesh.vertices.reserve(static_cast<std::size_t>(total_vertices));
        mesh.triangles.reserve(static_cast<std::size_t>(total_triangles));
        mesh.leaf_triangle_references.reserve(static_cast<std::size_t>(total_triangles));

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

        std::uint32_t running_triangle_index = 0U;
        for (const ResolvedPrimitive& rp : resolved_primitives)
        {
            if (rp.uv_acc.has_value())
            {
                for (std::uint64_t i = 0U; i < rp.uv_acc->count; ++i)
                {
                    const std::size_t off =
                        static_cast<std::size_t>(rp.uv_acc->data_offset + i * rp.uv_acc->stride);
                    const float u = ReadF32Le(bin_span, off);
                    const float v = ReadF32Le(bin_span, off + 4U);
                    if (!std::isfinite(u) || !std::isfinite(v))
                    {
                        return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue,
                            "glb TEXCOORD_0 contains a non-finite UV coordinate"));
                    }
                    if (store_uvs)
                    {
                        out_model.uvs.push_back(std::array<float, 2>{
                            CanonicalizeZero(u),
                            CanonicalizeZero(v),
                        });
                    }
                }
            }

            const std::uint32_t base_vertex = static_cast<std::uint32_t>(mesh.vertices.size());
            for (std::uint64_t i = 0U; i < rp.pos_acc.count; ++i)
            {
                const std::size_t off =
                    static_cast<std::size_t>(rp.pos_acc.data_offset + i * rp.pos_acc.stride);
                const float x = ReadF32Le(bin_span, off);
                const float y = ReadF32Le(bin_span, off + 4U);
                const float z = ReadF32Le(bin_span, off + 8U);
                if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue,
                        "glb POSITION contains a non-finite vertex coordinate"));
                }
                if (std::fabs(x) > limits.maximum_coordinate_abs ||
                    std::fabs(y) > limits.maximum_coordinate_abs ||
                    std::fabs(z) > limits.maximum_coordinate_abs)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                        "glb POSITION vertex exceeds maximum coordinate magnitude"));
                }
                const Float3IR vertex{
                    .x = CanonicalizeZero(x),
                    .y = CanonicalizeZero(y),
                    .z = CanonicalizeZero(z),
                };
                min_bound.x = std::min(min_bound.x, vertex.x);
                min_bound.y = std::min(min_bound.y, vertex.y);
                min_bound.z = std::min(min_bound.z, vertex.z);
                max_bound.x = std::max(max_bound.x, vertex.x);
                max_bound.y = std::max(max_bound.y, vertex.y);
                max_bound.z = std::max(max_bound.z, vertex.z);
                mesh.vertices.push_back(vertex);
            }

            const std::uint64_t prim_tris = rp.idx_acc.count / 3U;
            auto read_index = [&](const std::uint64_t idx_pos) noexcept -> std::uint32_t {
                if (rp.idx_acc.component_type == kGltfComponentUnsignedShort)
                {
                    return static_cast<std::uint32_t>(ReadLe16(bin_span,
                        static_cast<std::size_t>(rp.idx_acc.data_offset + idx_pos * 2U)));
                }
                return ReadLe32(
                    bin_span, static_cast<std::size_t>(rp.idx_acc.data_offset + idx_pos * 4U));
            };

            for (std::uint64_t tri = 0U; tri < prim_tris; ++tri)
            {
                const std::uint32_t i0 = read_index(tri * 3U + 0U);
                const std::uint32_t i1 = read_index(tri * 3U + 1U);
                const std::uint32_t i2 = read_index(tri * 3U + 2U);
                if (static_cast<std::uint64_t>(i0) >= rp.pos_acc.count ||
                    static_cast<std::uint64_t>(i1) >= rp.pos_acc.count ||
                    static_cast<std::uint64_t>(i2) >= rp.pos_acc.count)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                        "glb triangle vertex index is out of vertex range"));
                }
                mesh.triangles.push_back(SpatialTriangleIR{
                    .vertex_indices = {base_vertex + i0, base_vertex + i1, base_vertex + i2},
                });
                mesh.leaf_triangle_references.push_back(running_triangle_index++);
            }
        }

        mesh.leaves.push_back(SpatialLeafIR{
            .bounds = Bounds3IR{.minimum = min_bound, .maximum = max_bound},
            .first_triangle_reference = 0U,
            .triangle_reference_count = static_cast<std::uint32_t>(total_triangles),
        });
        mesh.root = SpatialElementRefIR{
            .kind = SpatialElementKind::Leaf,
            .index = 0U,
        };

        if (!decode_materials_and_textures)
            return out_model;

        if (samplers != nullptr)
        {
            for (const JsonValue& samp_entry : samplers->array_value)
            {
                if (samp_entry.kind != JsonValue::Kind::Object)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "glb sampler entry must be a JSON object"));
                }
            }
        }

        std::vector<std::optional<std::uint64_t>> texture_sources;
        if (textures != nullptr)
        {
            if (textures->array_value.size() > limits.maximum_primitives)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                    "glb texture count exceeds importer budget"));
            }
            texture_sources.reserve(textures->array_value.size());
            for (const JsonValue& tex_entry : textures->array_value)
            {
                if (tex_entry.kind != JsonValue::Kind::Object)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "glb texture entry must be a JSON object"));
                }
                if (FindObjectField(tex_entry, "sampler") != nullptr)
                {
                    std::uint64_t sampler_idx = 0U;
                    if (!ReadRequiredUint(tex_entry, "sampler", sampler_idx) ||
                        samplers == nullptr || sampler_idx >= samplers->array_value.size())
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::MalformedContainer,
                            "glb texture sampler index is out of bounds"));
                    }
                }
                std::optional<std::uint64_t> src_img;
                if (FindObjectField(tex_entry, "source") != nullptr)
                {
                    std::uint64_t img_idx = 0U;
                    if (!ReadRequiredUint(tex_entry, "source", img_idx) || images == nullptr ||
                        img_idx >= images->array_value.size())
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::MalformedContainer,
                            "glb texture source image index is out of bounds"));
                    }
                    src_img = img_idx;
                }
                texture_sources.push_back(src_img);
            }
        }

        auto validate_texture_info = [&](const JsonValue& parent,
                                         const std::string_view field_name,
                                         std::optional<std::uint64_t>* const out_tex_idx) -> bool {
            const JsonValue* const info = FindObjectField(parent, field_name);
            if (info == nullptr)
                return true;
            if (info->kind != JsonValue::Kind::Object)
                return false;
            std::uint64_t tex_idx = 0U;
            if (!ReadRequiredUint(*info, "index", tex_idx) ||
                tex_idx >= texture_sources.size())
            {
                return false;
            }
            if (out_tex_idx != nullptr)
                *out_tex_idx = tex_idx;
            return true;
        };

        std::vector<std::optional<std::uint64_t>> material_base_images;
        std::optional<std::size_t> primary_image_index;
        if (materials != nullptr)
        {
            if (materials->array_value.size() > limits.maximum_primitives)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                    "glb material count exceeds importer budget"));
            }
            material_base_images.reserve(materials->array_value.size());
            for (const JsonValue& mat_entry : materials->array_value)
            {
                if (mat_entry.kind != JsonValue::Kind::Object)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "glb material entry must be a JSON object"));
                }
                std::optional<std::uint64_t> base_img;
                const JsonValue* const pbr = FindObjectField(mat_entry, "pbrMetallicRoughness");
                if (pbr != nullptr)
                {
                    if (pbr->kind != JsonValue::Kind::Object)
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::MalformedContainer,
                            "glb pbrMetallicRoughness must be a JSON object"));
                    }
                    std::optional<std::uint64_t> base_tex_idx;
                    if (!validate_texture_info(*pbr, "baseColorTexture", &base_tex_idx) ||
                        !validate_texture_info(*pbr, "metallicRoughnessTexture", nullptr))
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::MalformedContainer,
                            "glb material PBR texture reference is invalid"));
                    }
                    if (base_tex_idx.has_value())
                    {
                        base_img = texture_sources[static_cast<std::size_t>(*base_tex_idx)];
                        if (base_img.has_value() && !primary_image_index.has_value())
                            primary_image_index = static_cast<std::size_t>(*base_img);
                    }
                }
                if (!validate_texture_info(mat_entry, "normalTexture", nullptr) ||
                    !validate_texture_info(mat_entry, "occlusionTexture", nullptr) ||
                    !validate_texture_info(mat_entry, "emissiveTexture", nullptr))
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "glb material auxiliary texture reference is invalid"));
                }
                material_base_images.push_back(base_img);
            }
        }

        const std::size_t img_count = images != nullptr ? images->array_value.size() : 0U;
        if (img_count > limits.maximum_primitives)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                "glb image count exceeds importer budget"));
        }
        if (img_count > 0U)
        {
            const std::size_t chosen_img = primary_image_index.value_or(0U);
            using ImageSlice = std::pair<std::uint64_t, std::uint64_t>;
            std::vector<ImageSlice> image_slices;
            image_slices.reserve(img_count);
            for (std::size_t img_idx = 0U; img_idx < img_count; ++img_idx)
            {
                const JsonValue& img = images->array_value[img_idx];
                if (img.kind != JsonValue::Kind::Object)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "glb image entry must be a JSON object"));
                }
                std::string_view mime_type;
                std::uint64_t img_bv_idx = 0U;
                if (!ReadRequiredString(img, "mimeType", mime_type) ||
                    !ReadRequiredUint(img, "bufferView", img_bv_idx))
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "glb embedded image must declare mimeType and bufferView"));
                }
                if (mime_type != "image/png")
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidImage,
                        "glb embedded image mimeType must be image/png"));
                }
                ImportBufferView img_view{};
                if (!resolve_view(img_bv_idx, img_view) || img_view.has_target ||
                    img_view.has_stride)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "glb embedded image bufferView is invalid"));
                }
                image_slices.emplace_back(img_view.offset, img_view.length);
            }

            // Deduplicate (offset, length) image slices and cap cumulative unique slice bytes
            // at limits.maximum_glb_bytes so aliased or overlapping images[] entries cannot
            // amplify PNG decode/validation work.
            std::vector<ImageSlice> validated_slices;
            validated_slices.reserve(img_count);
            std::uint64_t cumulative_image_bytes = 0U;

            const ImageSlice chosen_slice = image_slices[chosen_img];
            if (!CheckedAdd(cumulative_image_bytes, chosen_slice.second, cumulative_image_bytes) ||
                cumulative_image_bytes > limits.maximum_glb_bytes)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                    "glb unique embedded image bytes exceed importer budget"));
            }
            {
                const std::span<const std::byte> chosen_png = bin_span.subspan(
                    static_cast<std::size_t>(chosen_slice.first),
                    static_cast<std::size_t>(chosen_slice.second));
                auto decoded = DecodeUncompressedRgba8Png(
                    chosen_png, limits.maximum_image_dimension, limits.maximum_glb_bytes);
                if (!decoded)
                    return std::unexpected(std::move(decoded.error()));
                out_model.embedded_texture = std::move(*decoded);
                out_model.has_embedded_texture = true;
                validated_slices.push_back(chosen_slice);
            }

            ExportLimits secondary_png_limits{};
            secondary_png_limits.maximum_output_bytes = limits.maximum_glb_bytes;
            secondary_png_limits.maximum_image_dimension = limits.maximum_image_dimension;
            for (std::size_t img_idx = 0U; img_idx < img_count; ++img_idx)
            {
                const ImageSlice slice = image_slices[img_idx];
                const auto it =
                    std::lower_bound(validated_slices.begin(), validated_slices.end(), slice);
                if (it != validated_slices.end() && *it == slice)
                    continue;
                if (!CheckedAdd(cumulative_image_bytes, slice.second, cumulative_image_bytes) ||
                    cumulative_image_bytes > limits.maximum_glb_bytes)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                        "glb unique embedded image bytes exceed importer budget"));
                }
                const std::span<const std::byte> png_slice = bin_span.subspan(
                    static_cast<std::size_t>(slice.first), static_cast<std::size_t>(slice.second));
                const auto validated = ValidatePngContainer(png_slice, secondary_png_limits);
                if (!validated)
                    return std::unexpected(validated.error());
                validated_slices.insert(it, slice);
            }
        }

        const std::size_t mat_count = material_base_images.size();
        if (mat_count > 0U || img_count > 0U)
        {
            MaterialCatalogIR catalog{};
            catalog.names.reserve(mat_count + img_count);
            for (std::size_t m = 0U; m < mat_count; ++m)
                catalog.names.push_back("mat_" + std::to_string(m));
            for (std::size_t i = 0U; i < img_count; ++i)
                catalog.names.push_back("tex_" + std::to_string(i));

            if (mat_count > 0U)
            {
                catalog.materials.reserve(mat_count);
                for (std::size_t m = 0U; m < mat_count; ++m)
                {
                    MaterialCatalogEntryIR entry{};
                    entry.name_indices[0U] = static_cast<std::uint32_t>(m);
                    entry.name_count = 1U;
                    if (material_base_images[m].has_value())
                    {
                        entry.name_indices[1U] =
                            static_cast<std::uint32_t>(mat_count + *material_base_images[m]);
                        entry.name_count = 2U;
                    }
                    catalog.materials.push_back(entry);
                }
            }
            else
            {
                catalog.materials.reserve(img_count);
                for (std::size_t i = 0U; i < img_count; ++i)
                {
                    MaterialCatalogEntryIR entry{};
                    entry.name_indices[0U] = static_cast<std::uint32_t>(i);
                    entry.name_count = 1U;
                    catalog.materials.push_back(entry);
                }
            }
            out_model.material_catalog = std::move(catalog);
        }

        return out_model;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::AllocationFailed,
            "glb importer allocation failed"));
    }
    catch (const std::length_error&)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::Overflow, "glb importer length overflow"));
    }
    catch (...)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
            "glb importer unexpected failure"));
    }
}

[[nodiscard]] bool IsPrintableAsciiName(const std::string_view text) noexcept
{
    if (text.empty() || text.size() > 128U)
        return false;
    for (const char ch : text)
    {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte < 0x20U || byte > 0x7EU)
            return false;
    }
    return true;
}

void AppendJsonEscapedString(std::string& out, const std::string_view text)
{
    out.push_back('"');
    for (const char ch : text)
    {
        if (ch == '"' || ch == '\\')
            out.push_back('\\');
        out.push_back(ch);
    }
    out.push_back('"');
}

[[nodiscard]] bool ReadJsonNumber(const JsonValue& val, double& out) noexcept
{
    if (val.kind == JsonValue::Kind::Uint)
    {
        out = static_cast<double>(val.uint_value);
        return std::isfinite(out);
    }
    if (val.kind == JsonValue::Kind::Number)
    {
        out = val.number_value;
        return std::isfinite(out);
    }
    return false;
}

[[nodiscard]] bool ValidateQuaternionNormalized(const std::array<float, 4>& q) noexcept
{
    for (const float c : q)
    {
        if (!std::isfinite(c))
            return false;
    }
    const double len_sq = static_cast<double>(q[0]) * static_cast<double>(q[0]) +
                          static_cast<double>(q[1]) * static_cast<double>(q[1]) +
                          static_cast<double>(q[2]) * static_cast<double>(q[2]) +
                          static_cast<double>(q[3]) * static_cast<double>(q[3]);
    if (!std::isfinite(len_sq))
        return false;
    const double len = std::sqrt(len_sq);
    return std::fabs(len - 1.0) <= 1.0e-3;
}

[[nodiscard]] Matrix4x4IR MultiplyRowMajor(const Matrix4x4IR& a, const Matrix4x4IR& b) noexcept
{
    Matrix4x4IR out{};
    for (std::size_t r = 0U; r < 4U; ++r)
    {
        for (std::size_t c = 0U; c < 4U; ++c)
        {
            double sum = 0.0;
            for (std::size_t k = 0U; k < 4U; ++k)
            {
                sum += static_cast<double>(a.row_major[r * 4U + k]) *
                       static_cast<double>(b.row_major[k * 4U + c]);
            }
            out.row_major[r * 4U + c] = CanonicalizeZero(static_cast<float>(sum));
        }
    }
    return out;
}

[[nodiscard]] bool InvertRowMajor4x4(const Matrix4x4IR& m, Matrix4x4IR& out) noexcept
{
    double aug[4][8]{};
    for (std::size_t r = 0U; r < 4U; ++r)
    {
        for (std::size_t c = 0U; c < 4U; ++c)
        {
            const double val = static_cast<double>(m.row_major[r * 4U + c]);
            if (!std::isfinite(val))
                return false;
            aug[r][c] = val;
            aug[r][4U + c] = (r == c) ? 1.0 : 0.0;
        }
    }
    for (std::size_t col = 0U; col < 4U; ++col)
    {
        std::size_t pivot_row = col;
        double pivot_abs = std::fabs(aug[col][col]);
        for (std::size_t r = col + 1U; r < 4U; ++r)
        {
            const double candidate = std::fabs(aug[r][col]);
            if (candidate > pivot_abs)
            {
                pivot_abs = candidate;
                pivot_row = r;
            }
        }
        if (!std::isfinite(pivot_abs) || pivot_abs < 1.0e-12)
            return false;
        if (pivot_row != col)
        {
            for (std::size_t j = 0U; j < 8U; ++j)
                std::swap(aug[col][j], aug[pivot_row][j]);
        }
        const double inv_pivot = 1.0 / aug[col][col];
        for (std::size_t j = 0U; j < 8U; ++j)
            aug[col][j] *= inv_pivot;
        for (std::size_t r = 0U; r < 4U; ++r)
        {
            if (r == col)
                continue;
            const double factor = aug[r][col];
            if (factor == 0.0)
                continue;
            for (std::size_t j = 0U; j < 8U; ++j)
                aug[r][j] -= factor * aug[col][j];
        }
    }
    for (std::size_t r = 0U; r < 4U; ++r)
    {
        for (std::size_t c = 0U; c < 4U; ++c)
        {
            const float f = static_cast<float>(aug[r][4U + c]);
            if (!std::isfinite(f))
                return false;
            out.row_major[r * 4U + c] = CanonicalizeZero(f);
        }
    }
    return true;
}

[[nodiscard]] std::array<float, 16> RowMajorToGltfColumnMajor(const Matrix4x4IR& m) noexcept
{
    std::array<float, 16> col{};
    for (std::size_t r = 0U; r < 4U; ++r)
    {
        for (std::size_t c = 0U; c < 4U; ++c)
            col[c * 4U + r] = CanonicalizeZero(m.row_major[r * 4U + c]);
    }
    return col;
}

[[nodiscard]] Matrix4x4IR GltfColumnMajorToRowMajor(const std::array<float, 16>& col) noexcept
{
    Matrix4x4IR m{};
    for (std::size_t r = 0U; r < 4U; ++r)
    {
        for (std::size_t c = 0U; c < 4U; ++c)
            m.row_major[r * 4U + c] = CanonicalizeZero(col[c * 4U + r]);
    }
    return m;
}

[[nodiscard]] Matrix4x4IR ComposeTrsRowMajor(
    const std::array<float, 3>& t,
    const std::array<float, 4>& q,
    const std::array<float, 3>& s) noexcept
{
    const double x = static_cast<double>(q[0]);
    const double y = static_cast<double>(q[1]);
    const double z = static_cast<double>(q[2]);
    const double w = static_cast<double>(q[3]);

    const double xx = x * x;
    const double yy = y * y;
    const double zz = z * z;
    const double xy = x * y;
    const double xz = x * z;
    const double yz = y * z;
    const double wx = w * x;
    const double wy = w * y;
    const double wz = w * z;

    const double sx = static_cast<double>(s[0]);
    const double sy = static_cast<double>(s[1]);
    const double sz = static_cast<double>(s[2]);

    Matrix4x4IR out{};
    out.row_major = {
        CanonicalizeZero(static_cast<float>((1.0 - 2.0 * (yy + zz)) * sx)),
        CanonicalizeZero(static_cast<float>((2.0 * (xy - wz)) * sy)),
        CanonicalizeZero(static_cast<float>((2.0 * (xz + wy)) * sz)),
        CanonicalizeZero(t[0]),
        CanonicalizeZero(static_cast<float>((2.0 * (xy + wz)) * sx)),
        CanonicalizeZero(static_cast<float>((1.0 - 2.0 * (xx + zz)) * sy)),
        CanonicalizeZero(static_cast<float>((2.0 * (yz - wx)) * sz)),
        CanonicalizeZero(t[1]),
        CanonicalizeZero(static_cast<float>((2.0 * (xz - wy)) * sx)),
        CanonicalizeZero(static_cast<float>((2.0 * (yz + wx)) * sy)),
        CanonicalizeZero(static_cast<float>((1.0 - 2.0 * (xx + yy)) * sz)),
        CanonicalizeZero(t[2]),
        0.0F,
        0.0F,
        0.0F,
        1.0F,
    };
    return out;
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

InterchangeResult<std::vector<std::byte>> ExportTexturedMeshToGlb(
    const TexturedMeshExportInput& input, const ExportLimits& requested_limits) noexcept
{
    const ExportLimits limits = TightenLimits(requested_limits);
    if (input.positions.empty() || input.indices.empty())
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::EmptyInput,
            "textured mesh export requires vertices and triangles"));
    }
    if (input.uvs.size() != input.positions.size())
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
            "textured mesh UV count must match vertex count"));
    }
    if ((input.indices.size() % 3U) != 0U)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
            "textured mesh triangle index count must be a multiple of three"));
    }

    const std::uint64_t vertex_count = input.positions.size();
    const std::uint64_t triangle_count = input.indices.size() / 3U;
    if (vertex_count > limits.maximum_vertices || triangle_count > limits.maximum_triangles)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
            "textured mesh exceeds exporter vertex or triangle budget"));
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
    for (const Float3IR& vertex : input.positions)
    {
        if (!std::isfinite(vertex.x) || !std::isfinite(vertex.y) || !std::isfinite(vertex.z))
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue,
                "textured mesh contains a non-finite vertex coordinate"));
        }
        const float cx = CanonicalizeZero(vertex.x);
        const float cy = CanonicalizeZero(vertex.y);
        const float cz = CanonicalizeZero(vertex.z);
        min_bound.x = std::min(min_bound.x, cx);
        min_bound.y = std::min(min_bound.y, cy);
        min_bound.z = std::min(min_bound.z, cz);
        max_bound.x = std::max(max_bound.x, cx);
        max_bound.y = std::max(max_bound.y, cy);
        max_bound.z = std::max(max_bound.z, cz);
    }

    std::array<float, 2> min_uv{
        std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::infinity(),
    };
    std::array<float, 2> max_uv{
        -std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity(),
    };
    for (const std::array<float, 2>& uv : input.uvs)
    {
        if (!std::isfinite(uv[0]) || !std::isfinite(uv[1]))
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue,
                "textured mesh contains a non-finite UV coordinate"));
        }
        const float cu = CanonicalizeZero(uv[0]);
        const float cv = CanonicalizeZero(uv[1]);
        min_uv[0] = std::min(min_uv[0], cu);
        min_uv[1] = std::min(min_uv[1], cv);
        max_uv[0] = std::max(max_uv[0], cu);
        max_uv[1] = std::max(max_uv[1], cv);
    }

    for (const std::uint32_t index : input.indices)
    {
        if (static_cast<std::uint64_t>(index) >= vertex_count)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                "textured mesh triangle index is out of vertex range"));
        }
    }

    const bool has_any_texture_field =
        !input.rgba8_pixels.empty() || input.texture_width != 0U || input.texture_height != 0U;
    std::vector<std::byte> embedded_png;
    if (has_any_texture_field)
    {
        if (input.rgba8_pixels.empty() || input.texture_width == 0U || input.texture_height == 0U)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidImage,
                "textured mesh texture specification must supply width, height, and RGBA8 pixels"));
        }
        auto png_result = ExportRgba8ToPng(
            input.texture_width, input.texture_height, input.rgba8_pixels, limits);
        if (!png_result)
            return std::unexpected(std::move(png_result.error()));
        embedded_png = std::move(*png_result);
    }

    std::uint64_t position_bytes = 0U;
    std::uint64_t uv_bytes = 0U;
    std::uint64_t index_bytes = 0U;
    std::uint64_t uv_offset = 0U;
    std::uint64_t index_offset = 0U;
    std::uint64_t png_offset = 0U;
    std::uint64_t bin_unpadded_bytes = 0U;
    std::uint64_t bin_plus_pad = 0U;
    if (!CheckedMul(vertex_count, 12U, position_bytes) ||
        !CheckedMul(vertex_count, 8U, uv_bytes) ||
        !CheckedMul(input.indices.size(), 4U, index_bytes) ||
        !CheckedAdd(0U, position_bytes, uv_offset) ||
        !CheckedAdd(uv_offset, uv_bytes, index_offset) ||
        !CheckedAdd(index_offset, index_bytes, png_offset) ||
        !CheckedAdd(png_offset, embedded_png.size(), bin_unpadded_bytes) ||
        !CheckedAdd(bin_unpadded_bytes, 3U, bin_plus_pad))
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::Overflow, "textured glb binary buffer size overflows"));
    }
    const std::uint64_t bin_padded_bytes = bin_plus_pad & ~std::uint64_t{3U};
    if (bin_padded_bytes > std::numeric_limits<std::uint32_t>::max())
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::Overflow, "textured glb BIN chunk exceeds 32-bit length"));
    }

    try
    {
        std::string json;
        json.reserve(1024U);
        json += "{\"asset\":{\"version\":\"2.0\",\"generator\":\"OpenOmega-SDK7\"},";
        json += "\"scene\":0,\"scenes\":[{\"nodes\":[0]}],";
        json += "\"nodes\":[{\"mesh\":0}],";
        if (!embedded_png.empty())
        {
            json += "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,"
                    "\"TEXCOORD_0\":1},\"indices\":2,\"material\":0,\"mode\":4}]}],";
            json += "\"samplers\":[{\"magFilter\":";
            json += std::to_string(kGltfFilterLinear);
            json += ",\"minFilter\":";
            json += std::to_string(kGltfFilterLinear);
            json += ",\"wrapS\":";
            json += std::to_string(kGltfWrapRepeat);
            json += ",\"wrapT\":";
            json += std::to_string(kGltfWrapRepeat);
            json += "}],\"images\":[{\"bufferView\":3,\"mimeType\":\"image/png\"}],";
            json += "\"textures\":[{\"sampler\":0,\"source\":0}],";
            json += "\"materials\":[{\"pbrMetallicRoughness\":{\"baseColorTexture\":"
                    "{\"index\":0},\"metallicFactor\":0,\"roughnessFactor\":0.85}}],";
        }
        else
        {
            json += "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,"
                    "\"TEXCOORD_0\":1},\"indices\":2,\"mode\":4}]}],";
        }

        json += "\"buffers\":[{\"byteLength\":";
        json += std::to_string(bin_unpadded_bytes);
        json += "}],\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":";
        json += std::to_string(position_bytes);
        json += ",\"target\":";
        json += std::to_string(kGltfTargetArrayBuffer);
        json += "},{\"buffer\":0,\"byteOffset\":";
        json += std::to_string(uv_offset);
        json += ",\"byteLength\":";
        json += std::to_string(uv_bytes);
        json += ",\"target\":";
        json += std::to_string(kGltfTargetArrayBuffer);
        json += "},{\"buffer\":0,\"byteOffset\":";
        json += std::to_string(index_offset);
        json += ",\"byteLength\":";
        json += std::to_string(index_bytes);
        json += ",\"target\":";
        json += std::to_string(kGltfTargetElementArrayBuffer);
        json += "}";
        if (!embedded_png.empty())
        {
            json += ",{\"buffer\":0,\"byteOffset\":";
            json += std::to_string(png_offset);
            json += ",\"byteLength\":";
            json += std::to_string(embedded_png.size());
            json += "}";
        }
        json += "],\"accessors\":[{\"bufferView\":0,\"componentType\":";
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
        json += std::to_string(kGltfComponentFloat);
        json += ",\"count\":";
        json += std::to_string(vertex_count);
        json += ",\"type\":\"VEC2\",\"min\":[";
        if (!FormatJsonFloat(json, min_uv[0]))
            return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue, "min.u"));
        json += ",";
        if (!FormatJsonFloat(json, min_uv[1]))
            return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue, "min.v"));
        json += "],\"max\":[";
        if (!FormatJsonFloat(json, max_uv[0]))
            return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue, "max.u"));
        json += ",";
        if (!FormatJsonFloat(json, max_uv[1]))
            return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue, "max.v"));
        json += "]},{\"bufferView\":2,\"componentType\":";
        json += std::to_string(kGltfComponentUnsignedInt);
        json += ",\"count\":";
        json += std::to_string(input.indices.size());
        json += ",\"type\":\"SCALAR\"}]}";

        std::uint64_t json_plus_pad = 0U;
        if (!CheckedAdd(json.size(), 3U, json_plus_pad))
        {
            return std::unexpected(MakeError(
                InterchangeExportErrorCode::Overflow, "textured glb JSON length overflows"));
        }
        const std::uint64_t json_padded_bytes = json_plus_pad & ~std::uint64_t{3U};
        std::uint64_t total_bytes = 0U;
        if (json_padded_bytes > std::numeric_limits<std::uint32_t>::max() ||
            !CheckedAdd(12U + 8U, json_padded_bytes, total_bytes) ||
            !CheckedAdd(total_bytes, 8U, total_bytes) ||
            !CheckedAdd(total_bytes, bin_padded_bytes, total_bytes) ||
            total_bytes > std::numeric_limits<std::uint32_t>::max())
        {
            return std::unexpected(MakeError(
                InterchangeExportErrorCode::Overflow, "textured glb total byte length overflows"));
        }
        if (total_bytes > limits.maximum_output_bytes)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                "textured glb output exceeds exporter byte budget"));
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
        for (const Float3IR& vertex : input.positions)
        {
            AppendF32Le(out, CanonicalizeZero(vertex.x));
            AppendF32Le(out, CanonicalizeZero(vertex.y));
            AppendF32Le(out, CanonicalizeZero(vertex.z));
        }
        for (const std::array<float, 2>& uv : input.uvs)
        {
            AppendF32Le(out, CanonicalizeZero(uv[0]));
            AppendF32Le(out, CanonicalizeZero(uv[1]));
        }
        for (const std::uint32_t index : input.indices)
            AppendLe32(out, index);
        if (!embedded_png.empty())
            out.insert(out.end(), embedded_png.begin(), embedded_png.end());
        while ((out.size() % 4U) != 0U)
            out.push_back(std::byte{0x00});

        return out;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::AllocationFailed,
            "textured glb exporter allocation failed"));
    }
    catch (const std::length_error&)
    {
        return std::unexpected(MakeError(
            InterchangeExportErrorCode::Overflow, "textured glb exporter length overflow"));
    }
    catch (...)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
            "textured glb exporter unexpected failure"));
    }
}

InterchangeResult<GlbContainerSummary> ValidateGlbContainer(
    const std::span<const std::byte> glb_bytes) noexcept
{
    const auto summary = ValidateGlbBinaryFraming(glb_bytes);
    if (!summary)
        return std::unexpected(summary.error());

    const std::string_view json_text(
        reinterpret_cast<const char*>(glb_bytes.data() + 20U), summary->json_chunk_bytes);
    if (!HasJsonGltfVersion2Token(json_text) ||
        json_text.find("\"uri\"") != std::string_view::npos)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
            "glb JSON chunk must declare version 2.0 with zero external URIs"));
    }

    return summary;
}

InterchangeResult<TexturedGlbContainerSummary> ValidateTexturedGlbContainer(
    const std::span<const std::byte> glb_bytes, const ExportLimits& requested_limits) noexcept
{
    const ExportLimits limits = TightenLimits(requested_limits);
    if (glb_bytes.size() > limits.maximum_output_bytes)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
            "textured glb container exceeds exporter byte budget"));
    }

    const auto base = ValidateGlbContainer(glb_bytes);
    if (!base)
        return std::unexpected(base.error());
    if (base->bin_chunk_bytes == 0U)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
            "textured glb container requires a BIN chunk"));
    }

    const std::string_view json_text(
        reinterpret_cast<const char*>(glb_bytes.data() + 20U), base->json_chunk_bytes);
    const std::span<const std::byte> bin_span(
        glb_bytes.data() + 20U + static_cast<std::size_t>(base->json_chunk_bytes) + 8U,
        static_cast<std::size_t>(base->bin_chunk_bytes));

    try
    {
        JsonValue root;
        BoundedJsonParser parser(json_text);
        if (!parser.ParseRoot(root) || root.kind != JsonValue::Kind::Object)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "textured glb JSON chunk is malformed"));
        }
        if (ContainsUriKey(root))
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "textured glb JSON must not contain external URI keys"));
        }

        const JsonValue* const asset_obj = FindObjectField(root, "asset");
        std::string_view asset_version;
        if (asset_obj == nullptr || !ReadRequiredString(*asset_obj, "version", asset_version) ||
            asset_version != "2.0")
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "textured glb asset.version must be 2.0"));
        }

        const JsonValue* const buffers = FindObjectField(root, "buffers");
        const JsonValue* const buffer_views = FindObjectField(root, "bufferViews");
        const JsonValue* const accessors = FindObjectField(root, "accessors");
        const JsonValue* const meshes = FindObjectField(root, "meshes");
        if (buffers == nullptr || buffers->kind != JsonValue::Kind::Array ||
            buffers->array_value.empty() || buffer_views == nullptr ||
            buffer_views->kind != JsonValue::Kind::Array || accessors == nullptr ||
            accessors->kind != JsonValue::Kind::Array || meshes == nullptr ||
            meshes->kind != JsonValue::Kind::Array || meshes->array_value.empty())
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "textured glb JSON missing required buffers, bufferViews, accessors, or meshes"));
        }

        std::uint64_t declared_buffer_bytes = 0U;
        if (!ReadRequiredUint(buffers->array_value[0], "byteLength", declared_buffer_bytes) ||
            declared_buffer_bytes == 0U || declared_buffer_bytes > bin_span.size())
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "textured glb buffer byteLength exceeds BIN chunk"));
        }

        struct ResolvedView final
        {
            std::uint64_t offset = 0U;
            std::uint64_t length = 0U;
            std::uint64_t stride = 0U;
            bool has_stride = false;
            bool has_target = false;
        };
        auto resolve_view = [&](const std::uint64_t view_idx, ResolvedView& out_view) -> bool {
            if (view_idx >= buffer_views->array_value.size())
                return false;
            const JsonValue& bv = buffer_views->array_value[static_cast<std::size_t>(view_idx)];
            std::uint64_t buffer_idx = 0U;
            std::uint64_t byte_offset = 0U;
            std::uint64_t byte_length = 0U;
            std::uint64_t byte_stride = 0U;
            if (!ReadRequiredUint(bv, "buffer", buffer_idx) || buffer_idx != 0U ||
                !ReadOptionalUint(bv, "byteOffset", 0U, byte_offset) ||
                !ReadRequiredUint(bv, "byteLength", byte_length) || byte_length == 0U ||
                !ReadOptionalUint(bv, "byteStride", 0U, byte_stride))
            {
                return false;
            }
            std::uint64_t end = 0U;
            if (!CheckedAdd(byte_offset, byte_length, end) || end > declared_buffer_bytes)
                return false;
            out_view.offset = byte_offset;
            out_view.length = byte_length;
            out_view.stride = byte_stride;
            out_view.has_stride = FindObjectField(bv, "byteStride") != nullptr;
            out_view.has_target = FindObjectField(bv, "target") != nullptr;
            return true;
        };

        struct ResolvedAccessor final
        {
            std::uint64_t data_offset = 0U;
            std::uint64_t count = 0U;
            std::uint64_t component_type = 0U;
            std::string_view type;
        };
        auto resolve_accessor = [&](const std::uint64_t acc_idx, const std::string_view want_type,
                                    const std::uint64_t want_component,
                                    const std::uint64_t elem_bytes,
                                    const bool allow_byte_stride,
                                    ResolvedAccessor& out_acc) -> bool {
            if (acc_idx >= accessors->array_value.size())
                return false;
            const JsonValue& acc = accessors->array_value[static_cast<std::size_t>(acc_idx)];
            std::uint64_t bv_idx = 0U;
            std::uint64_t acc_offset = 0U;
            std::uint64_t comp_type = 0U;
            std::uint64_t count = 0U;
            std::string_view type_name;
            if (!ReadRequiredUint(acc, "bufferView", bv_idx) ||
                !ReadOptionalUint(acc, "byteOffset", 0U, acc_offset) ||
                !ReadRequiredUint(acc, "componentType", comp_type) ||
                !ReadRequiredUint(acc, "count", count) ||
                !ReadRequiredString(acc, "type", type_name))
            {
                return false;
            }
            if (comp_type != want_component || type_name != want_type || count == 0U)
                return false;
            ResolvedView view{};
            if (!resolve_view(bv_idx, view))
                return false;
            if (view.has_stride && (!allow_byte_stride || view.stride != elem_bytes))
                return false;
            std::uint64_t needed_bytes = 0U;
            std::uint64_t acc_end_in_view = 0U;
            std::uint64_t abs_offset = 0U;
            if (!CheckedMul(count, elem_bytes, needed_bytes) ||
                !CheckedAdd(acc_offset, needed_bytes, acc_end_in_view) ||
                acc_end_in_view > view.length ||
                !CheckedAdd(view.offset, acc_offset, abs_offset) || (abs_offset % 4U) != 0U)
            {
                return false;
            }
            out_acc.data_offset = abs_offset;
            out_acc.count = count;
            out_acc.component_type = comp_type;
            out_acc.type = type_name;
            return true;
        };

        const JsonValue* const primitives = FindObjectField(meshes->array_value[0], "primitives");
        if (primitives == nullptr || primitives->kind != JsonValue::Kind::Array ||
            primitives->array_value.empty())
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "textured glb mesh missing primitives"));
        }
        const JsonValue& prim = primitives->array_value[0];
        std::uint64_t mode = 4U;
        if (!ReadOptionalUint(prim, "mode", 4U, mode) || mode != 4U)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "textured glb primitive mode must be TRIANGLES (4)"));
        }
        const JsonValue* const attributes = FindObjectField(prim, "attributes");
        std::uint64_t pos_acc_idx = 0U;
        std::uint64_t uv_acc_idx = 0U;
        std::uint64_t idx_acc_idx = 0U;
        if (attributes == nullptr || !ReadRequiredUint(*attributes, "POSITION", pos_acc_idx) ||
            !ReadRequiredUint(*attributes, "TEXCOORD_0", uv_acc_idx) ||
            !ReadRequiredUint(prim, "indices", idx_acc_idx))
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "textured glb primitive must declare POSITION, TEXCOORD_0, and indices"));
        }

        ResolvedAccessor pos_acc{};
        ResolvedAccessor uv_acc{};
        ResolvedAccessor idx_acc{};
        if (!resolve_accessor(pos_acc_idx, "VEC3", kGltfComponentFloat, 12U, true, pos_acc) ||
            !resolve_accessor(uv_acc_idx, "VEC2", kGltfComponentFloat, 8U, true, uv_acc) ||
            !resolve_accessor(idx_acc_idx, "SCALAR", kGltfComponentUnsignedInt, 4U, false, idx_acc))
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "textured glb POSITION, TEXCOORD_0, or indices accessor is invalid"));
        }

        if (pos_acc.count != uv_acc.count || (idx_acc.count % 3U) != 0U)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                "textured glb vertex/UV count mismatch or incomplete triangle indices"));
        }
        if (pos_acc.count > limits.maximum_vertices ||
            (idx_acc.count / 3U) > limits.maximum_triangles)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                "textured glb geometry exceeds exporter vertex or triangle budget"));
        }

        // Verify all POSITION floats are finite.
        for (std::uint64_t i = 0U; i < pos_acc.count * 3U; ++i)
        {
            const float value =
                ReadF32Le(bin_span, static_cast<std::size_t>(pos_acc.data_offset + i * 4U));
            if (!std::isfinite(value))
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue,
                    "textured glb BIN contains a non-finite POSITION value"));
            }
        }
        // Verify all TEXCOORD_0 floats are finite.
        for (std::uint64_t i = 0U; i < uv_acc.count * 2U; ++i)
        {
            const float value =
                ReadF32Le(bin_span, static_cast<std::size_t>(uv_acc.data_offset + i * 4U));
            if (!std::isfinite(value))
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue,
                    "textured glb BIN contains a non-finite TEXCOORD_0 value"));
            }
        }
        // Verify all INDICES are in range.
        for (std::uint64_t i = 0U; i < idx_acc.count; ++i)
        {
            const std::uint32_t vertex_index =
                ReadLe32(bin_span, static_cast<std::size_t>(idx_acc.data_offset + i * 4U));
            if (static_cast<std::uint64_t>(vertex_index) >= pos_acc.count)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                    "textured glb BIN contains an out-of-range vertex index"));
            }
        }

        TexturedGlbContainerSummary summary{};
        summary.container = *base;
        summary.vertex_count = static_cast<std::uint32_t>(pos_acc.count);
        summary.index_count = static_cast<std::uint32_t>(idx_acc.count);
        summary.has_texcoord_0 = true;

        const JsonValue* const mat_field = FindObjectField(prim, "material");
        const JsonValue* const images = FindObjectField(root, "images");
        const JsonValue* const materials = FindObjectField(root, "materials");
        const JsonValue* const textures = FindObjectField(root, "textures");
        const JsonValue* const samplers = FindObjectField(root, "samplers");
        if ((images != nullptr && images->kind != JsonValue::Kind::Array) ||
            (materials != nullptr && materials->kind != JsonValue::Kind::Array) ||
            (textures != nullptr && textures->kind != JsonValue::Kind::Array) ||
            (samplers != nullptr && samplers->kind != JsonValue::Kind::Array))
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "textured glb images, materials, textures, and samplers must be JSON arrays"));
        }

        if (textures != nullptr)
        {
            for (const JsonValue& tex_entry : textures->array_value)
            {
                if (tex_entry.kind != JsonValue::Kind::Object)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "textured glb texture entry must be a JSON object"));
                }
                const JsonValue* const sampler_field = FindObjectField(tex_entry, "sampler");
                if (sampler_field != nullptr)
                {
                    std::uint64_t sampler_idx = 0U;
                    if (!ReadRequiredUint(tex_entry, "sampler", sampler_idx) ||
                        samplers == nullptr || sampler_idx >= samplers->array_value.size())
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::MalformedContainer,
                            "textured glb texture sampler index is out of bounds"));
                    }
                }
            }
        }

        const bool expects_embedded_png =
            mat_field != nullptr ||
            (images != nullptr && !images->array_value.empty());
        if (expects_embedded_png)
        {
            std::uint64_t mat_idx = 0U;
            if (!ReadRequiredUint(prim, "material", mat_idx) || materials == nullptr ||
                mat_idx >= materials->array_value.size() || textures == nullptr ||
                images == nullptr)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "textured glb material/texture/image tables are invalid"));
            }

            const JsonValue* const pbr = FindObjectField(
                materials->array_value[static_cast<std::size_t>(mat_idx)], "pbrMetallicRoughness");
            const JsonValue* const base_tex =
                pbr != nullptr ? FindObjectField(*pbr, "baseColorTexture") : nullptr;
            std::uint64_t tex_idx = 0U;
            if (base_tex == nullptr || !ReadRequiredUint(*base_tex, "index", tex_idx) ||
                tex_idx >= textures->array_value.size())
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "textured glb baseColorTexture reference is invalid"));
            }

            std::uint64_t img_idx = 0U;
            if (!ReadRequiredUint(
                    textures->array_value[static_cast<std::size_t>(tex_idx)], "source", img_idx) ||
                img_idx >= images->array_value.size())
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "textured glb texture source image index is invalid"));
            }

            const JsonValue& img = images->array_value[static_cast<std::size_t>(img_idx)];
            std::string_view mime_type;
            std::uint64_t img_bv_idx = 0U;
            if (!ReadRequiredString(img, "mimeType", mime_type) || mime_type != "image/png" ||
                !ReadRequiredUint(img, "bufferView", img_bv_idx))
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "textured glb embedded image must declare mimeType image/png and bufferView"));
            }

            ResolvedView img_view{};
            if (!resolve_view(img_bv_idx, img_view) || img_view.has_target)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "textured glb image bufferView is invalid"));
            }

            using ImageSlice = std::pair<std::uint64_t, std::uint64_t>;
            std::vector<ImageSlice> validated_slices;
            validated_slices.reserve(images->array_value.size());
            std::uint64_t cumulative_image_bytes = 0U;

            const ImageSlice primary_slice{img_view.offset, img_view.length};
            if (!CheckedAdd(cumulative_image_bytes, primary_slice.second, cumulative_image_bytes) ||
                cumulative_image_bytes > limits.maximum_output_bytes)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                    "textured glb unique embedded image bytes exceed validator budget"));
            }
            const std::span<const std::byte> png_slice = bin_span.subspan(
                static_cast<std::size_t>(img_view.offset),
                static_cast<std::size_t>(img_view.length));
            const auto png_summary = ValidatePngContainer(png_slice, limits);
            if (!png_summary)
                return std::unexpected(png_summary.error());
            validated_slices.push_back(primary_slice);

            // Validate any additional image entries in the container so no unverified
            // payload or unsupported mimeType can be smuggled alongside images[img_idx].
            // Deduplicate (offset, length) slices and enforce a cumulative unique-slice
            // byte ceiling so aliased or overlapping images[] entries cannot amplify work.
            for (std::size_t extra_idx = 0U; extra_idx < images->array_value.size(); ++extra_idx)
            {
                if (extra_idx == img_idx)
                    continue;
                const JsonValue& extra_img = images->array_value[extra_idx];
                std::string_view extra_mime;
                std::uint64_t extra_bv_idx = 0U;
                ResolvedView extra_view{};
                if (!ReadRequiredString(extra_img, "mimeType", extra_mime) ||
                    extra_mime != "image/png" ||
                    !ReadRequiredUint(extra_img, "bufferView", extra_bv_idx) ||
                    !resolve_view(extra_bv_idx, extra_view) || extra_view.has_target)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "textured glb secondary image entry is invalid"));
                }
                const ImageSlice extra_slice{extra_view.offset, extra_view.length};
                const auto it = std::lower_bound(
                    validated_slices.begin(), validated_slices.end(), extra_slice);
                if (it != validated_slices.end() && *it == extra_slice)
                    continue;
                if (!CheckedAdd(
                        cumulative_image_bytes, extra_slice.second, cumulative_image_bytes) ||
                    cumulative_image_bytes > limits.maximum_output_bytes)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                        "textured glb unique embedded image bytes exceed validator budget"));
                }
                const auto extra_png = ValidatePngContainer(
                    bin_span.subspan(
                        static_cast<std::size_t>(extra_view.offset),
                        static_cast<std::size_t>(extra_view.length)),
                    limits);
                if (!extra_png)
                    return std::unexpected(extra_png.error());
                validated_slices.insert(it, extra_slice);
            }

            summary.has_embedded_png = true;
            summary.embedded_png = *png_summary;
        }

        return summary;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::AllocationFailed,
            "textured glb validator allocation failed"));
    }
    catch (...)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
            "textured glb validator unexpected failure"));
    }
}

InterchangeResult<SpatialMeshIR> ImportSpatialMeshFromGlb(
    const std::span<const std::byte> glb_bytes,
    const GlbImportLimits& requested_limits) noexcept
{
    auto model = ImportGlbModelInternal(
        glb_bytes, requested_limits, /*decode_materials_and_textures=*/false);
    if (!model)
        return std::unexpected(std::move(model.error()));
    return std::move(model->spatial_mesh);
}

InterchangeResult<ImportedTexturedGlbModel> ImportTexturedModelFromGlb(
    const std::span<const std::byte> glb_bytes,
    const GlbImportLimits& requested_limits) noexcept
{
    return ImportGlbModelInternal(
        glb_bytes, requested_limits, /*decode_materials_and_textures=*/true);
}

InterchangeResult<std::vector<std::byte>> ExportSkinnedModelToGlb(
    const SkinnedModelGlbInput& input, const ExportLimits& requested_limits) noexcept
{
    const ExportLimits limits = TightenLimits(requested_limits);
    const RenderMeshIR& mesh = input.model.mesh;
    if (mesh.positions.empty() || mesh.triangle_indices.empty())
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::EmptyInput,
            "skinned glb export requires vertices and triangles"));
    }
    if ((mesh.triangle_indices.size() % 3U) != 0U)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
            "skinned glb triangle index count must be a multiple of three"));
    }
    const std::uint64_t vertex_count = mesh.positions.size();
    const std::uint64_t triangle_count = mesh.triangle_indices.size() / 3U;
    if (vertex_count > limits.maximum_vertices || triangle_count > limits.maximum_triangles)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
            "skinned glb mesh exceeds exporter vertex or triangle budget"));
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
    for (const Float3IR& v : mesh.positions)
    {
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue,
                "skinned glb mesh contains non-finite vertex coordinate"));
        }
        const float cx = CanonicalizeZero(v.x);
        const float cy = CanonicalizeZero(v.y);
        const float cz = CanonicalizeZero(v.z);
        min_bound.x = std::min(min_bound.x, cx);
        min_bound.y = std::min(min_bound.y, cy);
        min_bound.z = std::min(min_bound.z, cz);
        max_bound.x = std::max(max_bound.x, cx);
        max_bound.y = std::max(max_bound.y, cy);
        max_bound.z = std::max(max_bound.z, cz);
    }
    for (const std::uint32_t idx : mesh.triangle_indices)
    {
        if (static_cast<std::uint64_t>(idx) >= vertex_count)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                "skinned glb triangle index is out of vertex range"));
        }
    }

    const bool has_skeleton = input.model.skeleton.has_value();
    const bool has_skin_influences = input.model.skin_influences.has_value();
    if ((has_skin_influences || !input.animations.empty()) && !has_skeleton)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
            "skinned glb export requires a skeleton when skin influences or animations are present"));
    }

    try
    {
        std::vector<Matrix4x4IR> inv_bind_matrices;
        std::vector<std::vector<std::uint32_t>> joint_children;
        std::vector<std::uint32_t> root_joints;
        std::uint32_t joint_count = 0U;

        if (has_skeleton)
        {
            const SkeletonIR& skel = *input.model.skeleton;
            if (skel.joints.empty())
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                    "skinned glb skeleton must contain at least one joint"));
            }
            if (skel.joints.size() > kGlbSkinnedHardMaxJoints)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                    "skinned glb skeleton joint count exceeds budget"));
            }
            joint_count = static_cast<std::uint32_t>(skel.joints.size());
            joint_children.resize(joint_count);
            std::vector<Matrix4x4IR> global_bind(joint_count);
            inv_bind_matrices.resize(joint_count);

            for (std::uint32_t j = 0U; j < joint_count; ++j)
            {
                const JointIR& joint = skel.joints[j];
                if (!IsPrintableAsciiName(joint.name))
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                        "skinned glb joint name must be non-empty printable ASCII"));
                }
                for (const float elem : joint.local_bind_transform.row_major)
                {
                    if (!std::isfinite(elem))
                    {
                        return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue,
                            "skinned glb joint local bind transform contains non-finite value"));
                    }
                }
                if (joint.parent_index.has_value())
                {
                    if (*joint.parent_index >= j)
                    {
                        return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                            "skinned glb joint parent_index must precede joint index"));
                    }
                    joint_children[*joint.parent_index].push_back(j);
                    global_bind[j] = MultiplyRowMajor(
                        global_bind[*joint.parent_index], joint.local_bind_transform);
                }
                else
                {
                    root_joints.push_back(j);
                    global_bind[j] = joint.local_bind_transform;
                }
                if (!InvertRowMajor4x4(global_bind[j], inv_bind_matrices[j]))
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                        "skinned glb joint global bind transform is singular"));
                }
            }
        }

        if (has_skin_influences)
        {
            const auto& influences = *input.model.skin_influences;
            if (influences.size() != vertex_count)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                    "skinned glb skin influence count must match vertex count"));
            }
            for (const SkinInfluenceIR& inf : influences)
            {
                if (inf.used_influences > kMaximumSkinInfluencesPerVertex)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                        "skinned glb vertex used_influences exceeds maximum"));
                }
                for (std::size_t k = 0U; k < inf.used_influences; ++k)
                {
                    if (inf.joint_indices[k] >= joint_count)
                    {
                        return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                            "skinned glb skin influence joint index is out of range"));
                    }
                    if (!std::isfinite(inf.weights[k]))
                    {
                        return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue,
                            "skinned glb skin influence weight is non-finite"));
                    }
                    if (inf.weights[k] < 0.0F)
                    {
                        return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                            "skinned glb skin influence weight must be non-negative"));
                    }
                }
            }
        }

        if (input.animations.size() > kGlbSkinnedHardMaxAnimations)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                "skinned glb animation clip count exceeds budget"));
        }
        for (const CookedAnimationClipIR& clip : input.animations)
        {
            if (!IsPrintableAsciiName(clip.clip_name))
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                    "skinned glb animation clip name must be non-empty printable ASCII"));
            }
            if (!std::isfinite(clip.duration_seconds))
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue,
                    "skinned glb animation duration is non-finite"));
            }
            if (clip.duration_seconds < 0.0F || clip.duration_seconds > 3600.0F ||
                clip.joint_count != joint_count || clip.tracks.size() > joint_count)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                    "skinned glb animation header fields are invalid"));
            }
            std::vector<bool> seen_joints(joint_count, false);
            for (const CookedAnimationTrackIR& track : clip.tracks)
            {
                if (track.joint_index >= joint_count || seen_joints[track.joint_index] ||
                    track.keyframes.empty())
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                        "skinned glb animation track joint index is invalid or duplicate"));
                }
                seen_joints[track.joint_index] = true;
                if (track.keyframes.size() > kGlbSkinnedHardMaxKeyframesPerTrack)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                        "skinned glb animation track keyframe count exceeds budget"));
                }
                float prev_time = -1.0F;
                for (const CookedAnimationKeyframeIR& kf : track.keyframes)
                {
                    if (!std::isfinite(kf.time_seconds))
                    {
                        return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue,
                            "skinned glb keyframe timestamp is non-finite"));
                    }
                    if (kf.time_seconds < 0.0F || kf.time_seconds > clip.duration_seconds ||
                        kf.time_seconds < prev_time)
                    {
                        return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                            "skinned glb keyframe timestamp is out of order or range"));
                    }
                    prev_time = kf.time_seconds;
                    for (const float v : kf.translation)
                    {
                        if (!std::isfinite(v))
                        {
                            return std::unexpected(MakeError(
                                InterchangeExportErrorCode::NonFiniteValue,
                                "skinned glb keyframe translation is non-finite"));
                        }
                    }
                    for (const float v : kf.rotation_xyzw)
                    {
                        if (!std::isfinite(v))
                        {
                            return std::unexpected(MakeError(
                                InterchangeExportErrorCode::NonFiniteValue,
                                "skinned glb keyframe rotation is non-finite"));
                        }
                    }
                    if (!ValidateQuaternionNormalized(kf.rotation_xyzw))
                    {
                        return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                            "skinned glb keyframe rotation quaternion is not normalized"));
                    }
                    for (const float v : kf.scale)
                    {
                        if (!std::isfinite(v))
                        {
                            return std::unexpected(MakeError(
                                InterchangeExportErrorCode::NonFiniteValue,
                                "skinned glb keyframe scale is non-finite"));
                        }
                    }
                }
            }
        }

        struct ExportView final
        {
            std::uint64_t byte_offset = 0U;
            std::uint64_t byte_length = 0U;
            std::optional<std::uint32_t> target;
        };
        struct ExportAccessor final
        {
            std::uint32_t buffer_view = 0U;
            std::uint32_t component_type = 0U;
            std::uint64_t count = 0U;
            std::string_view type;
            std::vector<float> min_vals;
            std::vector<float> max_vals;
        };

        std::vector<std::byte> bin_data;
        std::vector<ExportView> views;
        std::vector<ExportAccessor> accessors;

        auto begin_view = [&](const std::optional<std::uint32_t> target) -> std::uint32_t {
            while ((bin_data.size() % 4U) != 0U)
                bin_data.push_back(std::byte{0x00});
            const std::uint32_t idx = static_cast<std::uint32_t>(views.size());
            views.push_back(ExportView{
                .byte_offset = bin_data.size(),
                .byte_length = 0U,
                .target = target,
            });
            return idx;
        };
        auto end_view = [&](const std::uint32_t view_idx) {
            views[view_idx].byte_length = bin_data.size() - views[view_idx].byte_offset;
        };
        auto add_accessor = [&](const std::uint32_t view_idx, const std::uint32_t comp_type,
                                const std::uint64_t count, const std::string_view type,
                                std::vector<float> min_v = {},
                                std::vector<float> max_v = {}) -> std::uint32_t {
            const std::uint32_t idx = static_cast<std::uint32_t>(accessors.size());
            accessors.push_back(ExportAccessor{
                .buffer_view = view_idx,
                .component_type = comp_type,
                .count = count,
                .type = type,
                .min_vals = std::move(min_v),
                .max_vals = std::move(max_v),
            });
            return idx;
        };

        // 1. POSITION
        const std::uint32_t pos_view = begin_view(kGltfTargetArrayBuffer);
        for (const Float3IR& v : mesh.positions)
        {
            AppendF32Le(bin_data, CanonicalizeZero(v.x));
            AppendF32Le(bin_data, CanonicalizeZero(v.y));
            AppendF32Le(bin_data, CanonicalizeZero(v.z));
        }
        end_view(pos_view);
        const std::uint32_t pos_acc = add_accessor(pos_view, kGltfComponentFloat, vertex_count,
            "VEC3", {min_bound.x, min_bound.y, min_bound.z},
            {max_bound.x, max_bound.y, max_bound.z});

        // 2. INDICES
        const std::uint32_t idx_view = begin_view(kGltfTargetElementArrayBuffer);
        for (const std::uint32_t idx : mesh.triangle_indices)
            AppendLe32(bin_data, idx);
        end_view(idx_view);
        const std::uint32_t idx_acc = add_accessor(idx_view, kGltfComponentUnsignedInt,
            mesh.triangle_indices.size(), "SCALAR");

        // 3. Optional JOINTS_0 & WEIGHTS_0
        std::optional<std::uint32_t> joints_acc;
        std::optional<std::uint32_t> weights_acc;
        if (has_skin_influences)
        {
            const std::uint32_t j_view = begin_view(kGltfTargetArrayBuffer);
            for (const SkinInfluenceIR& inf : *input.model.skin_influences)
            {
                for (std::size_t k = 0U; k < kMaximumSkinInfluencesPerVertex; ++k)
                {
                    const std::uint16_t jidx = (k < inf.used_influences)
                                                   ? static_cast<std::uint16_t>(inf.joint_indices[k])
                                                   : static_cast<std::uint16_t>(0U);
                    AppendLe16(bin_data, jidx);
                }
            }
            end_view(j_view);
            joints_acc = add_accessor(j_view, kGltfComponentUnsignedShort, vertex_count, "VEC4");

            const std::uint32_t w_view = begin_view(kGltfTargetArrayBuffer);
            for (const SkinInfluenceIR& inf : *input.model.skin_influences)
            {
                for (std::size_t k = 0U; k < kMaximumSkinInfluencesPerVertex; ++k)
                {
                    const float w = (k < inf.used_influences) ? CanonicalizeZero(inf.weights[k])
                                                              : 0.0F;
                    AppendF32Le(bin_data, w);
                }
            }
            end_view(w_view);
            weights_acc = add_accessor(w_view, kGltfComponentFloat, vertex_count, "VEC4");
        }

        // 4. Optional inverseBindMatrices
        std::optional<std::uint32_t> ibm_acc;
        if (has_skeleton)
        {
            const std::uint32_t ibm_view = begin_view(std::nullopt);
            for (const Matrix4x4IR& inv_m : inv_bind_matrices)
            {
                const auto col = RowMajorToGltfColumnMajor(inv_m);
                for (const float f : col)
                    AppendF32Le(bin_data, f);
            }
            end_view(ibm_view);
            ibm_acc = add_accessor(ibm_view, kGltfComponentFloat, joint_count, "MAT4");
        }

        // 5. Optional animation samplers/channels accessors
        struct ExportTrackAccessors final
        {
            std::uint32_t joint_node = 0U;
            std::uint32_t time_acc = 0U;
            std::uint32_t t_acc = 0U;
            std::uint32_t r_acc = 0U;
            std::uint32_t s_acc = 0U;
        };
        std::vector<std::vector<ExportTrackAccessors>> clip_track_accessors;
        clip_track_accessors.reserve(input.animations.size());
        for (const CookedAnimationClipIR& clip : input.animations)
        {
            std::vector<ExportTrackAccessors> tracks_out;
            tracks_out.reserve(clip.tracks.size());
            for (const CookedAnimationTrackIR& track : clip.tracks)
            {
                const std::uint64_t kf_count = track.keyframes.size();
                const float min_t = CanonicalizeZero(track.keyframes.front().time_seconds);
                const float max_t = CanonicalizeZero(track.keyframes.back().time_seconds);

                const std::uint32_t time_view = begin_view(std::nullopt);
                for (const CookedAnimationKeyframeIR& kf : track.keyframes)
                    AppendF32Le(bin_data, CanonicalizeZero(kf.time_seconds));
                end_view(time_view);
                const std::uint32_t time_acc = add_accessor(
                    time_view, kGltfComponentFloat, kf_count, "SCALAR", {min_t}, {max_t});

                const std::uint32_t t_view = begin_view(std::nullopt);
                for (const CookedAnimationKeyframeIR& kf : track.keyframes)
                {
                    AppendF32Le(bin_data, CanonicalizeZero(kf.translation[0]));
                    AppendF32Le(bin_data, CanonicalizeZero(kf.translation[1]));
                    AppendF32Le(bin_data, CanonicalizeZero(kf.translation[2]));
                }
                end_view(t_view);
                const std::uint32_t t_acc =
                    add_accessor(t_view, kGltfComponentFloat, kf_count, "VEC3");

                const std::uint32_t r_view = begin_view(std::nullopt);
                for (const CookedAnimationKeyframeIR& kf : track.keyframes)
                {
                    AppendF32Le(bin_data, CanonicalizeZero(kf.rotation_xyzw[0]));
                    AppendF32Le(bin_data, CanonicalizeZero(kf.rotation_xyzw[1]));
                    AppendF32Le(bin_data, CanonicalizeZero(kf.rotation_xyzw[2]));
                    AppendF32Le(bin_data, CanonicalizeZero(kf.rotation_xyzw[3]));
                }
                end_view(r_view);
                const std::uint32_t r_acc =
                    add_accessor(r_view, kGltfComponentFloat, kf_count, "VEC4");

                const std::uint32_t s_view = begin_view(std::nullopt);
                for (const CookedAnimationKeyframeIR& kf : track.keyframes)
                {
                    AppendF32Le(bin_data, CanonicalizeZero(kf.scale[0]));
                    AppendF32Le(bin_data, CanonicalizeZero(kf.scale[1]));
                    AppendF32Le(bin_data, CanonicalizeZero(kf.scale[2]));
                }
                end_view(s_view);
                const std::uint32_t s_acc =
                    add_accessor(s_view, kGltfComponentFloat, kf_count, "VEC3");

                tracks_out.push_back(ExportTrackAccessors{
                    .joint_node = 1U + track.joint_index,
                    .time_acc = time_acc,
                    .t_acc = t_acc,
                    .r_acc = r_acc,
                    .s_acc = s_acc,
                });
            }
            clip_track_accessors.push_back(std::move(tracks_out));
        }

        const std::uint64_t bin_unpadded_bytes = bin_data.size();
        const std::uint64_t bin_padded_bytes = (bin_unpadded_bytes + 3U) & ~std::uint64_t{3U};
        if (bin_padded_bytes > std::numeric_limits<std::uint32_t>::max())
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::Overflow,
                "skinned glb BIN chunk exceeds 32-bit length"));
        }

        std::string json;
        json.reserve(2048U);
        json += "{\"asset\":{\"version\":\"2.0\",\"generator\":\"OpenOmega-SDK7\"},";
        json += "\"scene\":0,\"scenes\":[{\"nodes\":[0";
        for (const std::uint32_t rj : root_joints)
        {
            json += ",";
            json += std::to_string(1U + rj);
        }
        json += "]}],\"nodes\":[{\"mesh\":0";
        if (has_skeleton)
            json += ",\"skin\":0";
        json += "}";
        if (has_skeleton)
        {
            const SkeletonIR& skel = *input.model.skeleton;
            for (std::uint32_t j = 0U; j < joint_count; ++j)
            {
                json += ",{\"name\":";
                AppendJsonEscapedString(json, skel.joints[j].name);
                if (!joint_children[j].empty())
                {
                    json += ",\"children\":[";
                    for (std::size_t ci = 0U; ci < joint_children[j].size(); ++ci)
                    {
                        if (ci > 0U)
                            json += ",";
                        json += std::to_string(1U + joint_children[j][ci]);
                    }
                    json += "]";
                }
                json += ",\"matrix\":[";
                const auto col = RowMajorToGltfColumnMajor(skel.joints[j].local_bind_transform);
                for (std::size_t mi = 0U; mi < 16U; ++mi)
                {
                    if (mi > 0U)
                        json += ",";
                    if (!FormatJsonFloat(json, col[mi]))
                    {
                        return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue,
                            "skinned glb joint matrix formatting failed"));
                    }
                }
                json += "]}";
            }
        }
        json += "],\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":";
        json += std::to_string(pos_acc);
        if (joints_acc.has_value() && weights_acc.has_value())
        {
            json += ",\"JOINTS_0\":";
            json += std::to_string(*joints_acc);
            json += ",\"WEIGHTS_0\":";
            json += std::to_string(*weights_acc);
        }
        json += "},\"indices\":";
        json += std::to_string(idx_acc);
        json += ",\"mode\":4}]}]";

        if (has_skeleton)
        {
            json += ",\"skins\":[{\"inverseBindMatrices\":";
            json += std::to_string(*ibm_acc);
            json += ",\"joints\":[";
            for (std::uint32_t j = 0U; j < joint_count; ++j)
            {
                if (j > 0U)
                    json += ",";
                json += std::to_string(1U + j);
            }
            json += "]}]";
        }

        if (!input.animations.empty())
        {
            json += ",\"animations\":[";
            for (std::size_t ci = 0U; ci < input.animations.size(); ++ci)
            {
                if (ci > 0U)
                    json += ",";
                const CookedAnimationClipIR& clip = input.animations[ci];
                const auto& tlist = clip_track_accessors[ci];
                json += "{\"name\":";
                AppendJsonEscapedString(json, clip.clip_name);
                json += ",\"samplers\":[";
                for (std::size_t ti = 0U; ti < tlist.size(); ++ti)
                {
                    if (ti > 0U)
                        json += ",";
                    json += "{\"input\":";
                    json += std::to_string(tlist[ti].time_acc);
                    json += ",\"interpolation\":\"LINEAR\",\"output\":";
                    json += std::to_string(tlist[ti].t_acc);
                    json += "},{\"input\":";
                    json += std::to_string(tlist[ti].time_acc);
                    json += ",\"interpolation\":\"LINEAR\",\"output\":";
                    json += std::to_string(tlist[ti].r_acc);
                    json += "},{\"input\":";
                    json += std::to_string(tlist[ti].time_acc);
                    json += ",\"interpolation\":\"LINEAR\",\"output\":";
                    json += std::to_string(tlist[ti].s_acc);
                    json += "}";
                }
                json += "],\"channels\":[";
                for (std::size_t ti = 0U; ti < tlist.size(); ++ti)
                {
                    if (ti > 0U)
                        json += ",";
                    const std::size_t base_sampler = ti * 3U;
                    json += "{\"sampler\":";
                    json += std::to_string(base_sampler + 0U);
                    json += ",\"target\":{\"node\":";
                    json += std::to_string(tlist[ti].joint_node);
                    json += ",\"path\":\"translation\"}},{\"sampler\":";
                    json += std::to_string(base_sampler + 1U);
                    json += ",\"target\":{\"node\":";
                    json += std::to_string(tlist[ti].joint_node);
                    json += ",\"path\":\"rotation\"}},{\"sampler\":";
                    json += std::to_string(base_sampler + 2U);
                    json += ",\"target\":{\"node\":";
                    json += std::to_string(tlist[ti].joint_node);
                    json += ",\"path\":\"scale\"}}";
                }
                json += "],\"extras\":{\"duration_seconds\":";
                if (!FormatJsonFloat(json, clip.duration_seconds))
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue,
                        "skinned glb animation duration formatting failed"));
                }
                json += ",\"looping\":";
                json += clip.looping ? "true" : "false";
                json += "}}";
            }
            json += "]";
        }

        json += ",\"buffers\":[{\"byteLength\":";
        json += std::to_string(bin_unpadded_bytes);
        json += "}],\"bufferViews\":[";
        for (std::size_t vi = 0U; vi < views.size(); ++vi)
        {
            if (vi > 0U)
                json += ",";
            json += "{\"buffer\":0,\"byteOffset\":";
            json += std::to_string(views[vi].byte_offset);
            json += ",\"byteLength\":";
            json += std::to_string(views[vi].byte_length);
            if (views[vi].target.has_value())
            {
                json += ",\"target\":";
                json += std::to_string(*views[vi].target);
            }
            json += "}";
        }
        json += "],\"accessors\":[";
        for (std::size_t ai = 0U; ai < accessors.size(); ++ai)
        {
            if (ai > 0U)
                json += ",";
            const ExportAccessor& acc = accessors[ai];
            json += "{\"bufferView\":";
            json += std::to_string(acc.buffer_view);
            json += ",\"componentType\":";
            json += std::to_string(acc.component_type);
            json += ",\"count\":";
            json += std::to_string(acc.count);
            json += ",\"type\":\"";
            json += acc.type;
            json += "\"";
            if (!acc.min_vals.empty())
            {
                json += ",\"min\":[";
                for (std::size_t i = 0U; i < acc.min_vals.size(); ++i)
                {
                    if (i > 0U)
                        json += ",";
                    if (!FormatJsonFloat(json, acc.min_vals[i]))
                    {
                        return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue,
                            "skinned glb accessor min formatting failed"));
                    }
                }
                json += "]";
            }
            if (!acc.max_vals.empty())
            {
                json += ",\"max\":[";
                for (std::size_t i = 0U; i < acc.max_vals.size(); ++i)
                {
                    if (i > 0U)
                        json += ",";
                    if (!FormatJsonFloat(json, acc.max_vals[i]))
                    {
                        return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue,
                            "skinned glb accessor max formatting failed"));
                    }
                }
                json += "]";
            }
            json += "}";
        }
        json += "]}";

        const std::uint64_t json_padded_bytes = (json.size() + 3U) & ~std::uint64_t{3U};
        std::uint64_t total_bytes = 0U;
        if (!CheckedAdd(12U + 8U, json_padded_bytes, total_bytes) ||
            !CheckedAdd(total_bytes, 8U, total_bytes) ||
            !CheckedAdd(total_bytes, bin_padded_bytes, total_bytes) ||
            total_bytes > std::numeric_limits<std::uint32_t>::max())
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::Overflow,
                "skinned glb total byte length overflows"));
        }
        if (total_bytes > limits.maximum_output_bytes)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                "skinned glb output exceeds exporter byte budget"));
        }

        std::vector<std::byte> out;
        out.reserve(static_cast<std::size_t>(total_bytes));
        AppendLe32(out, kGlbMagic);
        AppendLe32(out, kGlbVersion);
        AppendLe32(out, static_cast<std::uint32_t>(total_bytes));

        AppendLe32(out, static_cast<std::uint32_t>(json_padded_bytes));
        AppendLe32(out, kGlbChunkJson);
        AppendAscii(out, json);
        while (out.size() < 20U + static_cast<std::size_t>(json_padded_bytes))
            out.push_back(std::byte{0x20});

        AppendLe32(out, static_cast<std::uint32_t>(bin_padded_bytes));
        AppendLe32(out, kGlbChunkBin);
        out.insert(out.end(), bin_data.begin(), bin_data.end());
        while ((out.size() % 4U) != 0U)
            out.push_back(std::byte{0x00});

        return out;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::AllocationFailed,
            "skinned glb exporter allocation failed"));
    }
    catch (const std::length_error&)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::Overflow,
            "skinned glb exporter length overflow"));
    }
    catch (...)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
            "skinned glb exporter unexpected failure"));
    }
}

InterchangeResult<ImportedSkinnedGlbModel> ImportSkinnedModelFromGlb(
    const std::span<const std::byte> glb_bytes,
    const GlbImportLimits& requested_limits) noexcept
{
    if (!std::isfinite(requested_limits.maximum_coordinate_abs))
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue,
            "skinned glb import maximum_coordinate_abs must be finite"));
    }
    if (requested_limits.maximum_glb_bytes == 0U || requested_limits.maximum_vertices == 0U ||
        requested_limits.maximum_triangles == 0U ||
        !(requested_limits.maximum_coordinate_abs > 0.0F) ||
        requested_limits.maximum_primitives == 0U ||
        requested_limits.maximum_image_dimension == 0U)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
            "skinned glb import limits must be positive"));
    }
    const GlbImportLimits limits{
        .maximum_glb_bytes = std::min(requested_limits.maximum_glb_bytes, kGlbImportHardMaxBytes),
        .maximum_vertices = std::min(requested_limits.maximum_vertices, kGlbImportHardMaxVertices),
        .maximum_triangles =
            std::min(requested_limits.maximum_triangles, kGlbImportHardMaxTriangles),
        .maximum_coordinate_abs =
            std::min(requested_limits.maximum_coordinate_abs, kGlbImportHardMaxCoordinateAbs),
        .maximum_primitives =
            std::min(requested_limits.maximum_primitives, kGlbImportHardMaxPrimitives),
        .maximum_image_dimension = std::min(
            requested_limits.maximum_image_dimension, kGlbImportHardMaxTextureDimension),
    };
    if (glb_bytes.empty())
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::EmptyInput,
            "skinned glb importer input is empty"));
    }
    if (glb_bytes.size() > limits.maximum_glb_bytes)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
            "skinned glb input exceeds importer byte budget"));
    }

    const auto base = ValidateGlbBinaryFraming(glb_bytes);
    if (!base)
        return std::unexpected(base.error());
    if (base->bin_chunk_bytes == 0U)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
            "skinned glb container requires a BIN chunk"));
    }

    const std::string_view json_text(
        reinterpret_cast<const char*>(glb_bytes.data() + 20U), base->json_chunk_bytes);
    const std::span<const std::byte> bin_span(
        glb_bytes.data() + 20U + static_cast<std::size_t>(base->json_chunk_bytes) + 8U,
        static_cast<std::size_t>(base->bin_chunk_bytes));

    try
    {
        JsonValue root;
        BoundedJsonParser parser(json_text);
        if (!parser.ParseRoot(root) || root.kind != JsonValue::Kind::Object)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "skinned glb JSON chunk is malformed"));
        }
        if (ContainsUriKey(root))
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "skinned glb JSON must not contain external URI keys"));
        }

        const JsonValue* const asset_obj = FindObjectField(root, "asset");
        std::string_view asset_version;
        if (asset_obj == nullptr || !ReadRequiredString(*asset_obj, "version", asset_version) ||
            asset_version != "2.0")
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "skinned glb asset.version must be 2.0"));
        }

        const JsonValue* const buffers = FindObjectField(root, "buffers");
        const JsonValue* const buffer_views = FindObjectField(root, "bufferViews");
        const JsonValue* const accessors = FindObjectField(root, "accessors");
        const JsonValue* const meshes = FindObjectField(root, "meshes");
        const JsonValue* const nodes = FindObjectField(root, "nodes");
        const JsonValue* const skins = FindObjectField(root, "skins");
        const JsonValue* const animations = FindObjectField(root, "animations");
        if (buffers == nullptr || buffers->kind != JsonValue::Kind::Array ||
            buffers->array_value.empty() || buffer_views == nullptr ||
            buffer_views->kind != JsonValue::Kind::Array || accessors == nullptr ||
            accessors->kind != JsonValue::Kind::Array || meshes == nullptr ||
            meshes->kind != JsonValue::Kind::Array || meshes->array_value.empty() ||
            (nodes != nullptr && nodes->kind != JsonValue::Kind::Array) ||
            (skins != nullptr && skins->kind != JsonValue::Kind::Array) ||
            (animations != nullptr && animations->kind != JsonValue::Kind::Array))
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "skinned glb JSON missing or invalid top-level glTF tables"));
        }

        std::uint64_t declared_buffer_bytes = 0U;
        if (!ReadRequiredUint(buffers->array_value[0], "byteLength", declared_buffer_bytes) ||
            declared_buffer_bytes == 0U || declared_buffer_bytes > bin_span.size())
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "skinned glb buffers[0].byteLength is invalid"));
        }

        struct ImportBufferView final
        {
            std::uint64_t offset = 0U;
            std::uint64_t length = 0U;
            std::uint64_t stride = 0U;
            bool has_stride = false;
        };
        auto resolve_view = [&](const std::uint64_t idx, ImportBufferView& out) -> bool {
            if (idx >= buffer_views->array_value.size())
                return false;
            const JsonValue& bv = buffer_views->array_value[static_cast<std::size_t>(idx)];
            if (bv.kind != JsonValue::Kind::Object)
                return false;
            std::uint64_t buf_idx = 0U;
            std::uint64_t byte_offset = 0U;
            std::uint64_t byte_length = 0U;
            if (!ReadOptionalUint(bv, "buffer", 0U, buf_idx) || buf_idx != 0U ||
                !ReadOptionalUint(bv, "byteOffset", 0U, byte_offset) ||
                !ReadRequiredUint(bv, "byteLength", byte_length) || byte_length == 0U)
            {
                return false;
            }
            std::uint64_t end_off = 0U;
            if (!CheckedAdd(byte_offset, byte_length, end_off) || end_off > declared_buffer_bytes)
                return false;
            out.offset = byte_offset;
            out.length = byte_length;
            out.stride = 0U;
            out.has_stride = false;
            if (FindObjectField(bv, "byteStride") != nullptr)
            {
                std::uint64_t stride = 0U;
                if (!ReadRequiredUint(bv, "byteStride", stride))
                    return false;
                out.stride = stride;
                out.has_stride = true;
            }
            return true;
        };

        struct ImportAccessor final
        {
            std::uint64_t data_offset = 0U;
            std::uint64_t stride = 0U;
            std::uint64_t count = 0U;
            std::uint64_t component_type = 0U;
        };
        auto resolve_accessor = [&](const std::uint64_t idx, const std::string_view want_type,
                                    const std::span<const std::uint32_t> allowed_comps,
                                    const bool allow_byte_stride,
                                    const std::uint64_t max_allowed_count)
            -> InterchangeResult<ImportAccessor> {
            if (idx >= accessors->array_value.size())
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "skinned glb accessor index is out of bounds"));
            }
            const JsonValue& acc = accessors->array_value[static_cast<std::size_t>(idx)];
            if (acc.kind != JsonValue::Kind::Object)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "skinned glb accessor must be a JSON object"));
            }
            if (FindObjectField(acc, "sparse") != nullptr)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "skinned glb sparse accessors are not supported"));
            }
            std::uint64_t bv_idx = 0U;
            std::uint64_t acc_offset = 0U;
            std::uint64_t comp_type = 0U;
            std::uint64_t count = 0U;
            std::string_view type_str;
            if (!ReadRequiredUint(acc, "bufferView", bv_idx) ||
                !ReadOptionalUint(acc, "byteOffset", 0U, acc_offset) ||
                !ReadRequiredUint(acc, "componentType", comp_type) ||
                !ReadRequiredUint(acc, "count", count) || count == 0U ||
                !ReadRequiredString(acc, "type", type_str) || type_str != want_type)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "skinned glb accessor header fields are invalid"));
            }
            bool comp_ok = false;
            for (const std::uint32_t allowed : allowed_comps)
            {
                if (comp_type == allowed)
                {
                    comp_ok = true;
                    break;
                }
            }
            if (!comp_ok)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "skinned glb accessor componentType is unsupported"));
            }
            if (count > max_allowed_count)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                    "skinned glb accessor count exceeds importer budget"));
            }

            std::uint64_t comp_bytes = 0U;
            if (comp_type == kGltfComponentUnsignedByte)
                comp_bytes = 1U;
            else if (comp_type == kGltfComponentUnsignedShort)
                comp_bytes = 2U;
            else
                comp_bytes = 4U;

            std::uint64_t num_comps = 1U;
            if (want_type == "VEC2")
                num_comps = 2U;
            else if (want_type == "VEC3")
                num_comps = 3U;
            else if (want_type == "VEC4")
                num_comps = 4U;
            else if (want_type == "MAT4")
                num_comps = 16U;

            const std::uint64_t elem_bytes = comp_bytes * num_comps;
            const std::uint64_t align_bytes = comp_bytes;

            ImportBufferView view{};
            if (!resolve_view(bv_idx, view))
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "skinned glb accessor bufferView is invalid"));
            }
            if (view.has_stride)
            {
                if (!allow_byte_stride || view.stride < elem_bytes || view.stride > 252U ||
                    (view.stride % 4U) != 0U)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "skinned glb bufferView byteStride is invalid"));
                }
            }
            const std::uint64_t eff_stride = view.has_stride ? view.stride : elem_bytes;
            std::uint64_t step_bytes = 0U;
            std::uint64_t needed_bytes = 0U;
            std::uint64_t acc_end = 0U;
            std::uint64_t abs_offset = 0U;
            if (!CheckedMul(count - 1U, eff_stride, step_bytes) ||
                !CheckedAdd(step_bytes, elem_bytes, needed_bytes) ||
                !CheckedAdd(acc_offset, needed_bytes, acc_end) ||
                acc_end > view.length ||
                !CheckedAdd(view.offset, acc_offset, abs_offset) ||
                (abs_offset % align_bytes) != 0U)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "skinned glb accessor byte range or alignment is invalid"));
            }
            return ImportAccessor{
                .data_offset = abs_offset,
                .stride = eff_stride,
                .count = count,
                .component_type = comp_type,
            };
        };

        const std::array<std::uint32_t, 1> kCompFloat{kGltfComponentFloat};
        const std::array<std::uint32_t, 2> kCompIdx{
            kGltfComponentUnsignedShort, kGltfComponentUnsignedInt};
        const std::array<std::uint32_t, 2> kCompJoint{
            kGltfComponentUnsignedByte, kGltfComponentUnsignedShort};

        struct ResolvedSkinnedPrim final
        {
            ImportAccessor pos_acc{};
            ImportAccessor idx_acc{};
            std::optional<ImportAccessor> joints_acc;
            std::optional<ImportAccessor> weights_acc;
        };

        const std::uint64_t max_indices = static_cast<std::uint64_t>(limits.maximum_triangles) * 3U;
        std::vector<ResolvedSkinnedPrim> prims;
        std::uint64_t total_vertices = 0U;
        std::uint64_t total_triangles = 0U;
        std::uint64_t prim_count = 0U;

        for (const JsonValue& mesh_entry : meshes->array_value)
        {
            if (mesh_entry.kind != JsonValue::Kind::Object)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "skinned glb mesh entry must be an object"));
            }
            const JsonValue* const primitives = FindObjectField(mesh_entry, "primitives");
            if (primitives == nullptr || primitives->kind != JsonValue::Kind::Array ||
                primitives->array_value.empty())
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "skinned glb mesh missing primitives"));
            }
            for (const JsonValue& prim : primitives->array_value)
            {
                if (prim.kind != JsonValue::Kind::Object)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "skinned glb primitive entry must be an object"));
                }
                ++prim_count;
                if (prim_count > limits.maximum_primitives)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                        "skinned glb primitive count exceeds budget"));
                }
                std::uint64_t mode = 4U;
                if (!ReadOptionalUint(prim, "mode", 4U, mode) || mode != 4U)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "skinned glb primitive mode must be TRIANGLES (4)"));
                }
                const JsonValue* const attrs = FindObjectField(prim, "attributes");
                std::uint64_t pos_idx = 0U;
                std::uint64_t idx_idx = 0U;
                if (attrs == nullptr || !ReadRequiredUint(*attrs, "POSITION", pos_idx) ||
                    !ReadRequiredUint(prim, "indices", idx_idx))
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "skinned glb primitive missing POSITION or indices"));
                }
                const auto pos_acc = resolve_accessor(
                    pos_idx, "VEC3", kCompFloat, /*allow_byte_stride=*/true, limits.maximum_vertices);
                if (!pos_acc)
                    return std::unexpected(pos_acc.error());
                const auto idx_acc = resolve_accessor(
                    idx_idx, "SCALAR", kCompIdx, /*allow_byte_stride=*/false, max_indices);
                if (!idx_acc)
                    return std::unexpected(idx_acc.error());
                if ((idx_acc->count % 3U) != 0U)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                        "skinned glb index count must be divisible by three"));
                }

                const bool has_j = FindObjectField(*attrs, "JOINTS_0") != nullptr;
                const bool has_w = FindObjectField(*attrs, "WEIGHTS_0") != nullptr;
                if (has_j != has_w)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                        "skinned glb primitive must provide both JOINTS_0 and WEIGHTS_0 or neither"));
                }
                std::optional<ImportAccessor> j_acc_opt;
                std::optional<ImportAccessor> w_acc_opt;
                if (has_j)
                {
                    std::uint64_t j_idx = 0U;
                    std::uint64_t w_idx = 0U;
                    if (!ReadRequiredUint(*attrs, "JOINTS_0", j_idx) ||
                        !ReadRequiredUint(*attrs, "WEIGHTS_0", w_idx))
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::MalformedContainer,
                            "skinned glb JOINTS_0 or WEIGHTS_0 index is invalid"));
                    }
                    const auto j_acc = resolve_accessor(j_idx, "VEC4", kCompJoint,
                        /*allow_byte_stride=*/true, limits.maximum_vertices);
                    if (!j_acc)
                        return std::unexpected(j_acc.error());
                    const auto w_acc = resolve_accessor(w_idx, "VEC4", kCompFloat,
                        /*allow_byte_stride=*/true, limits.maximum_vertices);
                    if (!w_acc)
                        return std::unexpected(w_acc.error());
                    if (j_acc->count != pos_acc->count || w_acc->count != pos_acc->count)
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::InvalidGeometry,
                            "skinned glb JOINTS_0/WEIGHTS_0 counts must match POSITION count"));
                    }
                    j_acc_opt = *j_acc;
                    w_acc_opt = *w_acc;
                }

                const std::uint64_t prim_tris = idx_acc->count / 3U;
                std::uint64_t next_v = 0U;
                std::uint64_t next_t = 0U;
                if (!CheckedAdd(total_vertices, pos_acc->count, next_v) ||
                    !CheckedAdd(total_triangles, prim_tris, next_t))
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::Overflow,
                        "skinned glb combined counts overflow"));
                }
                if (next_v > limits.maximum_vertices || next_t > limits.maximum_triangles)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                        "skinned glb combined vertex or triangle count exceeds budget"));
                }
                total_vertices = next_v;
                total_triangles = next_t;

                prims.push_back(ResolvedSkinnedPrim{
                    .pos_acc = *pos_acc,
                    .idx_acc = *idx_acc,
                    .joints_acc = j_acc_opt,
                    .weights_acc = w_acc_opt,
                });
            }
        }

        if (prims.empty() || total_vertices == 0U || total_triangles == 0U)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                "skinned glb contains no importable triangle primitives"));
        }

        bool any_skin_attrs = false;
        bool all_skin_attrs = true;
        for (const ResolvedSkinnedPrim& rp : prims)
        {
            if (rp.joints_acc.has_value())
                any_skin_attrs = true;
            else
                all_skin_attrs = false;
        }
        if (any_skin_attrs && !all_skin_attrs)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                "skinned glb primitives must consistently declare JOINTS_0/WEIGHTS_0"));
        }

        ImportedSkinnedGlbModel result{};
        result.model.mesh.positions.reserve(static_cast<std::size_t>(total_vertices));
        result.model.mesh.triangle_indices.reserve(static_cast<std::size_t>(total_triangles * 3U));

        struct RawVertexSkin final
        {
            std::array<std::uint32_t, 4> joints{};
            std::array<float, 4> weights{};
        };
        std::vector<RawVertexSkin> raw_skin;
        if (any_skin_attrs)
            raw_skin.reserve(static_cast<std::size_t>(total_vertices));

        for (const ResolvedSkinnedPrim& rp : prims)
        {
            const std::uint32_t base_v =
                static_cast<std::uint32_t>(result.model.mesh.positions.size());
            for (std::uint64_t i = 0U; i < rp.pos_acc.count; ++i)
            {
                const std::size_t off =
                    static_cast<std::size_t>(rp.pos_acc.data_offset + i * rp.pos_acc.stride);
                const float x = ReadF32Le(bin_span, off);
                const float y = ReadF32Le(bin_span, off + 4U);
                const float z = ReadF32Le(bin_span, off + 8U);
                if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::NonFiniteValue,
                        "skinned glb POSITION contains non-finite coordinate"));
                }
                if (std::fabs(x) > limits.maximum_coordinate_abs ||
                    std::fabs(y) > limits.maximum_coordinate_abs ||
                    std::fabs(z) > limits.maximum_coordinate_abs)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                        "skinned glb POSITION exceeds maximum coordinate magnitude"));
                }
                result.model.mesh.positions.push_back(Float3IR{
                    .x = CanonicalizeZero(x),
                    .y = CanonicalizeZero(y),
                    .z = CanonicalizeZero(z),
                });
            }

            if (rp.joints_acc.has_value() && rp.weights_acc.has_value())
            {
                for (std::uint64_t i = 0U; i < rp.pos_acc.count; ++i)
                {
                    RawVertexSkin rvs{};
                    const std::size_t joff = static_cast<std::size_t>(
                        rp.joints_acc->data_offset + i * rp.joints_acc->stride);
                    const std::size_t woff = static_cast<std::size_t>(
                        rp.weights_acc->data_offset + i * rp.weights_acc->stride);
                    for (std::size_t k = 0U; k < 4U; ++k)
                    {
                        if (rp.joints_acc->component_type == kGltfComponentUnsignedByte)
                            rvs.joints[k] = ByteAt(bin_span, joff + k);
                        else
                            rvs.joints[k] = ReadLe16(bin_span, joff + k * 2U);
                        const float w = ReadF32Le(bin_span, woff + k * 4U);
                        if (!std::isfinite(w))
                        {
                            return std::unexpected(MakeError(
                                InterchangeExportErrorCode::NonFiniteValue,
                                "skinned glb WEIGHTS_0 contains non-finite weight"));
                        }
                        if (w < 0.0F)
                        {
                            return std::unexpected(MakeError(
                                InterchangeExportErrorCode::InvalidGeometry,
                                "skinned glb WEIGHTS_0 contains negative weight"));
                        }
                        rvs.weights[k] = CanonicalizeZero(w);
                    }
                    raw_skin.push_back(rvs);
                }
            }

            for (std::uint64_t i = 0U; i < rp.idx_acc.count; ++i)
            {
                const std::uint32_t local_idx =
                    (rp.idx_acc.component_type == kGltfComponentUnsignedShort)
                        ? static_cast<std::uint32_t>(ReadLe16(bin_span,
                              static_cast<std::size_t>(rp.idx_acc.data_offset + i * 2U)))
                        : ReadLe32(bin_span,
                              static_cast<std::size_t>(rp.idx_acc.data_offset + i * 4U));
                if (static_cast<std::uint64_t>(local_idx) >= rp.pos_acc.count)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                        "skinned glb triangle index is out of vertex range"));
                }
                result.model.mesh.triangle_indices.push_back(base_v + local_idx);
            }
        }

        // Validate node hierarchy if present (single parent + strictly acyclic).
        std::vector<std::optional<std::uint32_t>> node_parent;
        if (nodes != nullptr)
        {
            const std::size_t node_count = nodes->array_value.size();
            node_parent.resize(node_count);
            for (std::size_t ni = 0U; ni < node_count; ++ni)
            {
                const JsonValue& node_obj = nodes->array_value[ni];
                if (node_obj.kind != JsonValue::Kind::Object)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "skinned glb node entry must be a JSON object"));
                }
                const JsonValue* const children = FindObjectField(node_obj, "children");
                if (children != nullptr)
                {
                    if (children->kind != JsonValue::Kind::Array)
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::MalformedContainer,
                            "skinned glb node children must be a JSON array"));
                    }
                    for (const JsonValue& child_val : children->array_value)
                    {
                        if (child_val.kind != JsonValue::Kind::Uint ||
                            child_val.uint_value >= node_count)
                        {
                            return std::unexpected(MakeError(
                                InterchangeExportErrorCode::MalformedContainer,
                                "skinned glb node child index is out of bounds"));
                        }
                        const auto cidx = static_cast<std::uint32_t>(child_val.uint_value);
                        if (cidx == ni || node_parent[cidx].has_value())
                        {
                            return std::unexpected(MakeError(
                                InterchangeExportErrorCode::InvalidGeometry,
                                "skinned glb node hierarchy has self-parent or multiple parents"));
                        }
                        node_parent[cidx] = static_cast<std::uint32_t>(ni);
                    }
                }
            }

            // Cycle detection across node parent chains.
            std::vector<std::uint8_t> visit_state(node_count, 0U);
            for (std::size_t ni = 0U; ni < node_count; ++ni)
            {
                if (visit_state[ni] == 2U)
                    continue;
                std::size_t cur = ni;
                std::vector<std::size_t> chain;
                while (true)
                {
                    if (visit_state[cur] == 1U)
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::InvalidGeometry,
                            "skinned glb node hierarchy contains a cycle"));
                    }
                    if (visit_state[cur] == 2U)
                        break;
                    visit_state[cur] = 1U;
                    chain.push_back(cur);
                    if (!node_parent[cur].has_value())
                        break;
                    cur = *node_parent[cur];
                }
                for (const std::size_t visited : chain)
                    visit_state[visited] = 2U;
            }
        }

        // Map node index -> topologically ordered skeleton joint index.
        std::vector<std::optional<std::uint32_t>> node_to_new_joint;
        std::uint32_t joint_count = 0U;

        if (skins != nullptr && !skins->array_value.empty())
        {
            if (nodes == nullptr || nodes->array_value.empty())
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "skinned glb declares skins without nodes"));
            }
            const std::size_t node_count = nodes->array_value.size();
            const JsonValue& skin0 = skins->array_value[0];
            if (skin0.kind != JsonValue::Kind::Object)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "skinned glb skin entry must be a JSON object"));
            }
            const JsonValue* const joints_arr = FindObjectField(skin0, "joints");
            if (joints_arr == nullptr || joints_arr->kind != JsonValue::Kind::Array ||
                joints_arr->array_value.empty())
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "skinned glb skin missing joints array"));
            }
            if (joints_arr->array_value.size() > kGlbSkinnedHardMaxJoints)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                    "skinned glb skin joint count exceeds budget"));
            }

            joint_count = static_cast<std::uint32_t>(joints_arr->array_value.size());
            std::vector<std::uint32_t> old_skin_nodes;
            old_skin_nodes.reserve(joint_count);
            std::vector<std::optional<std::uint32_t>> node_to_old_joint(node_count);
            for (std::uint32_t j = 0U; j < joint_count; ++j)
            {
                const JsonValue& jv = joints_arr->array_value[j];
                if (jv.kind != JsonValue::Kind::Uint || jv.uint_value >= node_count)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "skinned glb skin joint node index is out of bounds"));
                }
                const auto nidx = static_cast<std::uint32_t>(jv.uint_value);
                if (node_to_old_joint[nidx].has_value())
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                        "skinned glb skin lists duplicate joint node index"));
                }
                node_to_old_joint[nidx] = j;
                old_skin_nodes.push_back(nidx);
            }

            if (FindObjectField(skin0, "inverseBindMatrices") != nullptr)
            {
                std::uint64_t ibm_idx = 0U;
                if (!ReadRequiredUint(skin0, "inverseBindMatrices", ibm_idx))
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "skinned glb skin inverseBindMatrices index is invalid"));
                }
                const auto ibm_acc = resolve_accessor(ibm_idx, "MAT4", kCompFloat,
                    /*allow_byte_stride=*/false, kGlbSkinnedHardMaxJoints);
                if (!ibm_acc)
                    return std::unexpected(ibm_acc.error());
                if (ibm_acc->count != joint_count)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                        "skinned glb inverseBindMatrices count must match skin joint count"));
                }
                for (std::uint64_t j = 0U; j < ibm_acc->count; ++j)
                {
                    const std::size_t off =
                        static_cast<std::size_t>(ibm_acc->data_offset + j * ibm_acc->stride);
                    for (std::size_t m = 0U; m < 16U; ++m)
                    {
                        if (!std::isfinite(ReadF32Le(bin_span, off + m * 4U)))
                        {
                            return std::unexpected(MakeError(
                                InterchangeExportErrorCode::NonFiniteValue,
                                "skinned glb inverseBindMatrices contains non-finite value"));
                        }
                    }
                }
            }

            // Compute topological order of skin joints, preserving original order when already topological.
            std::vector<std::optional<std::uint32_t>> old_parent_joint(joint_count);
            for (std::uint32_t j = 0U; j < joint_count; ++j)
            {
                const std::uint32_t nidx = old_skin_nodes[j];
                if (node_parent[nidx].has_value())
                {
                    const std::uint32_t pnode = *node_parent[nidx];
                    if (node_to_old_joint[pnode].has_value())
                        old_parent_joint[j] = *node_to_old_joint[pnode];
                }
            }

            std::vector<std::uint32_t> topo_old_order;
            topo_old_order.reserve(joint_count);
            std::vector<bool> placed(joint_count, false);
            for (std::uint32_t step = 0U; step < joint_count; ++step)
            {
                bool found = false;
                for (std::uint32_t j = 0U; j < joint_count; ++j)
                {
                    if (placed[j])
                        continue;
                    if (!old_parent_joint[j].has_value() || placed[*old_parent_joint[j]])
                    {
                        placed[j] = true;
                        topo_old_order.push_back(j);
                        found = true;
                        break;
                    }
                }
                if (!found)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                        "skinned glb skeleton hierarchy is cyclic"));
                }
            }

            std::vector<std::uint32_t> old_to_new(joint_count, 0U);
            node_to_new_joint.resize(node_count);
            for (std::uint32_t new_j = 0U; new_j < joint_count; ++new_j)
            {
                const std::uint32_t old_j = topo_old_order[new_j];
                old_to_new[old_j] = new_j;
                node_to_new_joint[old_skin_nodes[old_j]] = new_j;
            }

            SkeletonIR skel{};
            skel.joints.reserve(joint_count);
            for (std::uint32_t new_j = 0U; new_j < joint_count; ++new_j)
            {
                const std::uint32_t old_j = topo_old_order[new_j];
                const std::uint32_t nidx = old_skin_nodes[old_j];
                const JsonValue& node_obj = nodes->array_value[nidx];

                JointIR joint{};
                const JsonValue* const name_val = FindObjectField(node_obj, "name");
                if (name_val != nullptr)
                {
                    if (name_val->kind != JsonValue::Kind::String ||
                        !IsPrintableAsciiName(name_val->string_value))
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::MalformedContainer,
                            "skinned glb joint node name is invalid"));
                    }
                    joint.name = name_val->string_value;
                }
                else
                {
                    joint.name = "joint_" + std::to_string(new_j);
                }
                if (old_parent_joint[old_j].has_value())
                    joint.parent_index = old_to_new[*old_parent_joint[old_j]];

                const JsonValue* const mat_val = FindObjectField(node_obj, "matrix");
                const JsonValue* const t_val = FindObjectField(node_obj, "translation");
                const JsonValue* const r_val = FindObjectField(node_obj, "rotation");
                const JsonValue* const s_val = FindObjectField(node_obj, "scale");
                if (mat_val != nullptr && (t_val != nullptr || r_val != nullptr || s_val != nullptr))
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "skinned glb node cannot specify both matrix and TRS properties"));
                }
                if (mat_val != nullptr)
                {
                    if (mat_val->kind != JsonValue::Kind::Array || mat_val->array_value.size() != 16U)
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::MalformedContainer,
                            "skinned glb node matrix must have 16 numbers"));
                    }
                    std::array<float, 16> col{};
                    for (std::size_t mi = 0U; mi < 16U; ++mi)
                    {
                        double d = 0.0;
                        if (!ReadJsonNumber(mat_val->array_value[mi], d))
                        {
                            return std::unexpected(MakeError(
                                InterchangeExportErrorCode::NonFiniteValue,
                                "skinned glb node matrix entry is not a finite number"));
                        }
                        const float f = static_cast<float>(d);
                        if (!std::isfinite(f))
                        {
                            return std::unexpected(MakeError(
                                InterchangeExportErrorCode::NonFiniteValue,
                                "skinned glb node matrix entry overflows float"));
                        }
                        col[mi] = CanonicalizeZero(f);
                    }
                    joint.local_bind_transform = GltfColumnMajorToRowMajor(col);
                }
                else if (t_val != nullptr || r_val != nullptr || s_val != nullptr)
                {
                    std::array<float, 3> t{0.0F, 0.0F, 0.0F};
                    std::array<float, 4> r{0.0F, 0.0F, 0.0F, 1.0F};
                    std::array<float, 3> s{1.0F, 1.0F, 1.0F};
                    auto read_vec = [](const JsonValue* arr, float* dst, const std::size_t n) -> bool {
                        if (arr == nullptr)
                            return true;
                        if (arr->kind != JsonValue::Kind::Array || arr->array_value.size() != n)
                            return false;
                        for (std::size_t k = 0U; k < n; ++k)
                        {
                            double d = 0.0;
                            if (!ReadJsonNumber(arr->array_value[k], d))
                                return false;
                            const float f = static_cast<float>(d);
                            if (!std::isfinite(f))
                                return false;
                            dst[k] = CanonicalizeZero(f);
                        }
                        return true;
                    };
                    if (!read_vec(t_val, t.data(), 3U) || !read_vec(r_val, r.data(), 4U) ||
                        !read_vec(s_val, s.data(), 3U))
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::MalformedContainer,
                            "skinned glb node TRS property is invalid"));
                    }
                    if (!ValidateQuaternionNormalized(r))
                    {
                        return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                            "skinned glb node rotation quaternion is not normalized"));
                    }
                    joint.local_bind_transform = ComposeTrsRowMajor(t, r, s);
                }
                skel.joints.push_back(std::move(joint));
            }
            result.model.skeleton = std::move(skel);
            result.has_skin = true;

            if (any_skin_attrs)
            {
                std::vector<SkinInfluenceIR> influences;
                influences.reserve(raw_skin.size());
                for (const RawVertexSkin& rvs : raw_skin)
                {
                    SkinInfluenceIR inf{};
                    std::uint8_t used = 0U;
                    for (std::size_t k = 0U; k < 4U; ++k)
                    {
                        if (rvs.joints[k] >= joint_count)
                        {
                            return std::unexpected(MakeError(
                                InterchangeExportErrorCode::InvalidGeometry,
                                "skinned glb JOINTS_0 joint index is out of skin range"));
                        }
                        if (rvs.weights[k] > 0.0F)
                        {
                            inf.joint_indices[used] = old_to_new[rvs.joints[k]];
                            inf.weights[used] = rvs.weights[k];
                            ++used;
                        }
                    }
                    inf.used_influences = used;
                    influences.push_back(inf);
                }
                result.model.skin_influences = std::move(influences);
            }
        }
        else if (any_skin_attrs)
        {
            return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                "skinned glb declares JOINTS_0/WEIGHTS_0 without a skin"));
        }

        // Optional animations.
        if (animations != nullptr && !animations->array_value.empty())
        {
            if (!result.has_skin)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::InvalidGeometry,
                    "skinned glb declares animations without a skin"));
            }
            if (animations->array_value.size() > kGlbSkinnedHardMaxAnimations)
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::LimitExceeded,
                    "skinned glb animation clip count exceeds budget"));
            }

            result.animations.reserve(animations->array_value.size());
            for (std::size_t ai = 0U; ai < animations->array_value.size(); ++ai)
            {
                const JsonValue& anim_obj = animations->array_value[ai];
                if (anim_obj.kind != JsonValue::Kind::Object)
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "skinned glb animation entry must be a JSON object"));
                }
                CookedAnimationClipIR clip{};
                clip.joint_count = joint_count;
                const JsonValue* const name_val = FindObjectField(anim_obj, "name");
                if (name_val != nullptr)
                {
                    if (name_val->kind != JsonValue::Kind::String ||
                        !IsPrintableAsciiName(name_val->string_value))
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::MalformedContainer,
                            "skinned glb animation name is invalid"));
                    }
                    clip.clip_name = name_val->string_value;
                }
                else
                {
                    clip.clip_name = "clip_" + std::to_string(ai);
                }

                const JsonValue* const samplers = FindObjectField(anim_obj, "samplers");
                const JsonValue* const channels = FindObjectField(anim_obj, "channels");
                if (samplers == nullptr || samplers->kind != JsonValue::Kind::Array ||
                    samplers->array_value.empty() || channels == nullptr ||
                    channels->kind != JsonValue::Kind::Array || channels->array_value.empty())
                {
                    return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                        "skinned glb animation missing samplers or channels"));
                }

                std::vector<std::vector<CookedAnimationKeyframeIR>> joint_kfs(joint_count);
                float max_kf_time = 0.0F;

                for (const JsonValue& ch_obj : channels->array_value)
                {
                    if (ch_obj.kind != JsonValue::Kind::Object)
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::MalformedContainer,
                            "skinned glb animation channel must be an object"));
                    }
                    std::uint64_t sampler_idx = 0U;
                    const JsonValue* const target_obj = FindObjectField(ch_obj, "target");
                    std::uint64_t target_node = 0U;
                    std::string_view path;
                    if (!ReadRequiredUint(ch_obj, "sampler", sampler_idx) ||
                        sampler_idx >= samplers->array_value.size() || target_obj == nullptr ||
                        !ReadRequiredUint(*target_obj, "node", target_node) ||
                        target_node >= node_to_new_joint.size() ||
                        !ReadRequiredString(*target_obj, "path", path))
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::MalformedContainer,
                            "skinned glb animation channel sampler or target is invalid"));
                    }
                    if (!node_to_new_joint[static_cast<std::size_t>(target_node)].has_value())
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::InvalidGeometry,
                            "skinned glb animation channel targets non-skin node"));
                    }
                    const std::uint32_t joint_idx =
                        *node_to_new_joint[static_cast<std::size_t>(target_node)];

                    std::string_view expected_out_type;
                    if (path == "translation" || path == "scale")
                        expected_out_type = "VEC3";
                    else if (path == "rotation")
                        expected_out_type = "VEC4";
                    else
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::MalformedContainer,
                            "skinned glb animation channel path is unsupported"));
                    }

                    const JsonValue& samp_obj =
                        samplers->array_value[static_cast<std::size_t>(sampler_idx)];
                    if (samp_obj.kind != JsonValue::Kind::Object)
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::MalformedContainer,
                            "skinned glb animation sampler must be an object"));
                    }
                    const JsonValue* const interp = FindObjectField(samp_obj, "interpolation");
                    if (interp != nullptr)
                    {
                        if (interp->kind != JsonValue::Kind::String ||
                            (interp->string_value != "LINEAR" && interp->string_value != "STEP"))
                        {
                            return std::unexpected(MakeError(
                                InterchangeExportErrorCode::MalformedContainer,
                                "skinned glb animation interpolation must be LINEAR or STEP"));
                        }
                    }

                    std::uint64_t in_idx = 0U;
                    std::uint64_t out_idx = 0U;
                    if (!ReadRequiredUint(samp_obj, "input", in_idx) ||
                        !ReadRequiredUint(samp_obj, "output", out_idx))
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::MalformedContainer,
                            "skinned glb animation sampler missing input or output"));
                    }

                    const auto in_acc = resolve_accessor(in_idx, "SCALAR", kCompFloat,
                        /*allow_byte_stride=*/false, kGlbSkinnedHardMaxKeyframesPerTrack);
                    if (!in_acc)
                        return std::unexpected(in_acc.error());
                    const auto out_acc = resolve_accessor(out_idx, expected_out_type, kCompFloat,
                        /*allow_byte_stride=*/false, kGlbSkinnedHardMaxKeyframesPerTrack);
                    if (!out_acc)
                        return std::unexpected(out_acc.error());
                    if (out_acc->count != in_acc->count)
                    {
                        return std::unexpected(MakeError(
                            InterchangeExportErrorCode::InvalidGeometry,
                            "skinned glb animation sampler input/output counts mismatch"));
                    }

                    auto& kfs = joint_kfs[joint_idx];
                    float prev_t = -1.0F;
                    for (std::uint64_t k = 0U; k < in_acc->count; ++k)
                    {
                        const float raw_t = ReadF32Le(bin_span,
                            static_cast<std::size_t>(in_acc->data_offset + k * in_acc->stride));
                        if (!std::isfinite(raw_t))
                        {
                            return std::unexpected(MakeError(
                                InterchangeExportErrorCode::NonFiniteValue,
                                "skinned glb animation timestamp is non-finite"));
                        }
                        if (raw_t < 0.0F || raw_t > 3600.0F || raw_t < prev_t)
                        {
                            return std::unexpected(MakeError(
                                InterchangeExportErrorCode::InvalidGeometry,
                                "skinned glb animation timestamp is out of order or range"));
                        }
                        prev_t = raw_t;
                        const float t = CanonicalizeZero(raw_t);
                        max_kf_time = std::max(max_kf_time, t);

                        // Find or insert keyframe at timestamp t.
                        std::size_t slot = kfs.size();
                        for (std::size_t existing = 0U; existing < kfs.size(); ++existing)
                        {
                            if (kfs[existing].time_seconds == t)
                            {
                                slot = existing;
                                break;
                            }
                        }
                        if (slot == kfs.size())
                        {
                            if (kfs.size() >= kGlbSkinnedHardMaxKeyframesPerTrack)
                            {
                                return std::unexpected(MakeError(
                                    InterchangeExportErrorCode::LimitExceeded,
                                    "skinned glb merged track keyframes exceed budget"));
                            }
                            CookedAnimationKeyframeIR kf{};
                            kf.time_seconds = t;
                            kfs.push_back(kf);
                        }

                        const std::size_t ooff =
                            static_cast<std::size_t>(out_acc->data_offset + k * out_acc->stride);
                        if (path == "translation")
                        {
                            for (std::size_t c = 0U; c < 3U; ++c)
                            {
                                const float v = ReadF32Le(bin_span, ooff + c * 4U);
                                if (!std::isfinite(v))
                                {
                                    return std::unexpected(MakeError(
                                        InterchangeExportErrorCode::NonFiniteValue,
                                        "skinned glb animation translation is non-finite"));
                                }
                                kfs[slot].translation[c] = CanonicalizeZero(v);
                            }
                        }
                        else if (path == "scale")
                        {
                            for (std::size_t c = 0U; c < 3U; ++c)
                            {
                                const float v = ReadF32Le(bin_span, ooff + c * 4U);
                                if (!std::isfinite(v))
                                {
                                    return std::unexpected(MakeError(
                                        InterchangeExportErrorCode::NonFiniteValue,
                                        "skinned glb animation scale is non-finite"));
                                }
                                kfs[slot].scale[c] = CanonicalizeZero(v);
                            }
                        }
                        else
                        {
                            std::array<float, 4> q{};
                            for (std::size_t c = 0U; c < 4U; ++c)
                            {
                                const float v = ReadF32Le(bin_span, ooff + c * 4U);
                                if (!std::isfinite(v))
                                {
                                    return std::unexpected(MakeError(
                                        InterchangeExportErrorCode::NonFiniteValue,
                                        "skinned glb animation rotation is non-finite"));
                                }
                                q[c] = CanonicalizeZero(v);
                            }
                            if (!ValidateQuaternionNormalized(q))
                            {
                                return std::unexpected(MakeError(
                                    InterchangeExportErrorCode::InvalidGeometry,
                                    "skinned glb animation rotation quaternion is not normalized"));
                            }
                            kfs[slot].rotation_xyzw = q;
                        }
                    }
                }

                clip.duration_seconds = max_kf_time;
                clip.looping = false;
                const JsonValue* const extras = FindObjectField(anim_obj, "extras");
                if (extras != nullptr && extras->kind == JsonValue::Kind::Object)
                {
                    const JsonValue* const dur_val = FindObjectField(*extras, "duration_seconds");
                    if (dur_val != nullptr)
                    {
                        double d = 0.0;
                        if (!ReadJsonNumber(*dur_val, d))
                        {
                            return std::unexpected(MakeError(
                                InterchangeExportErrorCode::NonFiniteValue,
                                "skinned glb animation extras.duration_seconds is invalid"));
                        }
                        const float df = CanonicalizeZero(static_cast<float>(d));
                        if (!std::isfinite(df) || df < max_kf_time || df > 3600.0F)
                        {
                            return std::unexpected(MakeError(
                                InterchangeExportErrorCode::InvalidGeometry,
                                "skinned glb animation extras.duration_seconds is out of range"));
                        }
                        clip.duration_seconds = df;
                    }
                    const JsonValue* const loop_val = FindObjectField(*extras, "looping");
                    if (loop_val != nullptr)
                    {
                        if (loop_val->kind != JsonValue::Kind::Bool)
                        {
                            return std::unexpected(MakeError(
                                InterchangeExportErrorCode::MalformedContainer,
                                "skinned glb animation extras.looping must be a boolean"));
                        }
                        clip.looping = loop_val->bool_value;
                    }
                }

                for (std::uint32_t j = 0U; j < joint_count; ++j)
                {
                    if (joint_kfs[j].empty())
                        continue;
                    std::stable_sort(joint_kfs[j].begin(), joint_kfs[j].end(),
                        [](const CookedAnimationKeyframeIR& lhs,
                            const CookedAnimationKeyframeIR& rhs) {
                            return lhs.time_seconds < rhs.time_seconds;
                        });
                    clip.tracks.push_back(CookedAnimationTrackIR{
                        .joint_index = j,
                        .keyframes = std::move(joint_kfs[j]),
                    });
                }

                result.animations.push_back(std::move(clip));
            }
        }

        return result;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::AllocationFailed,
            "skinned glb importer allocation failed"));
    }
    catch (const std::length_error&)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::Overflow,
            "skinned glb importer length overflow"));
    }
    catch (...)
    {
        return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
            "skinned glb importer unexpected failure"));
    }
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
            else if (chunk_type == "IHDR")
            {
                return std::unexpected(MakeError(InterchangeExportErrorCode::MalformedContainer,
                    "png container contains duplicate IHDR chunk"));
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
