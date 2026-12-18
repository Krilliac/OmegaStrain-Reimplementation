#include "omega/asset/cooked_asset_container.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <new>
#include <numeric>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

namespace omega::asset
{
namespace
{
static_assert(sizeof(float) == 4U);
static_assert(std::numeric_limits<float>::is_iec559);

[[nodiscard]] constexpr CookedContainerError Error(
    const CookedContainerErrorCode code) noexcept
{
    return CookedContainerError{
        .code = code,
        .message = CookedContainerErrorMessage(code),
    };
}

[[nodiscard]] bool ValidateLimits(const CookedContainerLimits& limits) noexcept
{
    const CookedContainerLimits maxima{};
    return limits.maximum_package_bytes >= kCookedContainerHeaderBytes &&
           limits.maximum_package_bytes <= maxima.maximum_package_bytes &&
           limits.maximum_chunks > 0U &&
           limits.maximum_chunks <= maxima.maximum_chunks &&
           limits.maximum_string_bytes > 0U &&
           limits.maximum_string_bytes <= maxima.maximum_string_bytes &&
           limits.maximum_elements_per_vector > 0U &&
           limits.maximum_elements_per_vector <= maxima.maximum_elements_per_vector &&
           limits.maximum_payload_bytes > 0U &&
           limits.maximum_payload_bytes <= maxima.maximum_payload_bytes &&
           limits.maximum_payload_bytes <= limits.maximum_package_bytes;
}

[[nodiscard]] bool IsValidAssetKey(
    const std::string_view key, const CookedContainerLimits& limits) noexcept
{
    const std::size_t max_len = std::min<std::size_t>(
        kMaximumCookedAssetKeyBytes, limits.maximum_string_bytes);
    if (key.empty() || key.size() > max_len)
        return false;
    if (key.front() == '/' || key.back() == '/')
        return false;

    std::size_t segment_start = 0U;
    for (std::size_t index = 0U; index <= key.size(); ++index)
    {
        if (index == key.size() || key[index] == '/')
        {
            const std::size_t segment_len = index - segment_start;
            if (segment_len == 0U)
                return false;
            const std::string_view segment = key.substr(segment_start, segment_len);
            if (segment == "." || segment == "..")
                return false;
            segment_start = index + 1U;
            continue;
        }
        const unsigned char ch = static_cast<unsigned char>(key[index]);
        const bool is_alpha = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
        const bool is_digit = ch >= '0' && ch <= '9';
        const bool is_punct = ch == '.' || ch == '_' || ch == '-';
        if (!is_alpha && !is_digit && !is_punct)
            return false;
    }
    return true;
}

[[nodiscard]] bool IsValidChunkKindByte(const std::uint8_t value) noexcept
{
    return value >= static_cast<std::uint8_t>(CookedChunkKind::SpatialMesh) &&
           value <= static_cast<std::uint8_t>(CookedChunkKind::UiLayout);
}

// ============================================================================
// Pure-stdlib FIPS 180-4 SHA-256
// ============================================================================
class Sha256State final
{
public:
    void Update(const std::span<const std::byte> input) noexcept
    {
        if (input.empty())
            return;

        std::size_t offset = 0U;
        total_bytes_ += static_cast<std::uint64_t>(input.size());

        if (buffer_size_ > 0U)
        {
            const std::size_t need = 64U - buffer_size_;
            const std::size_t copy_len = std::min(need, input.size());
            std::memcpy(buffer_.data() + buffer_size_, input.data(), copy_len);
            buffer_size_ += copy_len;
            offset += copy_len;
            if (buffer_size_ == 64U)
            {
                CompressBlock(buffer_.data());
                buffer_size_ = 0U;
            }
        }

        while (input.size() - offset >= 64U)
        {
            CompressBlock(input.data() + offset);
            offset += 64U;
        }

        if (offset < input.size())
        {
            buffer_size_ = input.size() - offset;
            std::memcpy(buffer_.data(), input.data() + offset, buffer_size_);
        }
    }

    [[nodiscard]] std::array<std::byte, kCookedContainerDigestBytes> Finalize() noexcept
    {
        const std::uint64_t total_bits = total_bytes_ * 8U;
        buffer_[buffer_size_++] = std::byte{0x80U};
        if (buffer_size_ > 56U)
        {
            std::memset(buffer_.data() + buffer_size_, 0, 64U - buffer_size_);
            CompressBlock(buffer_.data());
            buffer_size_ = 0U;
        }
        std::memset(buffer_.data() + buffer_size_, 0, 56U - buffer_size_);
        for (std::size_t i = 0U; i < 8U; ++i)
        {
            buffer_[56U + i] = static_cast<std::byte>(
                (total_bits >> ((7U - i) * 8U)) & 0xFFU);
        }
        CompressBlock(buffer_.data());

        std::array<std::byte, kCookedContainerDigestBytes> digest{};
        for (std::size_t word = 0U; word < 8U; ++word)
        {
            const std::uint32_t value = state_[word];
            digest[word * 4U + 0U] = static_cast<std::byte>((value >> 24U) & 0xFFU);
            digest[word * 4U + 1U] = static_cast<std::byte>((value >> 16U) & 0xFFU);
            digest[word * 4U + 2U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
            digest[word * 4U + 3U] = static_cast<std::byte>(value & 0xFFU);
        }
        return digest;
    }

private:
    static constexpr std::array<std::uint32_t, 64U> kRoundConstants{
        0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
        0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
        0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
        0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
        0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
        0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
        0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
        0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
    };

    void CompressBlock(const std::byte* const block) noexcept
    {
        std::array<std::uint32_t, 64U> w{};
        for (std::size_t i = 0U; i < 16U; ++i)
        {
            w[i] = (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(block[i * 4U + 0U])) << 24U) |
                   (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(block[i * 4U + 1U])) << 16U) |
                   (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(block[i * 4U + 2U])) << 8U) |
                   static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(block[i * 4U + 3U]));
        }
        for (std::size_t i = 16U; i < 64U; ++i)
        {
            const std::uint32_t s0 =
                std::rotr(w[i - 15U], 7) ^ std::rotr(w[i - 15U], 18) ^ (w[i - 15U] >> 3U);
            const std::uint32_t s1 =
                std::rotr(w[i - 2U], 17) ^ std::rotr(w[i - 2U], 19) ^ (w[i - 2U] >> 10U);
            w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
        }

        std::uint32_t a = state_[0U];
        std::uint32_t b = state_[1U];
        std::uint32_t c = state_[2U];
        std::uint32_t d = state_[3U];
        std::uint32_t e = state_[4U];
        std::uint32_t f = state_[5U];
        std::uint32_t g = state_[6U];
        std::uint32_t h = state_[7U];

        for (std::size_t i = 0U; i < 64U; ++i)
        {
            const std::uint32_t s1 = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
            const std::uint32_t ch = (e & f) ^ ((~e) & g);
            const std::uint32_t temp1 = h + s1 + ch + kRoundConstants[i] + w[i];
            const std::uint32_t s0 = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temp2 = s0 + maj;

            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }

        state_[0U] += a;
        state_[1U] += b;
        state_[2U] += c;
        state_[3U] += d;
        state_[4U] += e;
        state_[5U] += f;
        state_[6U] += g;
        state_[7U] += h;
    }

    std::array<std::uint32_t, 8U> state_{
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U,
    };
    std::array<std::byte, 64U> buffer_{};
    std::size_t buffer_size_ = 0U;
    std::uint64_t total_bytes_ = 0U;
};

// ============================================================================
// Explicit little-endian bounded writer & reader
// ============================================================================
class ByteWriter final
{
public:
    explicit ByteWriter(const std::uint64_t max_bytes) noexcept
        : max_bytes_(max_bytes)
    {
    }

    [[nodiscard]] std::expected<void, CookedContainerError> ReserveAdditional(
        const std::uint64_t additional)
    {
        if (additional > max_bytes_ ||
            static_cast<std::uint64_t>(bytes_.size()) > max_bytes_ - additional)
        {
            return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
        }
        return {};
    }

    [[nodiscard]] std::expected<void, CookedContainerError> WriteBytes(
        const std::span<const std::byte> data)
    {
        if (auto ok = ReserveAdditional(static_cast<std::uint64_t>(data.size())); !ok)
            return ok;
        bytes_.insert(bytes_.end(), data.begin(), data.end());
        return {};
    }

    [[nodiscard]] std::expected<void, CookedContainerError> WriteU8(
        const std::uint8_t value)
    {
        if (auto ok = ReserveAdditional(1U); !ok)
            return ok;
        bytes_.push_back(static_cast<std::byte>(value));
        return {};
    }

    [[nodiscard]] std::expected<void, CookedContainerError> WriteI16(
        const std::int16_t value)
    {
        const std::uint16_t bits = std::bit_cast<std::uint16_t>(value);
        const std::array<std::byte, 2U> encoded{
            static_cast<std::byte>(bits & 0xFFU),
            static_cast<std::byte>((bits >> 8U) & 0xFFU),
        };
        return WriteBytes(encoded);
    }

    [[nodiscard]] std::expected<void, CookedContainerError> WriteU32(
        const std::uint32_t value)
    {
        const std::array<std::byte, 4U> encoded{
            static_cast<std::byte>(value & 0xFFU),
            static_cast<std::byte>((value >> 8U) & 0xFFU),
            static_cast<std::byte>((value >> 16U) & 0xFFU),
            static_cast<std::byte>((value >> 24U) & 0xFFU),
        };
        return WriteBytes(encoded);
    }

    [[nodiscard]] std::expected<void, CookedContainerError> WriteU64(
        const std::uint64_t value)
    {
        std::array<std::byte, 8U> encoded{};
        for (std::size_t i = 0U; i < 8U; ++i)
            encoded[i] = static_cast<std::byte>((value >> (i * 8U)) & 0xFFU);
        return WriteBytes(encoded);
    }

    [[nodiscard]] std::expected<void, CookedContainerError> WriteFiniteFloat(
        const float value)
    {
        if (!std::isfinite(value))
            return std::unexpected(Error(CookedContainerErrorCode::NonFiniteValue));
        const float canonical = value == 0.0F ? 0.0F : value;
        return WriteU32(std::bit_cast<std::uint32_t>(canonical));
    }

    [[nodiscard]] std::expected<void, CookedContainerError> WriteFloat3(
        const Float3IR& value)
    {
        if (auto ok = WriteFiniteFloat(value.x); !ok)
            return ok;
        if (auto ok = WriteFiniteFloat(value.y); !ok)
            return ok;
        return WriteFiniteFloat(value.z);
    }

    [[nodiscard]] std::expected<void, CookedContainerError> WriteBounds3(
        const Bounds3IR& value)
    {
        if (auto ok = WriteFloat3(value.minimum); !ok)
            return ok;
        return WriteFloat3(value.maximum);
    }

    [[nodiscard]] std::expected<void, CookedContainerError> WriteString(
        const std::string_view value, const std::uint32_t max_string_bytes)
    {
        if (value.size() > max_string_bytes)
            return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
        if (auto ok = WriteU32(static_cast<std::uint32_t>(value.size())); !ok)
            return ok;
        if (!value.empty())
        {
            const std::span<const std::byte> raw{
                reinterpret_cast<const std::byte*>(value.data()), value.size()};
            return WriteBytes(raw);
        }
        return {};
    }

    [[nodiscard]] std::vector<std::byte> Take() noexcept { return std::move(bytes_); }
    [[nodiscard]] std::size_t Size() const noexcept { return bytes_.size(); }

private:
    std::uint64_t max_bytes_ = 0U;
    std::vector<std::byte> bytes_;
};

class ByteReader final
{
public:
    explicit ByteReader(const std::span<const std::byte> data) noexcept
        : data_(data)
    {
    }

    [[nodiscard]] std::size_t Remaining() const noexcept { return data_.size() - offset_; }
    [[nodiscard]] std::size_t Offset() const noexcept { return offset_; }

    [[nodiscard]] std::expected<std::span<const std::byte>, CookedContainerError>
    ReadSpan(const std::size_t count) noexcept
    {
        if (count > Remaining())
            return std::unexpected(Error(CookedContainerErrorCode::TruncatedInput));
        const auto view = data_.subspan(offset_, count);
        offset_ += count;
        return view;
    }

    [[nodiscard]] std::expected<std::uint8_t, CookedContainerError> ReadU8() noexcept
    {
        auto raw = ReadSpan(1U);
        if (!raw)
            return std::unexpected(raw.error());
        return std::to_integer<std::uint8_t>((*raw)[0U]);
    }

    [[nodiscard]] std::expected<std::int16_t, CookedContainerError> ReadI16() noexcept
    {
        auto raw = ReadSpan(2U);
        if (!raw)
            return std::unexpected(raw.error());
        const std::uint16_t bits =
            static_cast<std::uint16_t>(std::to_integer<std::uint8_t>((*raw)[0U])) |
            static_cast<std::uint16_t>(
                static_cast<std::uint16_t>(std::to_integer<std::uint8_t>((*raw)[1U])) << 8U);
        return std::bit_cast<std::int16_t>(bits);
    }

