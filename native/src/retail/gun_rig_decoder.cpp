#include "omega/retail/gun_rig_decoder.h"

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

constexpr double kGunQuaternionMinNorm = 0.90;
constexpr double kGunQuaternionMaxNorm = 1.10;

[[nodiscard]] DecodeError MakeError(
    const DecodeErrorCode code, std::string message,
    const std::optional<std::uint64_t> byte_offset = std::nullopt)
{
    return DecodeError{
        .code = code,
        .byte_offset = byte_offset,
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

[[nodiscard]] bool CheckedMul(
    const std::uint64_t left, const std::uint64_t right, std::uint64_t& out) noexcept
{
    if (left != 0U && right > std::numeric_limits<std::uint64_t>::max() / left)
        return false;
    out = left * right;
    return true;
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

[[nodiscard]] float CanonicalZero(const float value) noexcept
{
    return value == 0.0F ? 0.0F : value;
}
} // namespace

asset::DecodeResult<GunRigIR> DecodeGunRig(
    const std::span<const std::byte> gun_bytes, const asset::DecodeLimits limits)
{
    const DecodeLimits active_limits = TightenLimits(limits);
    if (gun_bytes.size() > active_limits.maximum_input_bytes)
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::LimitExceeded, ".GUN payload exceeds input byte limit"));
    }

    constexpr std::size_t kMinimumBytes = kGunRigRecordBytes + kGunRigTrailerBytes;
    if (gun_bytes.size() < kMinimumBytes)
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::Truncated, ".GUN payload shorter than 48-byte minimum"));
    }

    const std::size_t body_bytes = gun_bytes.size() - kGunRigTrailerBytes;
    if ((body_bytes % kGunRigRecordBytes) != 0U)
    {
        return std::unexpected(MakeError(
            DecodeErrorCode::Malformed, ".GUN payload does not match N*32+16 byte framing"));
    }

    const std::size_t joint_count_sz = body_bytes / kGunRigRecordBytes;
    if (joint_count_sz > active_limits.maximum_items)
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::LimitExceeded, ".GUN joint count exceeds item limit"));
    }
    if (joint_count_sz < kGunRigMinimumJoints || joint_count_sz > kGunRigMaximumJoints)
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::Malformed, ".GUN joint count is out of valid range"));
    }

    std::uint64_t joints_output_bytes = 0U;
    std::uint64_t total_output_bytes = 0U;
    if (!CheckedMul(static_cast<std::uint64_t>(joint_count_sz), sizeof(GunRigJointIR),
            joints_output_bytes) ||
        !CheckedAdd(sizeof(GunRigIR), joints_output_bytes, total_output_bytes) ||
        total_output_bytes > active_limits.maximum_output_bytes)
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::LimitExceeded, ".GUN output exceeds output byte limit"));
    }

    const auto joint_count = static_cast<std::uint32_t>(joint_count_sz);
    try
    {
        GunRigIR result{};
        result.joints.reserve(joint_count_sz);

        for (std::uint32_t i = 0U; i < joint_count; ++i)
        {
            const std::size_t offset = static_cast<std::size_t>(i) * kGunRigRecordBytes;
            const std::array<float, 4> raw_quat{
                ReadF32(gun_bytes, offset + 0U),
                ReadF32(gun_bytes, offset + 4U),
                ReadF32(gun_bytes, offset + 8U),
                ReadF32(gun_bytes, offset + 12U),
            };
            for (const float c : raw_quat)
            {
                if (!std::isfinite(c))
                {
                    return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                        ".GUN joint quaternion contains non-finite value", offset));
                }
            }
            const double norm_sq =
                static_cast<double>(raw_quat[0]) * static_cast<double>(raw_quat[0]) +
                static_cast<double>(raw_quat[1]) * static_cast<double>(raw_quat[1]) +
                static_cast<double>(raw_quat[2]) * static_cast<double>(raw_quat[2]) +
                static_cast<double>(raw_quat[3]) * static_cast<double>(raw_quat[3]);
            const double norm = std::sqrt(norm_sq);
            if (!std::isfinite(norm) || norm < kGunQuaternionMinNorm ||
                norm > kGunQuaternionMaxNorm)
            {
                return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                    ".GUN joint quaternion norm is outside unit tolerance", offset));
            }

            const float ox = ReadF32(gun_bytes, offset + 16U);
            const float oy = ReadF32(gun_bytes, offset + 20U);
            const float oz = ReadF32(gun_bytes, offset + 24U);
            if (!std::isfinite(ox) || !std::isfinite(oy) || !std::isfinite(oz))
            {
                return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                    ".GUN joint offset contains non-finite value", offset + 16U));
            }

            const std::uint32_t parent_index = ReadU32(gun_bytes, offset + 28U);
            if (parent_index >= joint_count)
            {
                return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                    ".GUN joint parent index exceeds joint count", offset + 28U));
            }

            result.joints.push_back(GunRigJointIR{
                .rotation_xyzw =
                    {
                        CanonicalZero(raw_quat[0]),
                        CanonicalZero(raw_quat[1]),
                        CanonicalZero(raw_quat[2]),
                        CanonicalZero(raw_quat[3]),
                    },
                .offset = Float3IR{CanonicalZero(ox), CanonicalZero(oy), CanonicalZero(oz)},
                .parent_index = parent_index,
            });
        }

        const std::size_t trailer_offset = body_bytes;
        for (std::size_t k = 0U; k < 3U; ++k)
        {
            const float value = ReadF32(gun_bytes, trailer_offset + k * 4U);
            if (!std::isfinite(value) || value != 0.0F)
            {
                return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                    ".GUN trailer zero vector is non-zero or non-finite",
                    trailer_offset + k * 4U));
            }
        }

        const std::uint32_t terminal_index = ReadU32(gun_bytes, trailer_offset + 12U);
        if (terminal_index >= joint_count)
        {
            return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                ".GUN trailer terminal index exceeds joint count", trailer_offset + 12U));
        }

        result.terminal_index = terminal_index;
        return result;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::LimitExceeded, ".GUN output allocation failed"));
    }
}

