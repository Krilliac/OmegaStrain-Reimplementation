#include "omega/retail/bnk_sound_bank_decoder.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace omega::retail
{
namespace
{
using asset::DecodeError;
using asset::DecodeErrorCode;
using asset::DecodeLimits;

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

[[nodiscard]] std::uint32_t ReadU32(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept
{
    return static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset])) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 1U])) << 8U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 2U])) << 16U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 3U])) << 24U);
}
} // namespace

asset::DecodeResult<BnkSoundBankIR> DecodeBnkSoundBank(
    const std::span<const std::byte> bnk_bytes, const asset::DecodeLimits limits)
{
    const DecodeLimits active_limits = TightenLimits(limits);
    if (bnk_bytes.size() > active_limits.maximum_input_bytes)
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::LimitExceeded, ".BNK payload exceeds input byte limit"));
    }
    if (sizeof(BnkSoundBankIR) > active_limits.maximum_output_bytes)
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::LimitExceeded, ".BNK output exceeds output byte limit"));
    }
    if (bnk_bytes.size() < kBnkMinimumBytes)
    {
        return std::unexpected(MakeError(
            DecodeErrorCode::Truncated, ".BNK payload shorter than 36-byte minimum header"));
    }

    const std::uint32_t version = ReadU32(bnk_bytes, 0U);
    if (version != kBnkExpectedVersion)
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::Malformed, ".BNK outer header version mismatch", 0U));
    }

    const std::uint32_t type = ReadU32(bnk_bytes, 4U);
    if (type != kBnkExpectedType)
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::Malformed, ".BNK outer header type mismatch", 4U));
    }

    const std::uint32_t header_bytes = ReadU32(bnk_bytes, 8U);
    if (header_bytes != kBnkOuterHeaderBytes)
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::Malformed, ".BNK outer header byte count mismatch", 8U));
    }

    const std::uint32_t table_bytes = ReadU32(bnk_bytes, 12U);
    if (table_bytes < kBnkInnerHeaderBytes)
    {
        return std::unexpected(MakeError(
            DecodeErrorCode::Malformed, ".BNK table_bytes shorter than 12-byte inner header", 12U));
    }

    const std::uint64_t expected_payload_offset =
        static_cast<std::uint64_t>(kBnkOuterHeaderBytes) +
        static_cast<std::uint64_t>(table_bytes);
    const std::uint32_t payload_offset = ReadU32(bnk_bytes, 16U);
    if (static_cast<std::uint64_t>(payload_offset) != expected_payload_offset)
    {
        return std::unexpected(MakeError(
            DecodeErrorCode::Malformed, ".BNK payload_offset does not equal 24 + table_bytes",
            16U));
    }

    const std::uint32_t payload_bytes = ReadU32(bnk_bytes, 20U);
    if ((payload_bytes % kBnkAdpcmBlockBytes) != 0U)
    {
        return std::unexpected(MakeError(DecodeErrorCode::Malformed,
            ".BNK payload_bytes is not a multiple of 16-byte ADPCM blocks", 20U));
    }

    const std::uint64_t total_size = static_cast<std::uint64_t>(bnk_bytes.size());
    if (expected_payload_offset > total_size ||
        static_cast<std::uint64_t>(payload_bytes) > total_size - expected_payload_offset)
    {
        return std::unexpected(MakeError(
            DecodeErrorCode::Truncated, ".BNK payload extent exceeds input buffer size", 20U));
    }

    const std::uint64_t payload_end =
        expected_payload_offset + static_cast<std::uint64_t>(payload_bytes);
    for (std::size_t i = static_cast<std::size_t>(payload_end); i < bnk_bytes.size(); ++i)
    {
        if (bnk_bytes[i] != std::byte{0})
        {
            return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                ".BNK trailing sector padding contains non-zero byte", i));
        }
    }

    const std::array<std::uint8_t, 4> inner_tag{
        std::to_integer<std::uint8_t>(bnk_bytes[24U]),
        std::to_integer<std::uint8_t>(bnk_bytes[25U]),
        std::to_integer<std::uint8_t>(bnk_bytes[26U]),
        std::to_integer<std::uint8_t>(bnk_bytes[27U]),
    };

    const std::uint32_t inner_version = ReadU32(bnk_bytes, 28U);
    if (inner_version != kBnkExpectedInnerVersion)
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::Malformed, ".BNK inner header version mismatch", 28U));
    }

    const std::uint32_t inner_table_bytes = ReadU32(bnk_bytes, 32U);
    if (inner_table_bytes < kBnkMinimumInnerTableBytes || inner_table_bytes > table_bytes)
    {
        return std::unexpected(MakeError(
            DecodeErrorCode::Malformed, ".BNK inner_table_bytes is out of valid range", 32U));
    }

    return BnkSoundBankIR{
        .version = version,
        .type = type,
        .table_bytes = table_bytes,
        .payload_offset = payload_offset,
        .payload_bytes = payload_bytes,
        .adpcm_block_count = payload_bytes / kBnkAdpcmBlockBytes,
        .inner_tag = inner_tag,
        .inner_version = inner_version,
        .inner_table_bytes = inner_table_bytes,
        .zero_pad_bytes = total_size - payload_end,
    };
}
} // namespace omega::retail