    [[nodiscard]] std::expected<std::uint32_t, CookedContainerError> ReadU32() noexcept
    {
        auto raw = ReadSpan(4U);
        if (!raw)
            return std::unexpected(raw.error());
        return static_cast<std::uint32_t>(std::to_integer<std::uint8_t>((*raw)[0U])) |
               (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>((*raw)[1U])) << 8U) |
               (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>((*raw)[2U])) << 16U) |
               (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>((*raw)[3U])) << 24U);
    }

    [[nodiscard]] std::expected<std::uint64_t, CookedContainerError> ReadU64() noexcept
    {
        auto raw = ReadSpan(8U);
        if (!raw)
            return std::unexpected(raw.error());
        std::uint64_t value = 0U;
        for (std::size_t i = 0U; i < 8U; ++i)
        {
            value |= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>((*raw)[i]))
                     << (i * 8U);
        }
        return value;
    }

    [[nodiscard]] std::expected<float, CookedContainerError> ReadFiniteFloat() noexcept
    {
        auto bits = ReadU32();
        if (!bits)
            return std::unexpected(bits.error());
        const float value = std::bit_cast<float>(*bits);
        if (!std::isfinite(value))
            return std::unexpected(Error(CookedContainerErrorCode::NonFiniteValue));
        return value;
    }

    [[nodiscard]] std::expected<Float3IR, CookedContainerError> ReadFloat3() noexcept
    {
        auto x = ReadFiniteFloat();
        if (!x)
            return std::unexpected(x.error());
        auto y = ReadFiniteFloat();
        if (!y)
            return std::unexpected(y.error());
        auto z = ReadFiniteFloat();
        if (!z)
            return std::unexpected(z.error());
        return Float3IR{.x = *x, .y = *y, .z = *z};
    }

    [[nodiscard]] std::expected<Bounds3IR, CookedContainerError> ReadBounds3() noexcept
    {
        auto minimum = ReadFloat3();
        if (!minimum)
            return std::unexpected(minimum.error());
        auto maximum = ReadFloat3();
        if (!maximum)
            return std::unexpected(maximum.error());
        return Bounds3IR{.minimum = *minimum, .maximum = *maximum};
    }

    [[nodiscard]] std::expected<std::string, CookedContainerError> ReadString(
        const std::uint32_t max_string_bytes)
    {
        auto length = ReadU32();
        if (!length)
            return std::unexpected(length.error());
        if (*length > max_string_bytes)
            return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
        auto raw = ReadSpan(*length);
        if (!raw)
            return std::unexpected(raw.error());
        return std::string(reinterpret_cast<const char*>(raw->data()), raw->size());
    }

private:
    std::span<const std::byte> data_;
    std::size_t offset_ = 0U;
};

[[nodiscard]] std::expected<void, CookedContainerError> CheckVectorReserve(
    const std::uint32_t count, const std::uint32_t max_elements,
    const ByteReader& reader, const std::uint64_t min_wire_bytes_per_element) noexcept
{
    if (count > max_elements)
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
    if (static_cast<std::uint64_t>(count) >
        static_cast<std::uint64_t>(reader.Remaining()) / min_wire_bytes_per_element)
    {
        return std::unexpected(Error(CookedContainerErrorCode::TruncatedInput));
    }
    return {};
}

// ============================================================================
// Per-IR encoders & decoders
// ============================================================================
[[nodiscard]] std::expected<void, CookedContainerError> ValidateSpatialRef(
    const SpatialElementRefIR& ref, const std::size_t node_count,
    const std::size_t leaf_count) noexcept
{
    if (ref.kind == SpatialElementKind::Node)
    {
        if (ref.index >= node_count)
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        return {};
    }
    if (ref.kind == SpatialElementKind::Leaf)
    {
        if (ref.index >= leaf_count)
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        return {};
    }
    return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
}

[[nodiscard]] std::expected<void, CookedContainerError> EncodeSpatialMesh(
    const SpatialMeshIR& mesh, const CookedContainerLimits& limits, ByteWriter& writer)
{
    if (mesh.vertices.size() > limits.maximum_elements_per_vector ||
        mesh.triangles.size() > limits.maximum_elements_per_vector ||
        mesh.leaf_triangle_references.size() > limits.maximum_elements_per_vector ||
        mesh.nodes.size() > limits.maximum_elements_per_vector ||
        mesh.leaves.size() > limits.maximum_elements_per_vector)
    {
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
    }

    if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(mesh.vertices.size())); !ok)
        return ok;
    for (const Float3IR& vertex : mesh.vertices)
    {
        if (auto ok = writer.WriteFloat3(vertex); !ok)
            return ok;
    }

    if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(mesh.triangles.size())); !ok)
        return ok;
    for (const SpatialTriangleIR& triangle : mesh.triangles)
    {
        for (const std::uint32_t idx : triangle.vertex_indices)
        {
            if (idx >= mesh.vertices.size())
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            if (auto ok = writer.WriteU32(idx); !ok)
                return ok;
        }
    }

    if (auto ok = writer.WriteU32(
            static_cast<std::uint32_t>(mesh.leaf_triangle_references.size()));
        !ok)
        return ok;
    for (const std::uint32_t tri_ref : mesh.leaf_triangle_references)
    {
        if (tri_ref >= mesh.triangles.size())
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (auto ok = writer.WriteU32(tri_ref); !ok)
            return ok;
    }

    if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(mesh.nodes.size())); !ok)
        return ok;
    for (const SpatialNodeIR& node : mesh.nodes)
    {
        if (auto ok = writer.WriteBounds3(node.bounds); !ok)
            return ok;
        std::uint8_t mask = 0U;
        for (std::size_t c = 0U; c < node.children.size(); ++c)
        {
            if (node.children[c].has_value())
                mask |= static_cast<std::uint8_t>(1U << c);
        }
        if (auto ok = writer.WriteU8(mask); !ok)
            return ok;
        for (const auto& child : node.children)
        {
            if (!child.has_value())
                continue;
            if (auto valid = ValidateSpatialRef(*child, mesh.nodes.size(), mesh.leaves.size());
                !valid)
                return valid;
            if (auto ok = writer.WriteU8(static_cast<std::uint8_t>(child->kind)); !ok)
                return ok;
            if (auto ok = writer.WriteU32(child->index); !ok)
                return ok;
        }
    }

    if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(mesh.leaves.size())); !ok)
        return ok;
    for (const SpatialLeafIR& leaf : mesh.leaves)
    {
        if (auto ok = writer.WriteBounds3(leaf.bounds); !ok)
            return ok;
        const std::uint64_t end =
            static_cast<std::uint64_t>(leaf.first_triangle_reference) +
            static_cast<std::uint64_t>(leaf.triangle_reference_count);
        if (end > mesh.leaf_triangle_references.size())
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (auto ok = writer.WriteU32(leaf.first_triangle_reference); !ok)
            return ok;
        if (auto ok = writer.WriteU32(leaf.triangle_reference_count); !ok)
            return ok;
    }

    if (mesh.root.has_value())
    {
        if (auto valid = ValidateSpatialRef(*mesh.root, mesh.nodes.size(), mesh.leaves.size());
            !valid)
            return valid;
        if (auto ok = writer.WriteU8(1U); !ok)
            return ok;
        if (auto ok = writer.WriteU8(static_cast<std::uint8_t>(mesh.root->kind)); !ok)
            return ok;
        return writer.WriteU32(mesh.root->index);
    }
    return writer.WriteU8(0U);
}

[[nodiscard]] std::expected<SpatialMeshIR, CookedContainerError> DecodeSpatialMesh(
    ByteReader& reader, const CookedContainerLimits& limits)
{
    SpatialMeshIR mesh;
    auto vertex_count = reader.ReadU32();
    if (!vertex_count)
        return std::unexpected(vertex_count.error());
    if (auto ok = CheckVectorReserve(*vertex_count, limits.maximum_elements_per_vector, reader, 12ULL); !ok)
        return std::unexpected(ok.error());
    mesh.vertices.reserve(*vertex_count);
    for (std::uint32_t i = 0U; i < *vertex_count; ++i)
    {
        auto vertex = reader.ReadFloat3();
        if (!vertex)
            return std::unexpected(vertex.error());
        mesh.vertices.push_back(*vertex);
    }

    auto triangle_count = reader.ReadU32();
    if (!triangle_count)
        return std::unexpected(triangle_count.error());
    if (auto ok = CheckVectorReserve(*triangle_count, limits.maximum_elements_per_vector, reader, 12ULL); !ok)
        return std::unexpected(ok.error());
    mesh.triangles.reserve(*triangle_count);
    for (std::uint32_t i = 0U; i < *triangle_count; ++i)
    {
        SpatialTriangleIR triangle;
        for (std::uint32_t& idx : triangle.vertex_indices)
        {
            auto read = reader.ReadU32();
            if (!read)
                return std::unexpected(read.error());
            if (*read >= mesh.vertices.size())
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            idx = *read;
        }
        mesh.triangles.push_back(triangle);
    }

    auto leaf_ref_count = reader.ReadU32();
    if (!leaf_ref_count)
        return std::unexpected(leaf_ref_count.error());
    if (auto ok = CheckVectorReserve(*leaf_ref_count, limits.maximum_elements_per_vector, reader, 4ULL); !ok)
        return std::unexpected(ok.error());
    mesh.leaf_triangle_references.reserve(*leaf_ref_count);
    for (std::uint32_t i = 0U; i < *leaf_ref_count; ++i)
    {
        auto ref = reader.ReadU32();
        if (!ref)
            return std::unexpected(ref.error());
        if (*ref >= mesh.triangles.size())
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        mesh.leaf_triangle_references.push_back(*ref);
    }

    auto node_count = reader.ReadU32();
    if (!node_count)
        return std::unexpected(node_count.error());
    if (auto ok = CheckVectorReserve(*node_count, limits.maximum_elements_per_vector, reader, 25ULL); !ok)
        return std::unexpected(ok.error());
    mesh.nodes.reserve(*node_count);
    for (std::uint32_t i = 0U; i < *node_count; ++i)
    {
        SpatialNodeIR node;
        auto bounds = reader.ReadBounds3();
        if (!bounds)
            return std::unexpected(bounds.error());
        node.bounds = *bounds;
        auto mask = reader.ReadU8();
        if (!mask)
            return std::unexpected(mask.error());
        for (std::size_t c = 0U; c < node.children.size(); ++c)
        {
            if ((*mask & static_cast<std::uint8_t>(1U << c)) == 0U)
                continue;
            auto kind_byte = reader.ReadU8();
            if (!kind_byte)
                return std::unexpected(kind_byte.error());
            if (*kind_byte > 1U)
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            auto idx = reader.ReadU32();
            if (!idx)
                return std::unexpected(idx.error());
            node.children[c] = SpatialElementRefIR{
                .kind = static_cast<SpatialElementKind>(*kind_byte),
                .index = *idx,
            };
        }
        mesh.nodes.push_back(node);
    }

    auto leaf_count = reader.ReadU32();
    if (!leaf_count)
        return std::unexpected(leaf_count.error());
    if (auto ok = CheckVectorReserve(*leaf_count, limits.maximum_elements_per_vector, reader, 32ULL); !ok)
        return std::unexpected(ok.error());
    mesh.leaves.reserve(*leaf_count);
    for (std::uint32_t i = 0U; i < *leaf_count; ++i)
    {
        auto bounds = reader.ReadBounds3();
        if (!bounds)
            return std::unexpected(bounds.error());
        auto first = reader.ReadU32();
        if (!first)
            return std::unexpected(first.error());
        auto count = reader.ReadU32();
        if (!count)
            return std::unexpected(count.error());
        const std::uint64_t end =
            static_cast<std::uint64_t>(*first) + static_cast<std::uint64_t>(*count);
        if (end > mesh.leaf_triangle_references.size())
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        mesh.leaves.push_back(SpatialLeafIR{
            .bounds = *bounds,
            .first_triangle_reference = *first,
            .triangle_reference_count = *count,
        });
    }

    // Now that both node_count and leaf_count are known, validate every child reference.
    for (const SpatialNodeIR& node : mesh.nodes)
    {
        for (const auto& child : node.children)
        {
            if (!child.has_value())
                continue;
            if (auto valid = ValidateSpatialRef(*child, mesh.nodes.size(), mesh.leaves.size());
                !valid)
                return std::unexpected(valid.error());
        }
    }

    auto has_root = reader.ReadU8();
    if (!has_root)
        return std::unexpected(has_root.error());
    if (*has_root > 1U)
        return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
    if (*has_root == 1U)
    {
        auto kind_byte = reader.ReadU8();
        if (!kind_byte)
            return std::unexpected(kind_byte.error());
        if (*kind_byte > 1U)
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        auto idx = reader.ReadU32();
        if (!idx)
            return std::unexpected(idx.error());
        SpatialElementRefIR root{
            .kind = static_cast<SpatialElementKind>(*kind_byte),
            .index = *idx,
        };
        if (auto valid = ValidateSpatialRef(root, mesh.nodes.size(), mesh.leaves.size());
            !valid)
            return std::unexpected(valid.error());
        mesh.root = root;
    }
    return mesh;
}