float ComputeGunRigBarrelSpan(const GunRigIR& rig) noexcept
{
    if (rig.joints.empty())
        return 0.0F;

    if (rig.joints.size() == 1U)
    {
        const Float3IR& o = rig.joints.front().offset;
        if (!std::isfinite(o.x) || !std::isfinite(o.y) || !std::isfinite(o.z))
            return 0.0F;
        const double ox = static_cast<double>(o.x);
        const double oy = static_cast<double>(o.y);
        const double oz = static_cast<double>(o.z);
        const double len = std::sqrt(ox * ox + oy * oy + oz * oz);
        const float out = static_cast<float>(len);
        return (std::isfinite(out) && out > 0.0F) ? out : 0.0F;
    }

    double min_x = std::numeric_limits<double>::infinity();
    double min_y = std::numeric_limits<double>::infinity();
    double min_z = std::numeric_limits<double>::infinity();
    double max_x = -std::numeric_limits<double>::infinity();
    double max_y = -std::numeric_limits<double>::infinity();
    double max_z = -std::numeric_limits<double>::infinity();

    for (const GunRigJointIR& joint : rig.joints)
    {
        const Float3IR& o = joint.offset;
        if (!std::isfinite(o.x) || !std::isfinite(o.y) || !std::isfinite(o.z))
            return 0.0F;
        const double ox = static_cast<double>(o.x);
        const double oy = static_cast<double>(o.y);
        const double oz = static_cast<double>(o.z);
        min_x = std::min(min_x, ox);
        min_y = std::min(min_y, oy);
        min_z = std::min(min_z, oz);
        max_x = std::max(max_x, ox);
        max_y = std::max(max_y, oy);
        max_z = std::max(max_z, oz);
    }

    const double dx = max_x - min_x;
    const double dy = max_y - min_y;
    const double dz = max_z - min_z;
    if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz))
        return 0.0F;

    const double diag = std::sqrt(dx * dx + dy * dy + dz * dz);
    const float out = static_cast<float>(diag);
    return (std::isfinite(out) && out > 0.0F) ? out : 0.0F;
}
} // namespace omega::retail
