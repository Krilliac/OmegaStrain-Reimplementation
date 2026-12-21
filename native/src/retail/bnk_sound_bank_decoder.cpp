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

[[nodiscard]] std::uint16_t ReadU16(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept
{
    return static_cast<std::uint16_t>(
        static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset])) |
        (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 1U])) << 8U));
}

[[nodiscard]] std::uint32_t ReadU32(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept
{
    return static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset])) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 1U])) << 8U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 2U])) << 16U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 3U])) << 24U);
}

[[nodiscard]] std::int32_t ReadI32(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept
{
    return static_cast<std::int32_t>(ReadU32(bytes, offset));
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

asset::DecodeResult<std::vector<BnkNamedCueEntry>> InspectBnkNamedCues(
    const std::span<const std::byte> bytes, const asset::DecodeLimits limits)
{
    const DecodeLimits active_limits = TightenLimits(limits);
    std::uint64_t retained_output_bytes = sizeof(std::vector<BnkNamedCueEntry>);
    if (retained_output_bytes > active_limits.maximum_output_bytes)
    {
        return std::unexpected(MakeError(
            DecodeErrorCode::LimitExceeded, ".BNK named cue list exceeds output byte limit"));
    }

    const auto bank = DecodeBnkSoundBank(bytes, active_limits);
    if (!bank)
        return std::unexpected(bank.error());

    // Fail-soft for minimal or synthetic .BNK containers without an SBlk v3 table.
    if (bank->table_bytes < kBnkSblkMinimumTableBytes || bank->inner_tag != kBnkSblkInnerTag)
        return std::vector<BnkNamedCueEntry>{};

    const auto sblk =
        bytes.subspan(kBnkOuterHeaderBytes, static_cast<std::size_t>(bank->table_bytes));
    const auto payload = bytes.subspan(static_cast<std::size_t>(bank->payload_offset),
        static_cast<std::size_t>(bank->payload_bytes));

    const std::uint16_t sound_count = ReadU16(sblk, 0x16U);
    const std::uint32_t sound_table_off = ReadU32(sblk, 0x1CU);
    const std::uint32_t grain_table_off = ReadU32(sblk, 0x20U);
    const std::uint32_t samp_table_off = ReadU32(sblk, 0x34U);
    const std::uint32_t name_tbl_off = ReadU32(sblk, 0x38U);
    const std::uint32_t name_tbl_end = ReadU32(sblk, 0x3CU);

    if (name_tbl_off == 0U && name_tbl_end == 0U)
        return std::vector<BnkNamedCueEntry>{};

    const std::uint64_t sblk_size = static_cast<std::uint64_t>(sblk.size());
    if (name_tbl_off < kBnkSblkMinimumTableBytes ||
        static_cast<std::uint64_t>(name_tbl_off) > sblk_size ||
        static_cast<std::uint64_t>(name_tbl_end) > sblk_size ||
        name_tbl_end < name_tbl_off ||
        (name_tbl_end - name_tbl_off) < 12U)
    {
        return std::unexpected(MakeError(DecodeErrorCode::Malformed,
            ".BNK SBlk name table bounds are out of range",
            static_cast<std::uint64_t>(kBnkOuterHeaderBytes) + 0x38ULL));
    }

    const std::uint32_t name_tbl_span = name_tbl_end - name_tbl_off;
    const std::uint32_t recs_rel = ReadU32(sblk, static_cast<std::size_t>(name_tbl_off) + 8U);
    if (recs_rel < 12U || recs_rel > name_tbl_span)
    {
        return std::unexpected(MakeError(DecodeErrorCode::Malformed,
            ".BNK SBlk name record table offset is out of range",
            static_cast<std::uint64_t>(kBnkOuterHeaderBytes) +
                static_cast<std::uint64_t>(name_tbl_off) + 8ULL));
    }

    if (sound_count > 0U)
    {
        const std::uint64_t sound_table_bytes = static_cast<std::uint64_t>(sound_count) * 12ULL;
        if (sound_table_off < kBnkSblkMinimumTableBytes ||
            static_cast<std::uint64_t>(sound_table_off) > sblk_size ||
            sound_table_bytes > sblk_size - static_cast<std::uint64_t>(sound_table_off))
        {
            return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                ".BNK SBlk sound table bounds are out of range",
                static_cast<std::uint64_t>(kBnkOuterHeaderBytes) + 0x1CULL));
        }
        if (static_cast<std::uint64_t>(grain_table_off) > sblk_size)
        {
            return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                ".BNK SBlk grain table offset is out of range",
                static_cast<std::uint64_t>(kBnkOuterHeaderBytes) + 0x20ULL));
        }
        if (static_cast<std::uint64_t>(samp_table_off) > sblk_size)
        {
            return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                ".BNK SBlk sample table offset is out of range",
                static_cast<std::uint64_t>(kBnkOuterHeaderBytes) + 0x34ULL));
        }
    }

    if (sound_count == 0U || payload.size() < kBnkMinimumClipBlocks * kBnkAdpcmBlockBytes)
        return std::vector<BnkNamedCueEntry>{};

    constexpr std::size_t kNameRecordBytes = 20U;
    constexpr std::size_t kNameFieldBytes = 16U;
    constexpr std::size_t kSoundEntryBytes = 12U;
    constexpr std::size_t kGrainEntryBytes = 8U;
    constexpr std::size_t kToneMinimumBytes = 24U;
    constexpr std::size_t kHardMaximumNameRecords = 65'536U;

    try
    {
        std::vector<BnkNamedCueEntry> entries;
        const std::size_t recs_start =
            static_cast<std::size_t>(name_tbl_off) + static_cast<std::size_t>(recs_rel);
        const std::size_t recs_end = static_cast<std::size_t>(name_tbl_end);

        std::size_t raw_records_seen = 0U;
        for (std::size_t pos = recs_start; recs_end - pos >= kNameRecordBytes;
             pos += kNameRecordBytes)
        {
            if (++raw_records_seen > kHardMaximumNameRecords)
            {
                return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded,
                    ".BNK SBlk name record table exceeds safety bound"));
            }

            if (sblk[pos] == std::byte{0})
                continue;

            std::size_t name_len = 0U;
            bool valid_ascii = true;
            while (name_len < kNameFieldBytes)
            {
                const std::uint8_t ch = std::to_integer<std::uint8_t>(sblk[pos + name_len]);
                if (ch == 0U)
                    break;
                if (ch < 0x20U || ch > 0x7EU)
                {
                    valid_ascii = false;
                    break;
                }
                ++name_len;
            }
            if (!valid_ascii || name_len == 0U)
                continue;

            if (name_len > active_limits.maximum_string_bytes)
            {
                return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded,
                    ".BNK SBlk cue name exceeds maximum_string_bytes",
                    static_cast<std::uint64_t>(kBnkOuterHeaderBytes) +
                        static_cast<std::uint64_t>(pos)));
            }

            const std::uint32_t sound_idx = ReadU32(sblk, pos + kNameFieldBytes);
            if (sound_idx >= static_cast<std::uint32_t>(sound_count))
                continue;

            const std::size_t sound_pos = static_cast<std::size_t>(sound_table_off) +
                                          static_cast<std::size_t>(sound_idx) * kSoundEntryBytes;
            const std::uint32_t w1 = ReadU32(sblk, sound_pos + 4U);
            const std::int32_t grain_off = ReadI32(sblk, sound_pos + 8U);
            const std::uint32_t grain_count = w1 & 0xFFFFU;
            if (grain_count == 0U || grain_off < 0)
                continue;

            const std::uint64_t grain_base = static_cast<std::uint64_t>(grain_table_off) +
                                             static_cast<std::uint64_t>(grain_off);
            if (grain_base > sblk_size)
                continue;

            const std::size_t max_in_bounds_grains =
                static_cast<std::size_t>((sblk_size - grain_base) / kGrainEntryBytes);
            const std::size_t loop_grains =
                std::min<std::size_t>(static_cast<std::size_t>(grain_count), max_in_bounds_grains);

            bool resolved = false;
            std::uint32_t resolved_offset = 0U;
            std::uint32_t resolved_length = 0U;
            for (std::size_t gi = 0U; gi < loop_grains; ++gi)
            {
                const std::size_t gpos =
                    static_cast<std::size_t>(grain_base) + gi * kGrainEntryBytes;
                const std::uint32_t op_off = ReadU32(sblk, gpos);
                const std::uint32_t op = (op_off >> 24U) & 0xFFU;
                if (op != 1U)
                    continue;

                const std::uint32_t rel = op_off & 0x00FFFFFFU;
                const std::uint64_t tone_pos =
                    static_cast<std::uint64_t>(samp_table_off) + static_cast<std::uint64_t>(rel);
                if (tone_pos > sblk_size || kToneMinimumBytes > sblk_size - tone_pos)
                    continue;

                const std::uint32_t adpcm_off =
                    ReadU32(sblk, static_cast<std::size_t>(tone_pos) + 16U);
                if (adpcm_off >= bank->payload_bytes ||
                    (adpcm_off % kBnkAdpcmBlockBytes) != 0U)
                {
                    continue;
                }

                std::size_t block_count = 0U;
                std::size_t scan_pos = static_cast<std::size_t>(adpcm_off);
                while (payload.size() - scan_pos >= kBnkAdpcmBlockBytes &&
                       block_count < kBnkMaximumClipBlocks)
                {
                    ++block_count;
                    const std::uint8_t flags =
                        std::to_integer<std::uint8_t>(payload[scan_pos + 1U]);
                    if ((flags & 0x01U) != 0U)
                        break;
                    scan_pos += kBnkAdpcmBlockBytes;
                }
                if (block_count < kBnkMinimumClipBlocks)
                    continue;

                resolved_offset = adpcm_off;
                resolved_length = static_cast<std::uint32_t>(block_count * kBnkAdpcmBlockBytes);
                resolved = true;
                break;
            }
            if (!resolved)
                continue;

            if (entries.size() >= active_limits.maximum_items)
            {
                return std::unexpected(MakeError(
                    DecodeErrorCode::LimitExceeded, ".BNK SBlk named cues exceed item limit"));
            }
            const std::uint64_t entry_bytes =
                sizeof(BnkNamedCueEntry) + static_cast<std::uint64_t>(name_len);
            if (entry_bytes > active_limits.maximum_output_bytes - retained_output_bytes)
            {
                return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded,
                    ".BNK SBlk named cues exceed output byte limit"));
            }

            std::string cue_name;
            cue_name.reserve(name_len);
            for (std::size_t k = 0U; k < name_len; ++k)
                cue_name.push_back(static_cast<char>(std::to_integer<std::uint8_t>(sblk[pos + k])));

            retained_output_bytes += entry_bytes;
            entries.push_back(BnkNamedCueEntry{
                .name = std::move(cue_name),
                .sound_index = sound_idx,
                .adpcm_byte_offset = resolved_offset,
                .adpcm_byte_length = resolved_length,
            });
        }

        return entries;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(
            DecodeErrorCode::LimitExceeded, ".BNK named cue inspection allocation failed"));
    }
}