[[nodiscard]] std::expected<void, CookedContainerError> EncodeMaterialCatalog(
    const MaterialCatalogIR& catalog, const CookedContainerLimits& limits, ByteWriter& writer)
{
    if (catalog.names.size() > limits.maximum_elements_per_vector ||
        catalog.materials.size() > limits.maximum_elements_per_vector)
    {
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
    }

    if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(catalog.names.size())); !ok)
        return ok;
    for (const std::string& name : catalog.names)
    {
        if (auto ok = writer.WriteString(name, limits.maximum_string_bytes); !ok)
            return ok;
    }

    if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(catalog.materials.size())); !ok)
        return ok;
    for (const MaterialCatalogEntryIR& entry : catalog.materials)
    {
        if (entry.name_count > entry.name_indices.size())
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (auto ok = writer.WriteU8(entry.name_count); !ok)
            return ok;
        for (std::size_t i = 0U; i < entry.name_indices.size(); ++i)
        {
            if (i < entry.name_count)
            {
                if (entry.name_indices[i] >= catalog.names.size())
                    return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            }
            else if (entry.name_indices[i] != 0U)
            {
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            }
            if (auto ok = writer.WriteU32(entry.name_indices[i]); !ok)
                return ok;
        }
    }
    return {};
}

[[nodiscard]] std::expected<MaterialCatalogIR, CookedContainerError> DecodeMaterialCatalog(
    ByteReader& reader, const CookedContainerLimits& limits)
{
    MaterialCatalogIR catalog;
    auto name_count = reader.ReadU32();
    if (!name_count)
        return std::unexpected(name_count.error());
    if (auto ok = CheckVectorReserve(*name_count, limits.maximum_elements_per_vector, reader, 4ULL); !ok)
        return std::unexpected(ok.error());
    catalog.names.reserve(*name_count);
    for (std::uint32_t i = 0U; i < *name_count; ++i)
    {
        auto name = reader.ReadString(limits.maximum_string_bytes);
        if (!name)
            return std::unexpected(name.error());
        catalog.names.push_back(std::move(*name));
    }

    auto material_count = reader.ReadU32();
    if (!material_count)
        return std::unexpected(material_count.error());
    if (auto ok = CheckVectorReserve(*material_count, limits.maximum_elements_per_vector, reader, 13ULL); !ok)
        return std::unexpected(ok.error());
    catalog.materials.reserve(*material_count);
    for (std::uint32_t i = 0U; i < *material_count; ++i)
    {
        MaterialCatalogEntryIR entry;
        auto count = reader.ReadU8();
        if (!count)
            return std::unexpected(count.error());
        if (*count > entry.name_indices.size())
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        entry.name_count = *count;
        for (std::size_t slot = 0U; slot < entry.name_indices.size(); ++slot)
        {
            auto idx = reader.ReadU32();
            if (!idx)
                return std::unexpected(idx.error());
            if (slot < entry.name_count)
            {
                if (*idx >= catalog.names.size())
                    return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            }
            else if (*idx != 0U)
            {
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            }
            entry.name_indices[slot] = *idx;
        }
        catalog.materials.push_back(entry);
    }
    return catalog;
}

[[nodiscard]] bool IsValidSampleEncoding(const std::uint8_t value) noexcept
{
    return value <= static_cast<std::uint8_t>(TextureSampleEncoding::Packed32);
}

[[nodiscard]] bool IsValidTransferEncoding(const std::uint8_t value) noexcept
{
    return value <= static_cast<std::uint8_t>(TextureTransferElementEncoding::Packed32);
}

[[nodiscard]] std::expected<void, CookedContainerError> EncodeTextureStorage(
    const TextureStorageIR& texture, const CookedContainerLimits& limits, ByteWriter& writer)
{
    if (!IsValidSampleEncoding(static_cast<std::uint8_t>(texture.sample_encoding)))
        return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
    if (texture.blocks.size() > limits.maximum_elements_per_vector)
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));

    if (auto ok = writer.WriteU32(texture.width); !ok)
        return ok;
    if (auto ok = writer.WriteU32(texture.height); !ok)
        return ok;
    if (auto ok = writer.WriteU8(static_cast<std::uint8_t>(texture.sample_encoding)); !ok)
        return ok;
    if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(texture.blocks.size())); !ok)
        return ok;

    for (const TextureStorageBlockIR& block : texture.blocks)
    {
        if (block.planes.size() > limits.maximum_elements_per_vector)
            return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
        if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(block.planes.size())); !ok)
            return ok;
        for (const TextureStoragePlaneIR& plane : block.planes)
        {
            if (!IsValidTransferEncoding(static_cast<std::uint8_t>(plane.element_encoding)))
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            if (static_cast<std::uint64_t>(plane.bytes.size()) > limits.maximum_payload_bytes ||
                plane.bytes.size() > std::numeric_limits<std::uint32_t>::max())
                return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
            if (auto ok = writer.WriteU32(plane.width); !ok)
                return ok;
            if (auto ok = writer.WriteU32(plane.height); !ok)
                return ok;
            if (auto ok = writer.WriteU8(static_cast<std::uint8_t>(plane.element_encoding)); !ok)
                return ok;
            if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(plane.bytes.size())); !ok)
                return ok;
            if (auto ok = writer.WriteBytes(plane.bytes); !ok)
                return ok;
        }
        if (block.palette.has_value())
        {
            const TexturePaletteStorageIR& palette = *block.palette;
            if (palette.entries.size() > limits.maximum_elements_per_vector)
                return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
            if (auto ok = writer.WriteU8(1U); !ok)
                return ok;
            if (auto ok = writer.WriteU32(palette.width); !ok)
                return ok;
            if (auto ok = writer.WriteU32(palette.height); !ok)
                return ok;
            if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(palette.entries.size())); !ok)
                return ok;
            for (const auto& entry : palette.entries)
            {
                if (auto ok = writer.WriteBytes(entry); !ok)
                    return ok;
            }
        }
        else
        {
            if (auto ok = writer.WriteU8(0U); !ok)
                return ok;
        }
    }
    return {};
}

[[nodiscard]] std::expected<TextureStorageIR, CookedContainerError> DecodeTextureStorage(
    ByteReader& reader, const CookedContainerLimits& limits)
{
    TextureStorageIR texture;
    auto width = reader.ReadU32();
    if (!width)
        return std::unexpected(width.error());
    auto height = reader.ReadU32();
    if (!height)
        return std::unexpected(height.error());
    auto encoding = reader.ReadU8();
    if (!encoding)
        return std::unexpected(encoding.error());
    if (!IsValidSampleEncoding(*encoding))
        return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
    texture.width = *width;
    texture.height = *height;
    texture.sample_encoding = static_cast<TextureSampleEncoding>(*encoding);

    auto block_count = reader.ReadU32();
    if (!block_count)
        return std::unexpected(block_count.error());
    if (auto ok = CheckVectorReserve(*block_count, limits.maximum_elements_per_vector, reader, 5ULL); !ok)
        return std::unexpected(ok.error());
    texture.blocks.reserve(*block_count);
    for (std::uint32_t b = 0U; b < *block_count; ++b)
    {
        TextureStorageBlockIR block;
        auto plane_count = reader.ReadU32();
        if (!plane_count)
            return std::unexpected(plane_count.error());
        if (auto ok = CheckVectorReserve(*plane_count, limits.maximum_elements_per_vector, reader, 13ULL); !ok)
            return std::unexpected(ok.error());
        block.planes.reserve(*plane_count);
        for (std::uint32_t p = 0U; p < *plane_count; ++p)
        {
            auto pw = reader.ReadU32();
            if (!pw)
                return std::unexpected(pw.error());
            auto ph = reader.ReadU32();
            if (!ph)
                return std::unexpected(ph.error());
            auto pe = reader.ReadU8();
            if (!pe)
                return std::unexpected(pe.error());
            if (!IsValidTransferEncoding(*pe))
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            auto byte_count = reader.ReadU32();
            if (!byte_count)
                return std::unexpected(byte_count.error());
            if (static_cast<std::uint64_t>(*byte_count) > limits.maximum_payload_bytes)
                return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
            auto raw = reader.ReadSpan(*byte_count);
            if (!raw)
                return std::unexpected(raw.error());
            block.planes.push_back(TextureStoragePlaneIR{
                .width = *pw,
                .height = *ph,
                .element_encoding = static_cast<TextureTransferElementEncoding>(*pe),
                .bytes = std::vector<std::byte>(raw->begin(), raw->end()),
            });
        }
        auto has_palette = reader.ReadU8();
        if (!has_palette)
            return std::unexpected(has_palette.error());
        if (*has_palette > 1U)
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (*has_palette == 1U)
        {
            TexturePaletteStorageIR palette;
            auto pw = reader.ReadU32();
            if (!pw)
                return std::unexpected(pw.error());
            auto ph = reader.ReadU32();
            if (!ph)
                return std::unexpected(ph.error());
            auto entry_count = reader.ReadU32();
            if (!entry_count)
                return std::unexpected(entry_count.error());
            if (auto ok = CheckVectorReserve(*entry_count, limits.maximum_elements_per_vector, reader, 4ULL); !ok)
                return std::unexpected(ok.error());
            palette.width = *pw;
            palette.height = *ph;
            palette.entries.reserve(*entry_count);
            for (std::uint32_t e = 0U; e < *entry_count; ++e)
            {
                auto raw = reader.ReadSpan(4U);
                if (!raw)
                    return std::unexpected(raw.error());
                palette.entries.push_back(std::array<std::byte, 4>{
                    (*raw)[0U], (*raw)[1U], (*raw)[2U], (*raw)[3U]});
            }
            block.palette = std::move(palette);
        }
        texture.blocks.push_back(std::move(block));
    }
    return texture;
}

[[nodiscard]] std::expected<void, CookedContainerError> EncodeMonoPcm16(
    const MonoPcm16IR& audio, const CookedContainerLimits& limits, ByteWriter& writer)
{
    if (audio.samples.size() > limits.maximum_elements_per_vector ||
        audio.source_frames.size() > limits.maximum_elements_per_vector)
    {
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
    }
    if (auto ok = writer.WriteU32(audio.sample_rate_hz); !ok)
        return ok;
    if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(audio.samples.size())); !ok)
        return ok;
    for (const std::int16_t sample : audio.samples)
    {
        if (auto ok = writer.WriteI16(sample); !ok)
            return ok;
    }
    if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(audio.source_frames.size())); !ok)
        return ok;
    for (const AudioSourceFrameIR& frame : audio.source_frames)
    {
        if (frame.sample_offset > audio.samples.size())
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (auto ok = writer.WriteU64(frame.sample_offset); !ok)
            return ok;
        if (auto ok = writer.WriteU8(frame.source_flags); !ok)
            return ok;
    }
    return {};
}

[[nodiscard]] std::expected<MonoPcm16IR, CookedContainerError> DecodeMonoPcm16(
    ByteReader& reader, const CookedContainerLimits& limits)
{
    MonoPcm16IR audio;
    auto rate = reader.ReadU32();
    if (!rate)
        return std::unexpected(rate.error());
    audio.sample_rate_hz = *rate;

    auto sample_count = reader.ReadU32();
    if (!sample_count)
        return std::unexpected(sample_count.error());
    if (auto ok = CheckVectorReserve(*sample_count, limits.maximum_elements_per_vector, reader, 2ULL); !ok)
        return std::unexpected(ok.error());
    audio.samples.reserve(*sample_count);
    for (std::uint32_t i = 0U; i < *sample_count; ++i)
    {
        auto sample = reader.ReadI16();
        if (!sample)
            return std::unexpected(sample.error());
        audio.samples.push_back(*sample);
    }

    auto frame_count = reader.ReadU32();
    if (!frame_count)
        return std::unexpected(frame_count.error());
    if (auto ok = CheckVectorReserve(*frame_count, limits.maximum_elements_per_vector, reader, 9ULL); !ok)
        return std::unexpected(ok.error());
    audio.source_frames.reserve(*frame_count);
    for (std::uint32_t i = 0U; i < *frame_count; ++i)
    {
        auto offset = reader.ReadU64();
        if (!offset)
            return std::unexpected(offset.error());
        if (*offset > audio.samples.size())
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        auto flags = reader.ReadU8();
        if (!flags)
            return std::unexpected(flags.error());
        audio.source_frames.push_back(AudioSourceFrameIR{
            .sample_offset = *offset,
            .source_flags = *flags,
        });
    }
    return audio;
}

