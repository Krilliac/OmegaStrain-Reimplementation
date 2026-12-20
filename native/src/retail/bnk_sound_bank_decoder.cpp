#include "omega/retail/bnk_sound_bank_decoder.h"
#include "omega/retail/vag_adpcm_decoder.h"

#include <algorithm>
#include <array>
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

asset::DecodeResult<std::vector<asset::MonoPcm16IR>> ExtractBnkSoundBankClips(
    const std::span<const std::byte> bytes,
    const std::size_t max_clips,
    const std::uint32_t sample_rate_hz,
    const asset::DecodeLimits limits)
{
    const DecodeLimits active_limits = TightenLimits(limits);
    if (sample_rate_hz == 0U)
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::Malformed, ".BNK sample_rate_hz must be non-zero"));
    }

    std::uint64_t retained_output_bytes = sizeof(std::vector<asset::MonoPcm16IR>);
    if (retained_output_bytes > active_limits.maximum_output_bytes)
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::LimitExceeded, ".BNK clip list exceeds output byte limit"));
    }

    const auto bank = DecodeBnkSoundBank(bytes, active_limits);
    if (!bank)
        return std::unexpected(bank.error());

    if (max_clips == 0U || bank->adpcm_block_count == 0U)
        return std::vector<asset::MonoPcm16IR>{};

    constexpr std::size_t kHardMaximumExtractedClips = 512U;
    const std::size_t target_clips = std::min<std::size_t>(max_clips, kHardMaximumExtractedClips);

    try
    {
        std::vector<asset::MonoPcm16IR> clips;
        std::uint64_t retained_items = 0U;
        const auto payload = bytes.subspan(
            static_cast<std::size_t>(bank->payload_offset),
            static_cast<std::size_t>(bank->payload_bytes));
        const std::size_t total_blocks = static_cast<std::size_t>(bank->adpcm_block_count);

        std::size_t seg_start_block = 0U;
        for (std::size_t b = 0U; b < total_blocks; ++b)
        {
            const std::uint8_t flags =
                std::to_integer<std::uint8_t>(payload[b * kBnkAdpcmBlockBytes + 1U]);
            const bool is_segment_end = ((flags & 0x01U) != 0U) || (b + 1U == total_blocks);
            if (!is_segment_end)
                continue;

            const std::size_t start_block = seg_start_block;
            const std::size_t raw_blocks = (b - start_block) + 1U;
            seg_start_block = b + 1U;

            if (raw_blocks < kBnkMinimumClipBlocks)
                continue;

            const std::size_t decode_blocks =
                std::min<std::size_t>(raw_blocks, kBnkMaximumClipBlocks);
            const std::size_t seg_byte_offset = start_block * kBnkAdpcmBlockBytes;
            const std::size_t seg_byte_size = decode_blocks * kBnkAdpcmBlockBytes;

            DecodeLimits child_limits = active_limits;
            child_limits.maximum_output_bytes =
                active_limits.maximum_output_bytes - retained_output_bytes;
            child_limits.maximum_items = active_limits.maximum_items > retained_items
                                             ? (active_limits.maximum_items - retained_items)
                                             : 0U;

            auto decoded = DecodeVagAdpcmBlocks(
                payload.subspan(seg_byte_offset, seg_byte_size), sample_rate_hz, child_limits);
            if (!decoded)
            {
                DecodeError err = std::move(decoded.error());
                if (err.byte_offset.has_value())
                {
                    *err.byte_offset += static_cast<std::uint64_t>(bank->payload_offset) +
                                        static_cast<std::uint64_t>(seg_byte_offset);
                }
                return std::unexpected(std::move(err));
            }

            std::int32_t peak_abs = 0;
            for (const std::int16_t sample : decoded->samples)
            {
                const std::int32_t v = static_cast<std::int32_t>(sample);
                const std::int32_t abs_v = v < 0 ? -v : v;
                if (abs_v > peak_abs)
                    peak_abs = abs_v;
            }
            if (peak_abs < kBnkMinimumClipPeakSample)
                continue;

            const std::uint64_t clip_items = 1ULL + decoded->source_frames.size();
            const std::uint64_t clip_output_bytes =
                sizeof(asset::MonoPcm16IR) +
                static_cast<std::uint64_t>(decoded->samples.size()) * sizeof(std::int16_t) +
                static_cast<std::uint64_t>(decoded->source_frames.size()) *
                    sizeof(asset::AudioSourceFrameIR);
            if (clip_items > active_limits.maximum_items - retained_items ||
                clip_output_bytes > active_limits.maximum_output_bytes - retained_output_bytes)
            {
                return std::unexpected(MakeError(
                    DecodeErrorCode::LimitExceeded, ".BNK extracted clips exceed decode budget"));
            }

            retained_items += clip_items;
            retained_output_bytes += clip_output_bytes;
            clips.push_back(std::move(*decoded));
            if (clips.size() >= target_clips)
                break;
        }

        return clips;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::LimitExceeded, ".BNK clip extraction allocation failed"));
    }
}
} // namespace omega::retail