asset::DecodeResult<asset::MonoPcm16IR> DecodeBnkNamedCue(
    const std::span<const std::byte> bytes,
    const BnkNamedCueEntry& entry,
    const std::uint32_t sample_rate_hz,
    const asset::DecodeLimits limits)
{
    const DecodeLimits active_limits = TightenLimits(limits);
    if (sample_rate_hz == 0U)
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::Malformed, ".BNK sample_rate_hz must be non-zero"));
    }

    const auto bank = DecodeBnkSoundBank(bytes, active_limits);
    if (!bank)
        return std::unexpected(bank.error());

    if (entry.adpcm_byte_length == 0U)
    {
        return std::unexpected(MakeError(DecodeErrorCode::Malformed,
            ".BNK named cue adpcm_byte_length must be non-zero"));
    }
    if ((entry.adpcm_byte_offset % kBnkAdpcmBlockBytes) != 0U ||
        (entry.adpcm_byte_length % kBnkAdpcmBlockBytes) != 0U)
    {
        return std::unexpected(MakeError(DecodeErrorCode::Malformed,
            ".BNK named cue ADPCM range is not 16-byte aligned"));
    }

    const std::uint64_t payload_bytes = static_cast<std::uint64_t>(bank->payload_bytes);
    const std::uint64_t cue_offset = static_cast<std::uint64_t>(entry.adpcm_byte_offset);
    const std::uint64_t cue_length = static_cast<std::uint64_t>(entry.adpcm_byte_length);
    if (cue_offset > payload_bytes || cue_length > payload_bytes - cue_offset)
    {
        return std::unexpected(MakeError(DecodeErrorCode::Truncated,
            ".BNK named cue ADPCM range exceeds bank payload bounds",
            static_cast<std::uint64_t>(bank->payload_offset) + cue_offset));
    }

    const std::size_t max_cue_bytes = kBnkMaximumClipBlocks * kBnkAdpcmBlockBytes;
    const std::size_t decode_bytes =
        std::min<std::size_t>(static_cast<std::size_t>(entry.adpcm_byte_length), max_cue_bytes);
    const auto payload = bytes.subspan(static_cast<std::size_t>(bank->payload_offset),
        static_cast<std::size_t>(bank->payload_bytes));

    auto decoded = DecodeVagAdpcmBlocks(
        payload.subspan(static_cast<std::size_t>(entry.adpcm_byte_offset), decode_bytes),
        sample_rate_hz, active_limits);
    if (!decoded)
    {
        DecodeError err = std::move(decoded.error());
        if (err.byte_offset.has_value())
        {
            *err.byte_offset +=
                static_cast<std::uint64_t>(bank->payload_offset) + cue_offset;
        }
        return std::unexpected(std::move(err));
    }
    return decoded;
}
} // namespace omega::retail