[[nodiscard]] std::expected<void, CookedContainerError> EncodeModel(
    const ModelIR& model, const CookedContainerLimits& limits, ByteWriter& writer)
{
    if (model.mesh.positions.size() > limits.maximum_elements_per_vector ||
        model.mesh.triangle_indices.size() > limits.maximum_elements_per_vector)
    {
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
    }
    if (model.mesh.triangle_indices.size() % 3U != 0U)
        return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));

    if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(model.mesh.positions.size())); !ok)
        return ok;
    for (const Float3IR& pos : model.mesh.positions)
    {
        if (auto ok = writer.WriteFloat3(pos); !ok)
            return ok;
    }

    if (auto ok = writer.WriteU32(
            static_cast<std::uint32_t>(model.mesh.triangle_indices.size()));
        !ok)
        return ok;
    for (const std::uint32_t idx : model.mesh.triangle_indices)
    {
        if (idx >= model.mesh.positions.size())
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (auto ok = writer.WriteU32(idx); !ok)
            return ok;
    }

    std::size_t joint_count = 0U;
    if (model.skeleton.has_value())
    {
        joint_count = model.skeleton->joints.size();
        if (joint_count > kMaximumSkeletonJoints ||
            joint_count > limits.maximum_elements_per_vector)
            return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
        if (auto ok = writer.WriteU8(1U); !ok)
            return ok;
        if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(joint_count)); !ok)
            return ok;
        for (std::size_t j = 0U; j < joint_count; ++j)
        {
            const JointIR& joint = model.skeleton->joints[j];
            if (auto ok = writer.WriteString(joint.name, limits.maximum_string_bytes); !ok)
                return ok;
            if (joint.parent_index.has_value())
            {
                if (*joint.parent_index >= j)
                    return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
                if (auto ok = writer.WriteU8(1U); !ok)
                    return ok;
                if (auto ok = writer.WriteU32(*joint.parent_index); !ok)
                    return ok;
            }
            else
            {
                if (auto ok = writer.WriteU8(0U); !ok)
                    return ok;
            }
            for (const float element : joint.local_bind_transform.row_major)
            {
                if (auto ok = writer.WriteFiniteFloat(element); !ok)
                    return ok;
            }
        }
    }
    else
    {
        if (auto ok = writer.WriteU8(0U); !ok)
            return ok;
    }

    if (model.skin_influences.has_value())
    {
        if (!model.skeleton.has_value())
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (model.skin_influences->size() != model.mesh.positions.size())
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (auto ok = writer.WriteU8(1U); !ok)
            return ok;
        if (auto ok = writer.WriteU32(
                static_cast<std::uint32_t>(model.skin_influences->size()));
            !ok)
            return ok;
        for (const SkinInfluenceIR& skin : *model.skin_influences)
        {
            if (skin.used_influences > kMaximumSkinInfluencesPerVertex)
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            if (auto ok = writer.WriteU8(skin.used_influences); !ok)
                return ok;
            for (std::size_t s = 0U; s < kMaximumSkinInfluencesPerVertex; ++s)
            {
                if (!std::isfinite(skin.weights[s]))
                    return std::unexpected(Error(CookedContainerErrorCode::NonFiniteValue));
                if (s < skin.used_influences)
                {
                    if (skin.joint_indices[s] >= joint_count || skin.weights[s] < 0.0F)
                        return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
                }
                else
                {
                    if (skin.joint_indices[s] != 0U || skin.weights[s] != 0.0F ||
                        std::signbit(skin.weights[s]))
                    {
                        return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
                    }
                }
                if (auto ok = writer.WriteU32(skin.joint_indices[s]); !ok)
                    return ok;
                if (auto ok = writer.WriteFiniteFloat(skin.weights[s]); !ok)
                    return ok;
            }
        }
    }
    else
    {
        if (auto ok = writer.WriteU8(0U); !ok)
            return ok;
    }
    return {};
}

[[nodiscard]] std::expected<ModelIR, CookedContainerError> DecodeModel(
    ByteReader& reader, const CookedContainerLimits& limits)
{
    ModelIR model;
    auto position_count = reader.ReadU32();
    if (!position_count)
        return std::unexpected(position_count.error());
    if (auto ok = CheckVectorReserve(*position_count, limits.maximum_elements_per_vector, reader, 12ULL); !ok)
        return std::unexpected(ok.error());
    model.mesh.positions.reserve(*position_count);
    for (std::uint32_t i = 0U; i < *position_count; ++i)
    {
        auto pos = reader.ReadFloat3();
        if (!pos)
            return std::unexpected(pos.error());
        model.mesh.positions.push_back(*pos);
    }

    auto index_count = reader.ReadU32();
    if (!index_count)
        return std::unexpected(index_count.error());
    if (*index_count > limits.maximum_elements_per_vector)
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
    if (*index_count % 3U != 0U)
        return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
    if (static_cast<std::uint64_t>(*index_count) >
        static_cast<std::uint64_t>(reader.Remaining()) / 4ULL)
    {
        return std::unexpected(Error(CookedContainerErrorCode::TruncatedInput));
    }
    model.mesh.triangle_indices.reserve(*index_count);
    for (std::uint32_t i = 0U; i < *index_count; ++i)
    {
        auto idx = reader.ReadU32();
        if (!idx)
            return std::unexpected(idx.error());
        if (*idx >= model.mesh.positions.size())
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        model.mesh.triangle_indices.push_back(*idx);
    }

    auto has_skeleton = reader.ReadU8();
    if (!has_skeleton)
        return std::unexpected(has_skeleton.error());
    if (*has_skeleton > 1U)
        return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
    if (*has_skeleton == 1U)
    {
        SkeletonIR skeleton;
        auto joint_count = reader.ReadU32();
        if (!joint_count)
            return std::unexpected(joint_count.error());
        const std::uint32_t max_joints =
            std::min<std::uint32_t>(kMaximumSkeletonJoints, limits.maximum_elements_per_vector);
        if (auto ok = CheckVectorReserve(*joint_count, max_joints, reader, 69ULL); !ok)
            return std::unexpected(ok.error());
        skeleton.joints.reserve(*joint_count);
        for (std::uint32_t j = 0U; j < *joint_count; ++j)
        {
            JointIR joint;
            auto name = reader.ReadString(limits.maximum_string_bytes);
            if (!name)
                return std::unexpected(name.error());
            joint.name = std::move(*name);
            auto has_parent = reader.ReadU8();
            if (!has_parent)
                return std::unexpected(has_parent.error());
            if (*has_parent > 1U)
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            if (*has_parent == 1U)
            {
                auto parent = reader.ReadU32();
                if (!parent)
                    return std::unexpected(parent.error());
                if (*parent >= j)
                    return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
                joint.parent_index = *parent;
            }
            for (float& element : joint.local_bind_transform.row_major)
            {
                auto val = reader.ReadFiniteFloat();
                if (!val)
                    return std::unexpected(val.error());
                element = *val;
            }
            skeleton.joints.push_back(std::move(joint));
        }
        model.skeleton = std::move(skeleton);
    }

    auto has_skin = reader.ReadU8();
    if (!has_skin)
        return std::unexpected(has_skin.error());
    if (*has_skin > 1U)
        return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
    if (*has_skin == 1U)
    {
        if (!model.skeleton.has_value())
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        auto influence_count = reader.ReadU32();
        if (!influence_count)
            return std::unexpected(influence_count.error());
        if (*influence_count != model.mesh.positions.size())
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (static_cast<std::uint64_t>(*influence_count) >
            static_cast<std::uint64_t>(reader.Remaining()) / 33ULL)
        {
            return std::unexpected(Error(CookedContainerErrorCode::TruncatedInput));
        }
        std::vector<SkinInfluenceIR> influences;
        influences.reserve(*influence_count);
        for (std::uint32_t i = 0U; i < *influence_count; ++i)
        {
            SkinInfluenceIR skin;
            auto used = reader.ReadU8();
            if (!used)
                return std::unexpected(used.error());
            if (*used > kMaximumSkinInfluencesPerVertex)
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            skin.used_influences = *used;
            for (std::size_t s = 0U; s < kMaximumSkinInfluencesPerVertex; ++s)
            {
                auto joint_idx = reader.ReadU32();
                if (!joint_idx)
                    return std::unexpected(joint_idx.error());
                auto weight = reader.ReadFiniteFloat();
                if (!weight)
                    return std::unexpected(weight.error());
                if (s < skin.used_influences)
                {
                    if (*joint_idx >= model.skeleton->joints.size() || *weight < 0.0F)
                    {
                        return std::unexpected(
                            Error(CookedContainerErrorCode::InvalidSemanticData));
                    }
                }
                else if (*joint_idx != 0U || *weight != 0.0F || std::signbit(*weight))
                {
                    return std::unexpected(
                        Error(CookedContainerErrorCode::InvalidSemanticData));
                }
                skin.joint_indices[s] = *joint_idx;
                skin.weights[s] = *weight;
            }
            influences.push_back(skin);
        }
        model.skin_influences = std::move(influences);
    }
    return model;
}

[[nodiscard]] bool IsUnitQuaternionXYZW(const std::array<float, 4>& q) noexcept
{
    for (const float v : q)
    {
        if (!std::isfinite(v))
            return false;
    }
    const double x = static_cast<double>(q[0U]);
    const double y = static_cast<double>(q[1U]);
    const double z = static_cast<double>(q[2U]);
    const double w = static_cast<double>(q[3U]);
    const double norm_sq = x * x + y * y + z * z + w * w;
    if (!(norm_sq > 0.0) || !std::isfinite(norm_sq))
        return false;
    const double norm = std::sqrt(norm_sq);
    return std::fabs(norm - 1.0) <= static_cast<double>(kCookedAnimationMaxQuaternionNormDeviation);
}

[[nodiscard]] std::expected<void, CookedContainerError> EncodeAnimationClip(
    const CookedAnimationClipIR& clip, const CookedContainerLimits& limits, ByteWriter& writer)
{
    if (!std::isfinite(clip.duration_seconds))
        return std::unexpected(Error(CookedContainerErrorCode::NonFiniteValue));
    if (clip.duration_seconds < 0.0F ||
        clip.duration_seconds > kCookedAnimationMaxDurationSeconds)
    {
        return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
    }
    if (clip.joint_count > kMaximumSkeletonJoints ||
        clip.joint_count > limits.maximum_elements_per_vector)
    {
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
    }
    if (clip.tracks.size() > kMaximumSkeletonJoints ||
        clip.tracks.size() > limits.maximum_elements_per_vector)
    {
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
    }
    if (clip.tracks.size() > clip.joint_count)
        return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));

    if (auto ok = writer.WriteString(clip.clip_name, limits.maximum_string_bytes); !ok)
        return ok;
    if (auto ok = writer.WriteFiniteFloat(clip.duration_seconds); !ok)
        return ok;
    if (auto ok = writer.WriteU8(clip.looping ? 1U : 0U); !ok)
        return ok;
    if (auto ok = writer.WriteU32(clip.joint_count); !ok)
        return ok;
    if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(clip.tracks.size())); !ok)
        return ok;

    std::array<bool, kMaximumSkeletonJoints> seen_joints{};
    for (const CookedAnimationTrackIR& track : clip.tracks)
    {
        if (track.joint_index >= clip.joint_count)
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (seen_joints[track.joint_index])
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        seen_joints[track.joint_index] = true;

        if (track.keyframes.empty())
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (track.keyframes.size() > kMaximumClipKeyframes ||
            track.keyframes.size() > limits.maximum_elements_per_vector)
        {
            return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
        }

        if (auto ok = writer.WriteU32(track.joint_index); !ok)
            return ok;
        if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(track.keyframes.size())); !ok)
            return ok;

        float prev_time = 0.0F;
        for (std::size_t k = 0U; k < track.keyframes.size(); ++k)
        {
            const CookedAnimationKeyframeIR& kf = track.keyframes[k];
            if (!std::isfinite(kf.time_seconds))
                return std::unexpected(Error(CookedContainerErrorCode::NonFiniteValue));
            if (kf.time_seconds < 0.0F || kf.time_seconds > clip.duration_seconds)
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            if (k > 0U && kf.time_seconds < prev_time)
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            prev_time = kf.time_seconds;

            for (const float v : kf.translation)
            {
                if (!std::isfinite(v))
                    return std::unexpected(Error(CookedContainerErrorCode::NonFiniteValue));
            }
            for (const float v : kf.rotation_xyzw)
            {
                if (!std::isfinite(v))
                    return std::unexpected(Error(CookedContainerErrorCode::NonFiniteValue));
            }
            if (!IsUnitQuaternionXYZW(kf.rotation_xyzw))
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            for (const float v : kf.scale)
            {
                if (!std::isfinite(v))
                    return std::unexpected(Error(CookedContainerErrorCode::NonFiniteValue));
            }

            if (auto ok = writer.WriteFiniteFloat(kf.time_seconds); !ok)
                return ok;
            for (const float v : kf.translation)
            {
                if (auto ok = writer.WriteFiniteFloat(v); !ok)
                    return ok;
            }
            for (const float v : kf.rotation_xyzw)
            {
                if (auto ok = writer.WriteFiniteFloat(v); !ok)
                    return ok;
            }
            for (const float v : kf.scale)
            {
                if (auto ok = writer.WriteFiniteFloat(v); !ok)
                    return ok;
            }
        }
    }
    return {};
}

[[nodiscard]] std::expected<CookedAnimationClipIR, CookedContainerError> DecodeAnimationClip(
    ByteReader& reader, const CookedContainerLimits& limits)
{
    CookedAnimationClipIR clip;
    auto clip_name = reader.ReadString(limits.maximum_string_bytes);
    if (!clip_name)
        return std::unexpected(clip_name.error());
    clip.clip_name = std::move(*clip_name);

    auto duration = reader.ReadFiniteFloat();
    if (!duration)
        return std::unexpected(duration.error());
    if (*duration < 0.0F || *duration > kCookedAnimationMaxDurationSeconds)
        return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
    clip.duration_seconds = *duration;

    auto looping_byte = reader.ReadU8();
    if (!looping_byte)
        return std::unexpected(looping_byte.error());
    if (*looping_byte > 1U)
        return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
    clip.looping = (*looping_byte == 1U);

    auto joint_count = reader.ReadU32();
    if (!joint_count)
        return std::unexpected(joint_count.error());
    if (*joint_count > kMaximumSkeletonJoints ||
        *joint_count > limits.maximum_elements_per_vector)
    {
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
    }
    clip.joint_count = *joint_count;

    auto track_count = reader.ReadU32();
    if (!track_count)
        return std::unexpected(track_count.error());
    const std::uint32_t max_tracks =
        std::min<std::uint32_t>(kMaximumSkeletonJoints, limits.maximum_elements_per_vector);
    // Minimum per-track wire footprint: joint_index(4) + kf_count(4) + 1 keyframe(44) = 52 bytes.
    if (auto ok = CheckVectorReserve(*track_count, max_tracks, reader, 52ULL); !ok)
        return std::unexpected(ok.error());
    if (*track_count > clip.joint_count)
        return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));

    clip.tracks.reserve(*track_count);
    std::array<bool, kMaximumSkeletonJoints> seen_joints{};
    const std::uint32_t max_keyframes =
        std::min<std::uint32_t>(kMaximumClipKeyframes, limits.maximum_elements_per_vector);

    for (std::uint32_t t = 0U; t < *track_count; ++t)
    {
        auto joint_index = reader.ReadU32();
        if (!joint_index)
            return std::unexpected(joint_index.error());
        if (*joint_index >= clip.joint_count || seen_joints[*joint_index])
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        seen_joints[*joint_index] = true;

        auto keyframe_count = reader.ReadU32();
        if (!keyframe_count)
            return std::unexpected(keyframe_count.error());
        if (*keyframe_count == 0U)
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        // Each keyframe is exactly 11 IEEE-754 floats = 44 bytes on the wire.
        if (auto ok = CheckVectorReserve(*keyframe_count, max_keyframes, reader, 44ULL); !ok)
            return std::unexpected(ok.error());

        CookedAnimationTrackIR track;
        track.joint_index = *joint_index;
        track.keyframes.reserve(*keyframe_count);

        float prev_time = 0.0F;
        for (std::uint32_t k = 0U; k < *keyframe_count; ++k)
        {
            CookedAnimationKeyframeIR kf;
            auto time_val = reader.ReadFiniteFloat();
            if (!time_val)
                return std::unexpected(time_val.error());
            if (*time_val < 0.0F || *time_val > clip.duration_seconds)
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            if (k > 0U && *time_val < prev_time)
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            prev_time = *time_val;
            kf.time_seconds = *time_val;

            for (float& v : kf.translation)
            {
                auto read_v = reader.ReadFiniteFloat();
                if (!read_v)
                    return std::unexpected(read_v.error());
                v = *read_v;
            }
            for (float& v : kf.rotation_xyzw)
            {
                auto read_v = reader.ReadFiniteFloat();
                if (!read_v)
                    return std::unexpected(read_v.error());
                v = *read_v;
            }
            if (!IsUnitQuaternionXYZW(kf.rotation_xyzw))
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            for (float& v : kf.scale)
            {
                auto read_v = reader.ReadFiniteFloat();
                if (!read_v)
                    return std::unexpected(read_v.error());
                v = *read_v;
            }
            track.keyframes.push_back(kf);
        }
        clip.tracks.push_back(std::move(track));
    }
    return clip;
}

[[nodiscard]] constexpr bool IsValidCookedCoverHeight(const CookedCoverHeight height) noexcept
{
    switch (height)
    {
    case CookedCoverHeight::Low:
    case CookedCoverHeight::High:
        return true;
    }
    return false;
}

[[nodiscard]] constexpr bool IsValidCookedObjectiveKind(const CookedObjectiveKind kind) noexcept
{
    switch (kind)
    {
    case CookedObjectiveKind::Reach:
    case CookedObjectiveKind::Neutralize:
    case CookedObjectiveKind::Survive:
    case CookedObjectiveKind::Interact:
        return true;
    }
    return false;
}

[[nodiscard]] bool IsValidManifestCoordinate(const float value) noexcept
{
    return std::isfinite(value) && std::fabs(value) <= kCookedSceneManifestMaxCoordinateAbs;
}

[[nodiscard]] bool IsValidManifestFloat3(const Float3IR& v) noexcept
{
    return IsValidManifestCoordinate(v.x) && IsValidManifestCoordinate(v.y) &&
           IsValidManifestCoordinate(v.z);
}

[[nodiscard]] bool InsertUniqueString(std::vector<std::string>& sorted_names,
                                      const std::string_view value)
{
    const auto it = std::lower_bound(sorted_names.begin(), sorted_names.end(), value);
    if (it != sorted_names.end() && *it == value)
        return false;
    sorted_names.emplace(it, value);
    return true;
}

[[nodiscard]] std::expected<void, CookedContainerError> ValidateSceneManifestObjectives(
    const std::span<const CookedSceneObjectiveIR> objectives,
    const CookedContainerLimits& limits)
{
    if (objectives.size() > kCookedSceneManifestMaxObjectives ||
        objectives.size() > limits.maximum_elements_per_vector)
    {
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
    }

    const std::size_t n = objectives.size();
    for (std::size_t i = 0U; i < n; ++i)
    {
        const CookedSceneObjectiveIR& obj = objectives[i];
        if (!IsValidAssetKey(obj.id, limits))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidAssetKey));
        for (std::size_t j = 0U; j < i; ++j)
        {
            if (objectives[j].id == obj.id)
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        }
        if (!IsValidCookedObjectiveKind(obj.kind))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (obj.phase == 0U || obj.phase > kCookedSceneManifestMaxObjectivePhase)
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (!std::isfinite(obj.time_limit_seconds))
            return std::unexpected(Error(CookedContainerErrorCode::NonFiniteValue));
        if (obj.time_limit_seconds < 0.0F ||
            obj.time_limit_seconds > kCookedSceneManifestMaxObjectiveTimeLimitSeconds)
        {
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        }
        if (obj.kind == CookedObjectiveKind::Survive && !(obj.time_limit_seconds > 0.0F))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
    }

    std::array<std::uint8_t, kCookedSceneManifestMaxObjectives> in_degree{};
    std::array<std::uint32_t, kCookedSceneManifestMaxObjectives> dependents_mask{};
    for (std::size_t i = 0U; i < n; ++i)
    {
        const CookedSceneObjectiveIR& obj = objectives[i];
        if (obj.prerequisite_id.empty())
            continue;
        if (!IsValidAssetKey(obj.prerequisite_id, limits))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidAssetKey));
        if (obj.prerequisite_id == obj.id)
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        std::size_t prereq_idx = n;
        for (std::size_t k = 0U; k < n; ++k)
        {
            if (objectives[k].id == obj.prerequisite_id)
            {
                prereq_idx = k;
                break;
            }
        }
        if (prereq_idx == n)
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (obj.required && !objectives[prereq_idx].required)
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (objectives[prereq_idx].phase > obj.phase)
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        dependents_mask[prereq_idx] |= (static_cast<std::uint32_t>(1U) << static_cast<std::uint32_t>(i));
        ++in_degree[i];
    }

    std::array<std::size_t, kCookedSceneManifestMaxObjectives> queue{};
    std::size_t head = 0U;
    std::size_t tail = 0U;
    for (std::size_t i = 0U; i < n; ++i)
    {
        if (in_degree[i] == 0U)
            queue[tail++] = i;
    }
    std::size_t visited = 0U;
    while (head < tail)
    {
        const std::size_t curr = queue[head++];
        ++visited;
        const std::uint32_t deps = dependents_mask[curr];
        for (std::size_t next = 0U; next < n; ++next)
        {
            if ((deps & (static_cast<std::uint32_t>(1U) << static_cast<std::uint32_t>(next))) == 0U)
                continue;
            --in_degree[next];
            if (in_degree[next] == 0U)
                queue[tail++] = next;
        }
    }
    if (visited != n)
        return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
    return {};
}

[[nodiscard]] std::expected<void, CookedContainerError> EncodeSceneManifest(
    const CookedSceneManifestIR& manifest, const CookedContainerLimits& limits, ByteWriter& writer)
{
    if (manifest.triggers.size() > kCookedSceneManifestMaxTriggers ||
        manifest.triggers.size() > limits.maximum_elements_per_vector ||
        manifest.covers.size() > kCookedSceneManifestMaxCovers ||
        manifest.covers.size() > limits.maximum_elements_per_vector ||
        manifest.objectives.size() > kCookedSceneManifestMaxObjectives ||
        manifest.objectives.size() > limits.maximum_elements_per_vector ||
        manifest.patrols.size() > kCookedSceneManifestMaxPatrols ||
        manifest.patrols.size() > limits.maximum_elements_per_vector ||
        manifest.waypoints.size() > kCookedSceneManifestMaxWaypoints ||
        manifest.waypoints.size() > limits.maximum_elements_per_vector)
    {
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
    }

    if (auto ok = writer.WriteU8(manifest.has_spawn ? 1U : 0U); !ok)
        return ok;
    if (manifest.has_spawn)
    {
        if (!std::isfinite(manifest.spawn.x) || !std::isfinite(manifest.spawn.y) ||
            !std::isfinite(manifest.spawn.z))
            return std::unexpected(Error(CookedContainerErrorCode::NonFiniteValue));
        if (!IsValidManifestFloat3(manifest.spawn))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (auto ok = writer.WriteFloat3(manifest.spawn); !ok)
            return ok;
    }

    std::vector<std::string> seen_triggers;
    if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(manifest.triggers.size())); !ok)
        return ok;
    for (const CookedSceneTriggerIR& trig : manifest.triggers)
    {
        if (!IsValidAssetKey(trig.name, limits))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidAssetKey));
        if (!InsertUniqueString(seen_triggers, trig.name))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (!std::isfinite(trig.position.x) || !std::isfinite(trig.position.y) ||
            !std::isfinite(trig.position.z) || !std::isfinite(trig.radius))
            return std::unexpected(Error(CookedContainerErrorCode::NonFiniteValue));
        if (!IsValidManifestFloat3(trig.position) || !(trig.radius > 0.0F) ||
            trig.radius > kCookedSceneManifestMaxCoordinateAbs)
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (auto ok = writer.WriteString(trig.name, limits.maximum_string_bytes); !ok)
            return ok;
        if (auto ok = writer.WriteFloat3(trig.position); !ok)
            return ok;
        if (auto ok = writer.WriteFiniteFloat(trig.radius); !ok)
            return ok;
    }

    std::vector<std::string> seen_covers;
    if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(manifest.covers.size())); !ok)
        return ok;
    for (const CookedSceneCoverIR& cov : manifest.covers)
    {
        if (!IsValidAssetKey(cov.id, limits))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidAssetKey));
        if (!InsertUniqueString(seen_covers, cov.id))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (!IsValidCookedCoverHeight(cov.height))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (!std::isfinite(cov.minimum.x) || !std::isfinite(cov.minimum.y) ||
            !std::isfinite(cov.minimum.z) || !std::isfinite(cov.maximum.x) ||
            !std::isfinite(cov.maximum.y) || !std::isfinite(cov.maximum.z))
            return std::unexpected(Error(CookedContainerErrorCode::NonFiniteValue));
        if (!IsValidManifestFloat3(cov.minimum) || !IsValidManifestFloat3(cov.maximum) ||
            !(cov.minimum.x < cov.maximum.x && cov.minimum.y < cov.maximum.y &&
              cov.minimum.z < cov.maximum.z))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (auto ok = writer.WriteString(cov.id, limits.maximum_string_bytes); !ok)
            return ok;
        if (auto ok = writer.WriteFloat3(cov.minimum); !ok)
            return ok;
        if (auto ok = writer.WriteFloat3(cov.maximum); !ok)
            return ok;
        if (auto ok = writer.WriteU8(static_cast<std::uint8_t>(cov.height)); !ok)
            return ok;
    }

    if (auto ok = ValidateSceneManifestObjectives(manifest.objectives, limits); !ok)
        return ok;
    if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(manifest.objectives.size())); !ok)
        return ok;
    for (const CookedSceneObjectiveIR& obj : manifest.objectives)
    {
        if (auto ok = writer.WriteString(obj.id, limits.maximum_string_bytes); !ok)
            return ok;
        if (auto ok = writer.WriteU8(static_cast<std::uint8_t>(obj.kind)); !ok)
            return ok;
        if (auto ok = writer.WriteU8(obj.required ? 1U : 0U); !ok)
            return ok;
        if (auto ok = writer.WriteU32(obj.phase); !ok)
            return ok;
        if (auto ok = writer.WriteString(obj.prerequisite_id, limits.maximum_string_bytes); !ok)
            return ok;
        if (auto ok = writer.WriteFiniteFloat(obj.time_limit_seconds); !ok)
            return ok;
    }

    std::vector<std::string> seen_patrols;
    if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(manifest.patrols.size())); !ok)
        return ok;
    for (const CookedScenePatrolIR& patrol : manifest.patrols)
    {
        if (!IsValidAssetKey(patrol.npc_id, limits))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidAssetKey));
        if (!InsertUniqueString(seen_patrols, patrol.npc_id))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (!std::isfinite(patrol.speed))
            return std::unexpected(Error(CookedContainerErrorCode::NonFiniteValue));
        if (!(patrol.speed > 0.0F) || patrol.speed > kCookedSceneManifestMaxPatrolSpeed)
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (patrol.waypoints.empty())
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (patrol.waypoints.size() > kCookedSceneManifestMaxPatrolWaypoints ||
            patrol.waypoints.size() > limits.maximum_elements_per_vector)
            return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
        if (auto ok = writer.WriteString(patrol.npc_id, limits.maximum_string_bytes); !ok)
            return ok;
        if (auto ok = writer.WriteFiniteFloat(patrol.speed); !ok)
            return ok;
        if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(patrol.waypoints.size())); !ok)
            return ok;
        for (const Float3IR& wp : patrol.waypoints)
        {
            if (!std::isfinite(wp.x) || !std::isfinite(wp.y) || !std::isfinite(wp.z))
                return std::unexpected(Error(CookedContainerErrorCode::NonFiniteValue));
            if (!IsValidManifestFloat3(wp))
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            if (auto ok = writer.WriteFloat3(wp); !ok)
                return ok;
        }
    }

    if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(manifest.waypoints.size())); !ok)
        return ok;
    for (const Float3IR& wp : manifest.waypoints)
    {
        if (!std::isfinite(wp.x) || !std::isfinite(wp.y) || !std::isfinite(wp.z))
            return std::unexpected(Error(CookedContainerErrorCode::NonFiniteValue));
        if (!IsValidManifestFloat3(wp))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (auto ok = writer.WriteFloat3(wp); !ok)
            return ok;
    }
    return {};
}

[[nodiscard]] std::expected<CookedSceneManifestIR, CookedContainerError> DecodeSceneManifest(
    ByteReader& reader, const CookedContainerLimits& limits)
{
    CookedSceneManifestIR manifest;

    auto has_spawn_byte = reader.ReadU8();
    if (!has_spawn_byte)
        return std::unexpected(has_spawn_byte.error());
    if (*has_spawn_byte > 1U)
        return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
    manifest.has_spawn = (*has_spawn_byte == 1U);
    if (manifest.has_spawn)
    {
        auto sp = reader.ReadFloat3();
        if (!sp)
            return std::unexpected(sp.error());
        if (!IsValidManifestFloat3(*sp))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        manifest.spawn = *sp;
    }

    auto trigger_count = reader.ReadU32();
    if (!trigger_count)
        return std::unexpected(trigger_count.error());
    const std::uint32_t max_triggers =
        std::min<std::uint32_t>(kCookedSceneManifestMaxTriggers, limits.maximum_elements_per_vector);
    // Min trigger wire bytes: name_len(4) + name(>=1) + pos(12) + radius(4) = 21 bytes.
    if (auto ok = CheckVectorReserve(*trigger_count, max_triggers, reader, 21ULL); !ok)
        return std::unexpected(ok.error());
    manifest.triggers.reserve(*trigger_count);
    std::vector<std::string> seen_triggers;
    for (std::uint32_t i = 0U; i < *trigger_count; ++i)
    {
        auto name = reader.ReadString(limits.maximum_string_bytes);
        if (!name)
            return std::unexpected(name.error());
        if (!IsValidAssetKey(*name, limits))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidAssetKey));
        if (!InsertUniqueString(seen_triggers, *name))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        auto pos = reader.ReadFloat3();
        if (!pos)
            return std::unexpected(pos.error());
        auto radius = reader.ReadFiniteFloat();
        if (!radius)
            return std::unexpected(radius.error());
        if (!IsValidManifestFloat3(*pos) || !(*radius > 0.0F) ||
            *radius > kCookedSceneManifestMaxCoordinateAbs)
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        manifest.triggers.push_back(CookedSceneTriggerIR{
            .name = std::move(*name),
            .position = *pos,
            .radius = *radius,
        });
    }

    auto cover_count = reader.ReadU32();
    if (!cover_count)
        return std::unexpected(cover_count.error());
    const std::uint32_t max_covers =
        std::min<std::uint32_t>(kCookedSceneManifestMaxCovers, limits.maximum_elements_per_vector);
    // Min cover wire bytes: id_len(4) + id(>=1) + min(12) + max(12) + height(1) = 30 bytes.
    if (auto ok = CheckVectorReserve(*cover_count, max_covers, reader, 30ULL); !ok)
        return std::unexpected(ok.error());
    manifest.covers.reserve(*cover_count);
    std::vector<std::string> seen_covers;
    for (std::uint32_t i = 0U; i < *cover_count; ++i)
    {
        auto id = reader.ReadString(limits.maximum_string_bytes);
        if (!id)
            return std::unexpected(id.error());
        if (!IsValidAssetKey(*id, limits))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidAssetKey));
        if (!InsertUniqueString(seen_covers, *id))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        auto min_pt = reader.ReadFloat3();
        if (!min_pt)
            return std::unexpected(min_pt.error());
        auto max_pt = reader.ReadFloat3();
        if (!max_pt)
            return std::unexpected(max_pt.error());
        auto height_byte = reader.ReadU8();
        if (!height_byte)
            return std::unexpected(height_byte.error());
        if (*height_byte > static_cast<std::uint8_t>(CookedCoverHeight::High))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (!IsValidManifestFloat3(*min_pt) || !IsValidManifestFloat3(*max_pt) ||
            !(min_pt->x < max_pt->x && min_pt->y < max_pt->y && min_pt->z < max_pt->z))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        manifest.covers.push_back(CookedSceneCoverIR{
            .id = std::move(*id),
            .minimum = *min_pt,
            .maximum = *max_pt,
            .height = static_cast<CookedCoverHeight>(*height_byte),
        });
    }

    auto objective_count = reader.ReadU32();
    if (!objective_count)
        return std::unexpected(objective_count.error());
    const std::uint32_t max_objectives =
        std::min<std::uint32_t>(kCookedSceneManifestMaxObjectives, limits.maximum_elements_per_vector);
    // Min objective wire bytes: id_len(4)+id(1)+kind(1)+req(1)+phase(4)+prereq_len(4)+limit(4) = 19.
    if (auto ok = CheckVectorReserve(*objective_count, max_objectives, reader, 19ULL); !ok)
        return std::unexpected(ok.error());
    manifest.objectives.reserve(*objective_count);
    for (std::uint32_t i = 0U; i < *objective_count; ++i)
    {
        auto id = reader.ReadString(limits.maximum_string_bytes);
        if (!id)
            return std::unexpected(id.error());
        auto kind_byte = reader.ReadU8();
        if (!kind_byte)
            return std::unexpected(kind_byte.error());
        if (*kind_byte > static_cast<std::uint8_t>(CookedObjectiveKind::Interact))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        auto req_byte = reader.ReadU8();
        if (!req_byte)
            return std::unexpected(req_byte.error());
        if (*req_byte > 1U)
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        auto phase = reader.ReadU32();
        if (!phase)
            return std::unexpected(phase.error());
        auto prereq_id = reader.ReadString(limits.maximum_string_bytes);
        if (!prereq_id)
            return std::unexpected(prereq_id.error());
        auto time_limit = reader.ReadFiniteFloat();
        if (!time_limit)
            return std::unexpected(time_limit.error());
        manifest.objectives.push_back(CookedSceneObjectiveIR{
            .id = std::move(*id),
            .kind = static_cast<CookedObjectiveKind>(*kind_byte),
            .required = (*req_byte == 1U),
            .phase = *phase,
            .prerequisite_id = std::move(*prereq_id),
            .time_limit_seconds = *time_limit,
        });
    }
    if (auto ok = ValidateSceneManifestObjectives(manifest.objectives, limits); !ok)
        return std::unexpected(ok.error());

    auto patrol_count = reader.ReadU32();
    if (!patrol_count)
        return std::unexpected(patrol_count.error());
    const std::uint32_t max_patrols =
        std::min<std::uint32_t>(kCookedSceneManifestMaxPatrols, limits.maximum_elements_per_vector);
    // Min patrol wire bytes: id_len(4)+id(1)+speed(4)+wp_count(4)+1*wp(12) = 25 bytes.
    if (auto ok = CheckVectorReserve(*patrol_count, max_patrols, reader, 25ULL); !ok)
        return std::unexpected(ok.error());
    manifest.patrols.reserve(*patrol_count);
    std::vector<std::string> seen_patrols;
    const std::uint32_t max_patrol_wps =
        std::min<std::uint32_t>(kCookedSceneManifestMaxPatrolWaypoints, limits.maximum_elements_per_vector);
    for (std::uint32_t i = 0U; i < *patrol_count; ++i)
    {
        auto npc_id = reader.ReadString(limits.maximum_string_bytes);
        if (!npc_id)
            return std::unexpected(npc_id.error());
        if (!IsValidAssetKey(*npc_id, limits))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidAssetKey));
        if (!InsertUniqueString(seen_patrols, *npc_id))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        auto speed = reader.ReadFiniteFloat();
        if (!speed)
            return std::unexpected(speed.error());
        if (!(*speed > 0.0F) || *speed > kCookedSceneManifestMaxPatrolSpeed)
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        auto wp_count = reader.ReadU32();
        if (!wp_count)
            return std::unexpected(wp_count.error());
        if (*wp_count == 0U)
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        if (auto ok = CheckVectorReserve(*wp_count, max_patrol_wps, reader, 12ULL); !ok)
            return std::unexpected(ok.error());
        std::vector<Float3IR> wps;
        wps.reserve(*wp_count);
        for (std::uint32_t w = 0U; w < *wp_count; ++w)
        {
            auto wp = reader.ReadFloat3();
            if (!wp)
                return std::unexpected(wp.error());
            if (!IsValidManifestFloat3(*wp))
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
            wps.push_back(*wp);
        }
        manifest.patrols.push_back(CookedScenePatrolIR{
            .npc_id = std::move(*npc_id),
            .speed = *speed,
            .waypoints = std::move(wps),
        });
    }

    auto wp_count = reader.ReadU32();
    if (!wp_count)
        return std::unexpected(wp_count.error());
    const std::uint32_t max_wps =
        std::min<std::uint32_t>(kCookedSceneManifestMaxWaypoints, limits.maximum_elements_per_vector);
    if (auto ok = CheckVectorReserve(*wp_count, max_wps, reader, 12ULL); !ok)
        return std::unexpected(ok.error());
    manifest.waypoints.reserve(*wp_count);
    for (std::uint32_t i = 0U; i < *wp_count; ++i)
    {
        auto wp = reader.ReadFloat3();
        if (!wp)
            return std::unexpected(wp.error());
        if (!IsValidManifestFloat3(*wp))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        manifest.waypoints.push_back(*wp);
    }

    return manifest;
}

[[nodiscard]] bool IsPrintableUiAscii(const std::string_view text) noexcept
{
    for (const char ch : text)
    {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte < 0x20U || byte > 0x7EU)
            return false;
    }
    return true;
}

[[nodiscard]] std::expected<void, CookedContainerError> EncodeUiLayout(
    const CookedUiLayoutIR& layout, const CookedContainerLimits& limits, ByteWriter& writer)
{
    if (layout.layout_name.empty() || !IsPrintableUiAscii(layout.layout_name) ||
        layout.canvas_width == 0U || layout.canvas_width > kCookedUiLayoutMaxCanvasDimension ||
        layout.canvas_height == 0U || layout.canvas_height > kCookedUiLayoutMaxCanvasDimension)
    {
        return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
    }
    const std::uint32_t max_elements =
        std::min<std::uint32_t>(kCookedUiLayoutMaxElements, limits.maximum_elements_per_vector);
    if (layout.elements.size() > max_elements)
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));

    if (auto ok = writer.WriteString(layout.layout_name, limits.maximum_string_bytes); !ok)
        return std::unexpected(ok.error());
    if (auto ok = writer.WriteU32(layout.canvas_width); !ok)
        return std::unexpected(ok.error());
    if (auto ok = writer.WriteU32(layout.canvas_height); !ok)
        return std::unexpected(ok.error());
    if (auto ok = writer.WriteU32(static_cast<std::uint32_t>(layout.elements.size())); !ok)
        return std::unexpected(ok.error());

    for (std::size_t i = 0U; i < layout.elements.size(); ++i)
    {
        const CookedUiElementIR& el = layout.elements[i];
        if (el.id.empty() || !IsPrintableUiAscii(el.id) || !IsPrintableUiAscii(el.label))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        for (std::size_t prev = 0U; prev < i; ++prev)
        {
            if (layout.elements[prev].id == el.id)
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        }
        if (!std::isfinite(el.x) || !std::isfinite(el.y) ||
            !std::isfinite(el.width) || !std::isfinite(el.height))
        {
            return std::unexpected(Error(CookedContainerErrorCode::NonFiniteValue));
        }
        if (el.width < 0.0F || el.height < 0.0F ||
            std::fabs(el.x) > kCookedSceneManifestMaxCoordinateAbs ||
            std::fabs(el.y) > kCookedSceneManifestMaxCoordinateAbs ||
            el.width > kCookedSceneManifestMaxCoordinateAbs ||
            el.height > kCookedSceneManifestMaxCoordinateAbs)
        {
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        }

        if (auto ok = writer.WriteString(el.id, limits.maximum_string_bytes); !ok)
            return std::unexpected(ok.error());
        if (auto ok = writer.WriteString(el.label, limits.maximum_string_bytes); !ok)
            return std::unexpected(ok.error());
        if (auto ok = writer.WriteFiniteFloat(el.x); !ok)
            return std::unexpected(ok.error());
        if (auto ok = writer.WriteFiniteFloat(el.y); !ok)
            return std::unexpected(ok.error());
        if (auto ok = writer.WriteFiniteFloat(el.width); !ok)
            return std::unexpected(ok.error());
        if (auto ok = writer.WriteFiniteFloat(el.height); !ok)
            return std::unexpected(ok.error());
        if (auto ok = writer.WriteU32(el.flags); !ok)
            return std::unexpected(ok.error());
    }
    return {};
}

[[nodiscard]] std::expected<CookedUiLayoutIR, CookedContainerError> DecodeUiLayout(
    ByteReader& reader, const CookedContainerLimits& limits)
{
    auto name = reader.ReadString(limits.maximum_string_bytes);
    if (!name)
        return std::unexpected(name.error());
    auto canvas_w = reader.ReadU32();
    auto canvas_h = reader.ReadU32();
    auto elem_count = reader.ReadU32();
    if (!canvas_w)
        return std::unexpected(canvas_w.error());
    if (!canvas_h)
        return std::unexpected(canvas_h.error());
    if (!elem_count)
        return std::unexpected(elem_count.error());

    if (name->empty() || !IsPrintableUiAscii(*name) ||
        *canvas_w == 0U || *canvas_w > kCookedUiLayoutMaxCanvasDimension ||
        *canvas_h == 0U || *canvas_h > kCookedUiLayoutMaxCanvasDimension)
    {
        return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
    }

    const std::uint32_t max_elements =
        std::min<std::uint32_t>(kCookedUiLayoutMaxElements, limits.maximum_elements_per_vector);
    if (auto ok = CheckVectorReserve(*elem_count, max_elements, reader, 28ULL); !ok)
        return std::unexpected(ok.error());

    CookedUiLayoutIR layout{};
    layout.layout_name = std::move(*name);
    layout.canvas_width = *canvas_w;
    layout.canvas_height = *canvas_h;
    layout.elements.reserve(*elem_count);

    for (std::uint32_t i = 0U; i < *elem_count; ++i)
    {
        auto id = reader.ReadString(limits.maximum_string_bytes);
        if (!id)
            return std::unexpected(id.error());
        auto label = reader.ReadString(limits.maximum_string_bytes);
        if (!label)
            return std::unexpected(label.error());
        auto x = reader.ReadFiniteFloat();
        auto y = reader.ReadFiniteFloat();
        auto w = reader.ReadFiniteFloat();
        auto h = reader.ReadFiniteFloat();
        auto flags = reader.ReadU32();
        if (!x)
            return std::unexpected(x.error());
        if (!y)
            return std::unexpected(y.error());
        if (!w)
            return std::unexpected(w.error());
        if (!h)
            return std::unexpected(h.error());
        if (!flags)
            return std::unexpected(flags.error());

        if (id->empty() || !IsPrintableUiAscii(*id) || !IsPrintableUiAscii(*label))
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        for (const CookedUiElementIR& prev : layout.elements)
        {
            if (prev.id == *id)
                return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        }
        if (*w < 0.0F || *h < 0.0F ||
            std::fabs(*x) > kCookedSceneManifestMaxCoordinateAbs ||
            std::fabs(*y) > kCookedSceneManifestMaxCoordinateAbs ||
            *w > kCookedSceneManifestMaxCoordinateAbs ||
            *h > kCookedSceneManifestMaxCoordinateAbs)
        {
            return std::unexpected(Error(CookedContainerErrorCode::InvalidSemanticData));
        }

        layout.elements.push_back(CookedUiElementIR{
            .id = std::move(*id),
            .label = std::move(*label),
            .x = *x,
            .y = *y,
            .width = *w,
            .height = *h,
            .flags = *flags,
        });
    }
    return layout;
}

[[nodiscard]] std::expected<std::vector<std::byte>, CookedContainerError> EncodeChunkPayload(
    const CookedChunkPayload& payload, const CookedContainerLimits& limits)
{
    ByteWriter writer(limits.maximum_payload_bytes);
    const auto status = std::visit(
        [&](const auto& value) -> std::expected<void, CookedContainerError> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, SpatialMeshIR>)
                return EncodeSpatialMesh(value, limits, writer);
            else if constexpr (std::is_same_v<T, MaterialCatalogIR>)
                return EncodeMaterialCatalog(value, limits, writer);
            else if constexpr (std::is_same_v<T, TextureStorageIR>)
                return EncodeTextureStorage(value, limits, writer);
            else if constexpr (std::is_same_v<T, MonoPcm16IR>)
                return EncodeMonoPcm16(value, limits, writer);
            else if constexpr (std::is_same_v<T, ModelIR>)
                return EncodeModel(value, limits, writer);
            else if constexpr (std::is_same_v<T, CookedAnimationClipIR>)
                return EncodeAnimationClip(value, limits, writer);
            else if constexpr (std::is_same_v<T, CookedSceneManifestIR>)
                return EncodeSceneManifest(value, limits, writer);
            else if constexpr (std::is_same_v<T, CookedUiLayoutIR>)
                return EncodeUiLayout(value, limits, writer);
        },
        payload);
    if (!status)
        return std::unexpected(status.error());
    return writer.Take();
}

[[nodiscard]] std::expected<CookedChunkPayload, CookedContainerError> DecodeChunkPayload(
    const CookedChunkKind kind, const std::span<const std::byte> payload_bytes,
    const CookedContainerLimits& limits)
{
    ByteReader reader(payload_bytes);
    CookedChunkPayload decoded;
    switch (kind)
    {
    case CookedChunkKind::SpatialMesh:
    {
        auto mesh = DecodeSpatialMesh(reader, limits);
        if (!mesh)
            return std::unexpected(mesh.error());
        decoded = std::move(*mesh);
        break;
    }
    case CookedChunkKind::MaterialCatalog:
    {
        auto catalog = DecodeMaterialCatalog(reader, limits);
        if (!catalog)
            return std::unexpected(catalog.error());
        decoded = std::move(*catalog);
        break;
    }
    case CookedChunkKind::TextureStorage:
    {
        auto texture = DecodeTextureStorage(reader, limits);
        if (!texture)
            return std::unexpected(texture.error());
        decoded = std::move(*texture);
        break;
    }
    case CookedChunkKind::MonoPcm16:
    {
        auto audio = DecodeMonoPcm16(reader, limits);
        if (!audio)
            return std::unexpected(audio.error());
        decoded = std::move(*audio);
        break;
    }
    case CookedChunkKind::Model:
    {
        auto model = DecodeModel(reader, limits);
        if (!model)
            return std::unexpected(model.error());
        decoded = std::move(*model);
        break;
    }
    case CookedChunkKind::AnimationClip:
    {
        auto clip = DecodeAnimationClip(reader, limits);
        if (!clip)
            return std::unexpected(clip.error());
        decoded = std::move(*clip);
        break;
    }
    case CookedChunkKind::SceneManifest:
    {
        auto manifest = DecodeSceneManifest(reader, limits);
        if (!manifest)
            return std::unexpected(manifest.error());
        decoded = std::move(*manifest);
        break;
    }
    case CookedChunkKind::UiLayout:
    {
        auto ui_layout = DecodeUiLayout(reader, limits);
        if (!ui_layout)
            return std::unexpected(ui_layout.error());
        decoded = std::move(*ui_layout);
        break;
    }
    default:
        return std::unexpected(Error(CookedContainerErrorCode::InvalidChunkKind));
    }

    if (reader.Remaining() != 0U)
        return std::unexpected(Error(CookedContainerErrorCode::TrailingBytes));
    return decoded;
}

[[nodiscard]] bool IsNonLinkRegularType(const std::filesystem::file_status status) noexcept
{
    return !std::filesystem::is_symlink(status) &&
           status.type() == std::filesystem::file_type::regular;
}

[[nodiscard]] bool IsNonLinkDirectoryType(const std::filesystem::file_status status) noexcept
{
    return !std::filesystem::is_symlink(status) &&
           status.type() == std::filesystem::file_type::directory;
}
} // namespace

std::array<std::byte, kCookedContainerDigestBytes> ComputeCookedSha256(
    const std::span<const std::byte> data) noexcept
{
    Sha256State state;
    state.Update(data);
    return state.Finalize();
}

std::expected<std::vector<std::byte>, CookedContainerError> SerializeCookedPackage(
    const CookedAssetPackage& package, const CookedContainerLimits& limits)
{
    if (!ValidateLimits(limits))
        return std::unexpected(Error(CookedContainerErrorCode::InvalidLimits));
    if (package.chunks.size() > limits.maximum_chunks)
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));

    try
    {
        // Build deterministic sorted order by (kind, key) without mutating caller input.
        std::vector<std::size_t> order(package.chunks.size());
        std::iota(order.begin(), order.end(), 0U);

        for (const CookedAssetChunk& chunk : package.chunks)
        {
            if (!IsValidAssetKey(chunk.key, limits))
                return std::unexpected(Error(CookedContainerErrorCode::InvalidAssetKey));
        }

        std::sort(order.begin(), order.end(),
            [&](const std::size_t left, const std::size_t right) {
                const auto left_kind =
                    static_cast<std::uint8_t>(CookedChunkKindOf(package.chunks[left].payload));
                const auto right_kind =
                    static_cast<std::uint8_t>(CookedChunkKindOf(package.chunks[right].payload));
                if (left_kind != right_kind)
                    return left_kind < right_kind;
                return package.chunks[left].key < package.chunks[right].key;
            });

        for (std::size_t i = 1U; i < order.size(); ++i)
        {
            const CookedAssetChunk& prev = package.chunks[order[i - 1U]];
            const CookedAssetChunk& curr = package.chunks[order[i]];
            if (CookedChunkKindOf(prev.payload) == CookedChunkKindOf(curr.payload) &&
                prev.key == curr.key)
            {
                return std::unexpected(Error(CookedContainerErrorCode::DuplicateChunkKey));
            }
        }

        std::vector<std::vector<std::byte>> encoded_payloads;
        encoded_payloads.reserve(order.size());
        std::uint64_t total_payload_bytes = 0U;
        for (const std::size_t idx : order)
        {
            auto encoded = EncodeChunkPayload(package.chunks[idx].payload, limits);
            if (!encoded)
                return std::unexpected(encoded.error());
            const std::uint64_t sz = static_cast<std::uint64_t>(encoded->size());
            if (sz > limits.maximum_payload_bytes ||
                total_payload_bytes > limits.maximum_payload_bytes - sz)
            {
                return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
            }
            total_payload_bytes += sz;
            encoded_payloads.push_back(std::move(*encoded));
        }

        ByteWriter body_writer(limits.maximum_package_bytes - kCookedContainerHeaderBytes);
        std::uint64_t running_offset = 0U;
        for (std::size_t i = 0U; i < order.size(); ++i)
        {
            const CookedAssetChunk& chunk = package.chunks[order[i]];
            const std::uint64_t payload_size =
                static_cast<std::uint64_t>(encoded_payloads[i].size());
            if (auto ok = body_writer.WriteU8(
                    static_cast<std::uint8_t>(CookedChunkKindOf(chunk.payload)));
                !ok)
                return std::unexpected(ok.error());
            if (auto ok = body_writer.WriteString(chunk.key, limits.maximum_string_bytes); !ok)
                return std::unexpected(ok.error());
            if (auto ok = body_writer.WriteU64(running_offset); !ok)
                return std::unexpected(ok.error());
            if (auto ok = body_writer.WriteU64(payload_size); !ok)
                return std::unexpected(ok.error());
            running_offset += payload_size;
        }
        for (const auto& payload : encoded_payloads)
        {
            if (auto ok = body_writer.WriteBytes(payload); !ok)
                return std::unexpected(ok.error());
        }

        const std::vector<std::byte> body = body_writer.Take();
        ByteWriter prefix_writer(24U);
        if (auto ok = prefix_writer.WriteBytes(kCookedContainerMagic); !ok)
            return std::unexpected(ok.error());
        if (auto ok = prefix_writer.WriteU32(kCookedContainerFormatVersion); !ok)
            return std::unexpected(ok.error());
        if (auto ok = prefix_writer.WriteU32(0U); !ok)
            return std::unexpected(ok.error());
        if (auto ok = prefix_writer.WriteU32(static_cast<std::uint32_t>(order.size())); !ok)
            return std::unexpected(ok.error());
        if (auto ok = prefix_writer.WriteU32(0U); !ok)
            return std::unexpected(ok.error());
        const std::vector<std::byte> header_prefix = prefix_writer.Take();

        Sha256State sha;
        sha.Update(header_prefix);
        sha.Update(body);
        const std::array<std::byte, kCookedContainerDigestBytes> digest = sha.Finalize();

        std::vector<std::byte> output;
        output.reserve(kCookedContainerHeaderBytes + body.size());
        output.insert(output.end(), header_prefix.begin(), header_prefix.end());
        output.insert(output.end(), digest.begin(), digest.end());
        output.insert(output.end(), body.begin(), body.end());
        return output;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
    }
}

namespace
{
[[nodiscard]] std::expected<CookedPackageMigrationResult, CookedContainerError>
DeserializeCookedPackageInternal(
    const std::span<const std::byte> bytes,
    const CookedContainerLimits& limits,
    const bool allow_migration)
{
    if (!ValidateLimits(limits))
        return std::unexpected(Error(CookedContainerErrorCode::InvalidLimits));
    if (static_cast<std::uint64_t>(bytes.size()) > limits.maximum_package_bytes)
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
    if (bytes.size() < kCookedContainerHeaderBytes)
        return std::unexpected(Error(CookedContainerErrorCode::TruncatedInput));

    ByteReader reader(bytes);
    auto magic = reader.ReadSpan(kCookedContainerMagic.size());
    if (!magic)
        return std::unexpected(magic.error());
    if (!std::equal(magic->begin(), magic->end(), kCookedContainerMagic.begin()))
        return std::unexpected(Error(CookedContainerErrorCode::InvalidMagic));

    auto version = reader.ReadU32();
    if (!version)
        return std::unexpected(version.error());
    if (allow_migration)
    {
        if (*version < kCookedContainerFormatVersion ||
            *version > kCookedContainerMaxMigratableVersion)
        {
            return std::unexpected(Error(CookedContainerErrorCode::UnsupportedVersion));
        }
    }
    else if (*version != kCookedContainerFormatVersion)
    {
        return std::unexpected(Error(CookedContainerErrorCode::UnsupportedVersion));
    }

    auto flags = reader.ReadU32();
    if (!flags)
        return std::unexpected(flags.error());
    auto chunk_count = reader.ReadU32();
    if (!chunk_count)
        return std::unexpected(chunk_count.error());
    auto reserved = reader.ReadU32();
    if (!reserved)
        return std::unexpected(reserved.error());
    if (*flags != 0U || *reserved != 0U)
        return std::unexpected(Error(CookedContainerErrorCode::UnsupportedFlags));
    if (*chunk_count > limits.maximum_chunks)
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));

    auto stored_digest = reader.ReadSpan(kCookedContainerDigestBytes);
    if (!stored_digest)
        return std::unexpected(stored_digest.error());

    // Verify SHA-256 over header prefix [0..24) + directory/payload [56..end).
    Sha256State sha;
    sha.Update(bytes.subspan(0U, 24U));
    sha.Update(bytes.subspan(kCookedContainerHeaderBytes));
    const auto computed_digest = sha.Finalize();
    if (!std::equal(computed_digest.begin(), computed_digest.end(), stored_digest->begin()))
        return std::unexpected(Error(CookedContainerErrorCode::IntegrityMismatch));

    try
    {
        struct DirectoryEntry
        {
            std::uint8_t kind_byte = 0U;
            std::string key;
            std::uint64_t offset = 0U;
            std::uint64_t size = 0U;
        };
        if (static_cast<std::uint64_t>(*chunk_count) >
            static_cast<std::uint64_t>(reader.Remaining()) / 22ULL)
        {
            return std::unexpected(Error(CookedContainerErrorCode::TruncatedInput));
        }
        std::vector<DirectoryEntry> directory;
        directory.reserve(*chunk_count);

        for (std::uint32_t i = 0U; i < *chunk_count; ++i)
        {
            auto kind_byte = reader.ReadU8();
            if (!kind_byte)
                return std::unexpected(kind_byte.error());
            if (!IsValidChunkKindByte(*kind_byte))
            {
                if (!allow_migration ||
                    *kind_byte <= static_cast<std::uint8_t>(CookedChunkKind::UiLayout))
                {
                    return std::unexpected(Error(CookedContainerErrorCode::InvalidChunkKind));
                }
            }

            auto key = reader.ReadString(limits.maximum_string_bytes);
            if (!key)
                return std::unexpected(key.error());
            if (!IsValidAssetKey(*key, limits))
                return std::unexpected(Error(CookedContainerErrorCode::InvalidAssetKey));

            auto payload_offset = reader.ReadU64();
            if (!payload_offset)
                return std::unexpected(payload_offset.error());
            auto payload_size = reader.ReadU64();
            if (!payload_size)
                return std::unexpected(payload_size.error());

            if (!directory.empty())
            {
                const DirectoryEntry& prev = directory.back();
                const std::uint8_t prev_kind = prev.kind_byte;
                const std::uint8_t curr_kind = *kind_byte;
                if (prev_kind == curr_kind && prev.key == *key)
                    return std::unexpected(Error(CookedContainerErrorCode::DuplicateChunkKey));
                if (curr_kind < prev_kind || (curr_kind == prev_kind && *key < prev.key))
                    return std::unexpected(Error(CookedContainerErrorCode::UnsortedDirectory));
            }

            directory.push_back(DirectoryEntry{
                .kind_byte = *kind_byte,
                .key = std::move(*key),
                .offset = *payload_offset,
                .size = *payload_size,
            });
        }

        const std::span<const std::byte> payload_section = bytes.subspan(reader.Offset());
        const std::uint64_t payload_section_size =
            static_cast<std::uint64_t>(payload_section.size());
        if (payload_section_size > limits.maximum_payload_bytes)
            return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));

        std::uint64_t expected_offset = 0U;
        for (const DirectoryEntry& entry : directory)
        {
            if (entry.offset != expected_offset ||
                entry.size > payload_section_size - expected_offset)
            {
                return std::unexpected(Error(CookedContainerErrorCode::InvalidChunkRange));
            }
            expected_offset += entry.size;
        }
        if (expected_offset != payload_section_size)
            return std::unexpected(Error(CookedContainerErrorCode::TrailingBytes));

        CookedPackageMigrationResult result{};
        result.source_version = *version;
        result.package.chunks.reserve(directory.size());
        for (DirectoryEntry& entry : directory)
        {
            if (!IsValidChunkKindByte(entry.kind_byte))
            {
                ++result.skipped_unknown_chunks;
                continue;
            }
            const auto slice = payload_section.subspan(
                static_cast<std::size_t>(entry.offset),
                static_cast<std::size_t>(entry.size));
            auto decoded = DecodeChunkPayload(
                static_cast<CookedChunkKind>(entry.kind_byte), slice, limits);
            if (!decoded)
                return std::unexpected(decoded.error());
            result.package.chunks.push_back(CookedAssetChunk{
                .key = std::move(entry.key),
                .payload = std::move(*decoded),
            });
        }
        result.migrated =
            (result.source_version != kCookedContainerFormatVersion) ||
            (result.skipped_unknown_chunks > 0U);
        return result;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
    }
}
} // namespace

std::expected<CookedAssetPackage, CookedContainerError> DeserializeCookedPackage(
    const std::span<const std::byte> bytes, const CookedContainerLimits& limits)
{
    auto decoded = DeserializeCookedPackageInternal(bytes, limits, false);
    if (!decoded)
        return std::unexpected(decoded.error());
    return std::move(decoded->package);
}

std::expected<CookedPackageMigrationResult, CookedContainerError>
DeserializeCookedPackageWithMigration(
    const std::span<const std::byte> bytes, const CookedContainerLimits& limits)
{
    return DeserializeCookedPackageInternal(bytes, limits, true);
}

std::expected<void, CookedContainerError> WriteCookedPackageAtomic(
    const std::filesystem::path& path, const CookedAssetPackage& package,
    const CookedContainerLimits& limits)
{
    try
    {
        if (path.empty())
            return std::unexpected(Error(CookedContainerErrorCode::UnsafePath));
        const std::filesystem::path filename = path.filename();
        if (filename.empty() || filename == "." || filename == "..")
            return std::unexpected(Error(CookedContainerErrorCode::UnsafePath));

        std::error_code ec;
        const std::filesystem::path parent = path.parent_path();
        if (!parent.empty())
        {
            const auto parent_status = std::filesystem::symlink_status(parent, ec);
            if (ec || !IsNonLinkDirectoryType(parent_status))
                return std::unexpected(Error(CookedContainerErrorCode::UnsafePath));
        }

        const auto target_status = std::filesystem::symlink_status(path, ec);
        if (!ec && target_status.type() != std::filesystem::file_type::not_found &&
            !IsNonLinkRegularType(target_status))
        {
            return std::unexpected(Error(CookedContainerErrorCode::UnsafePath));
        }
        if (ec && ec != std::errc::no_such_file_or_directory)
            return std::unexpected(Error(CookedContainerErrorCode::UnsafePath));

        auto serialized = SerializeCookedPackage(package, limits);
        if (!serialized)
            return std::unexpected(serialized.error());

        static std::atomic<std::uint64_t> temp_counter{0U};
        const std::uint64_t stamp = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        const std::uint64_t seq = temp_counter.fetch_add(1U, std::memory_order_relaxed);
        std::filesystem::path temp_path = path;
        temp_path += ".oocook.tmp." + std::to_string(stamp) + "." + std::to_string(seq);

        ec.clear();
        const auto temp_status = std::filesystem::symlink_status(temp_path, ec);
        if (!ec && temp_status.type() != std::filesystem::file_type::not_found)
            return std::unexpected(Error(CookedContainerErrorCode::UnsafePath));

        {
            std::ofstream output(temp_path, std::ios::binary | std::ios::trunc);
            if (!output)
                return std::unexpected(Error(CookedContainerErrorCode::IoError));
            if (!serialized->empty())
            {
                output.write(reinterpret_cast<const char*>(serialized->data()),
                    static_cast<std::streamsize>(serialized->size()));
            }
            output.flush();
            if (!output.good())
            {
                output.close();
                std::filesystem::remove(temp_path, ec);
                return std::unexpected(Error(CookedContainerErrorCode::IoError));
            }
        }

        ec.clear();
        std::filesystem::rename(temp_path, path, ec);
        if (ec)
        {
            std::error_code cleanup_ec;
            std::filesystem::remove(temp_path, cleanup_ec);
            return std::unexpected(Error(CookedContainerErrorCode::IoError));
        }
        return {};
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
    }
}

std::expected<CookedAssetPackage, CookedContainerError> ReadCookedPackageFile(
    const std::filesystem::path& path, const CookedContainerLimits& limits)
{
    if (!ValidateLimits(limits))
        return std::unexpected(Error(CookedContainerErrorCode::InvalidLimits));
    if (path.empty())
        return std::unexpected(Error(CookedContainerErrorCode::UnsafePath));

    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    if (ec || !IsNonLinkRegularType(status))
        return std::unexpected(Error(CookedContainerErrorCode::UnsafePath));

    const std::uintmax_t file_bytes = std::filesystem::file_size(path, ec);
    if (ec)
        return std::unexpected(Error(CookedContainerErrorCode::IoError));
    if (file_bytes > limits.maximum_package_bytes)
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
    if (file_bytes < kCookedContainerHeaderBytes)
        return std::unexpected(Error(CookedContainerErrorCode::TruncatedInput));

    try
    {
        std::ifstream input(path, std::ios::binary);
        if (!input)
            return std::unexpected(Error(CookedContainerErrorCode::IoError));

        std::vector<std::byte> buffer(static_cast<std::size_t>(file_bytes));
        input.read(reinterpret_cast<char*>(buffer.data()),
            static_cast<std::streamsize>(buffer.size()));
        if (!input ||
            static_cast<std::uintmax_t>(input.gcount()) != file_bytes)
        {
            return std::unexpected(Error(CookedContainerErrorCode::IoError));
        }

        // Detect concurrent file growth after the preflight size check.
        char extra = 0;
        if (input.read(&extra, 1))
            return std::unexpected(Error(CookedContainerErrorCode::IoError));

        return DeserializeCookedPackage(buffer, limits);
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(Error(CookedContainerErrorCode::BudgetExceeded));
    }
}
} // namespace omega::asset
