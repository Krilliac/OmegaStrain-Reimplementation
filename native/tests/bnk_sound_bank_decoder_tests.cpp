#include "omega/retail/bnk_sound_bank_decoder.h"
#include "omega/retail/vag_adpcm_decoder.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{
using omega::asset::DecodeErrorCode;
using omega::asset::DecodeLimits;
using omega::retail::BnkSoundBankIR;
using omega::retail::DecodeBnkSoundBank;

int g_failures = 0;

void Expect(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << message << "\n";
        ++g_failures;
    }
}

void AppendU32(std::vector<std::byte>& out, const std::uint32_t v)
{
    out.push_back(static_cast<std::byte>(v & 0xFFU));
    out.push_back(static_cast<std::byte>((v >> 8U) & 0xFFU));
    out.push_back(static_cast<std::byte>((v >> 16U) & 0xFFU));
    out.push_back(static_cast<std::byte>((v >> 24U) & 0xFFU));
}

void WriteU32At(std::vector<std::byte>& buf, const std::size_t offset, const std::uint32_t v)
{
    buf[offset + 0U] = static_cast<std::byte>(v & 0xFFU);
    buf[offset + 1U] = static_cast<std::byte>((v >> 8U) & 0xFFU);
    buf[offset + 2U] = static_cast<std::byte>((v >> 16U) & 0xFFU);
    buf[offset + 3U] = static_cast<std::byte>((v >> 24U) & 0xFFU);
}

std::vector<std::byte> MakeSyntheticBnk(
    const std::uint32_t table_bytes, const std::uint32_t inner_table_bytes,
    const std::uint32_t payload_bytes, const std::size_t zero_pad_bytes)
{
    std::vector<std::byte> out;
    out.reserve(24U + table_bytes + payload_bytes + zero_pad_bytes);

    // 24-byte outer header
    AppendU32(out, 3U);                  // +0x00 version
    AppendU32(out, 2U);                  // +0x04 type
    AppendU32(out, 24U);                 // +0x08 header_bytes
    AppendU32(out, table_bytes);         // +0x0c table_bytes
    AppendU32(out, 24U + table_bytes);   // +0x10 payload_offset
    AppendU32(out, payload_bytes);       // +0x14 payload_bytes

    // 12-byte inner header at +0x18
    out.push_back(std::byte{'S'});
    out.push_back(std::byte{'B'});
    out.push_back(std::byte{'N'});
    out.push_back(std::byte{'K'});
    AppendU32(out, 3U);                  // +0x1c inner_version
    AppendU32(out, inner_table_bytes);   // +0x20 inner_table_bytes

    // Remaining table bytes
    for (std::uint32_t i = 12U; i < table_bytes; ++i)
        out.push_back(static_cast<std::byte>(i & 0xFFU));

    // ADPCM payload bytes
    for (std::uint32_t i = 0U; i < payload_bytes; ++i)
        out.push_back(static_cast<std::byte>((i * 7U + 3U) & 0xFFU));

    // Zero-only trailing sector padding
    for (std::size_t i = 0U; i < zero_pad_bytes; ++i)
        out.push_back(std::byte{0});

    return out;
}

void TestBnkSoundBankDecoder()
{
    // Valid exact-size .BNK (0 trailing pad bytes)
    {
        const auto bnk = MakeSyntheticBnk(48U, 36U, 160U, 0U);
        const auto res = DecodeBnkSoundBank(bnk);
        Expect(res.has_value(), "exact-size .BNK decodes");
        if (res)
        {
            Expect(res->version == 3U, "version == 3");
            Expect(res->type == 2U, "type == 2");
            Expect(res->table_bytes == 48U, "table_bytes == 48");
            Expect(res->payload_offset == 72U, "payload_offset == 72");
            Expect(res->payload_bytes == 160U, "payload_bytes == 160");
            Expect(res->adpcm_block_count == 10U, "adpcm_block_count == 10");
            Expect((res->inner_tag == std::array<std::uint8_t, 4>{'S', 'B', 'N', 'K'}),
                "inner_tag preserved");
            Expect(res->inner_version == 3U, "inner_version == 3");
            Expect(res->inner_table_bytes == 36U, "inner_table_bytes == 36");
            Expect(res->zero_pad_bytes == 0U, "zero_pad_bytes == 0");
        }
    }

    // Valid sector-padded .BNK (2048-byte total, 12-byte minimum table)
    {
        const std::uint32_t table_bytes = 12U;
        const std::uint32_t payload_bytes = 1024U;
        const std::size_t pad = 2048U - (24U + table_bytes + payload_bytes);
        const auto bnk = MakeSyntheticBnk(table_bytes, 12U, payload_bytes, pad);
        Expect(bnk.size() == 2048U, "sector-padded synthetic .BNK size == 2048");
        const auto res = DecodeBnkSoundBank(bnk);
        Expect(res.has_value(), "sector-padded .BNK decodes");
        if (res)
        {
            Expect(res->adpcm_block_count == 64U, "adpcm_block_count == 64");
            Expect(res->zero_pad_bytes == pad, "zero_pad_bytes exact");
        }
    }

    // Valid zero-length payload boundary and 4-byte minimum inner_table_bytes
    {
        const auto bnk = MakeSyntheticBnk(12U, 4U, 0U, 16U);
        const auto res = DecodeBnkSoundBank(bnk);
        Expect(res.has_value() && res->inner_table_bytes == 4U && res->adpcm_block_count == 0U &&
                   res->zero_pad_bytes == 16U,
            "zero-payload and 4-byte inner_table_bytes .BNK decodes cleanly");
    }

    // Truncated inputs (< 36B and payload extending past EOF)
    {
        const std::vector<std::byte> empty;
        const auto r0 = DecodeBnkSoundBank(empty);
        Expect(!r0 && r0.error().code == DecodeErrorCode::Truncated, "empty .BNK -> Truncated");

        const std::vector<std::byte> short35(35U, std::byte{0});
        const auto r1 = DecodeBnkSoundBank(short35);
        Expect(!r1 && r1.error().code == DecodeErrorCode::Truncated, "35B .BNK -> Truncated");

        auto trunc_payload = MakeSyntheticBnk(32U, 32U, 64U, 0U);
        trunc_payload.pop_back();
        const auto r2 = DecodeBnkSoundBank(trunc_payload);
        Expect(!r2 && r2.error().code == DecodeErrorCode::Truncated,
            "truncated payload -> Truncated");
    }

    // Malformed outer header fields
    {
        auto bad_ver = MakeSyntheticBnk(32U, 32U, 64U, 0U);
        WriteU32At(bad_ver, 0U, 4U);
        const auto r = DecodeBnkSoundBank(bad_ver);
        Expect(!r && r.error().code == DecodeErrorCode::Malformed, "bad version -> Malformed");

        auto bad_type = MakeSyntheticBnk(32U, 32U, 64U, 0U);
        WriteU32At(bad_type, 4U, 1U);
        const auto r2 = DecodeBnkSoundBank(bad_type);
        Expect(!r2 && r2.error().code == DecodeErrorCode::Malformed, "bad type -> Malformed");

        auto bad_hdr = MakeSyntheticBnk(32U, 32U, 64U, 0U);
        WriteU32At(bad_hdr, 8U, 28U);
        const auto r3 = DecodeBnkSoundBank(bad_hdr);
        Expect(!r3 && r3.error().code == DecodeErrorCode::Malformed,
            "bad header_bytes -> Malformed");

        auto bad_tbl = MakeSyntheticBnk(32U, 32U, 64U, 0U);
        WriteU32At(bad_tbl, 12U, 8U);
        WriteU32At(bad_tbl, 16U, 32U);
        const auto r4 = DecodeBnkSoundBank(bad_tbl);
        Expect(!r4 && r4.error().code == DecodeErrorCode::Malformed,
            "table_bytes < 12 -> Malformed");

        auto bad_off = MakeSyntheticBnk(32U, 32U, 64U, 0U);
        WriteU32At(bad_off, 16U, 60U);
        const auto r5 = DecodeBnkSoundBank(bad_off);
        Expect(!r5 && r5.error().code == DecodeErrorCode::Malformed,
            "payload_offset != 24 + table_bytes -> Malformed");

        auto bad_align = MakeSyntheticBnk(32U, 32U, 64U, 16U);
        WriteU32At(bad_align, 20U, 65U);
        const auto r6 = DecodeBnkSoundBank(bad_align);
        Expect(!r6 && r6.error().code == DecodeErrorCode::Malformed,
            "payload_bytes % 16 != 0 -> Malformed");
    }

    // Non-zero trailing sector padding
    {
        auto bad_pad = MakeSyntheticBnk(32U, 32U, 64U, 32U);
        bad_pad[bad_pad.size() - 5U] = std::byte{0x01};
        const auto r = DecodeBnkSoundBank(bad_pad);
        Expect(!r && r.error().code == DecodeErrorCode::Malformed,
            "non-zero trailing pad -> Malformed");
    }

    // Malformed inner header fields
    {
        auto bad_iver = MakeSyntheticBnk(32U, 32U, 64U, 0U);
        WriteU32At(bad_iver, 28U, 2U);
        const auto r = DecodeBnkSoundBank(bad_iver);
        Expect(!r && r.error().code == DecodeErrorCode::Malformed,
            "bad inner_version -> Malformed");

        auto bad_isz_zero = MakeSyntheticBnk(32U, 32U, 64U, 0U);
        WriteU32At(bad_isz_zero, 32U, 0U);
        const auto r2 = DecodeBnkSoundBank(bad_isz_zero);
        Expect(!r2 && r2.error().code == DecodeErrorCode::Malformed,
            "inner_table_bytes == 0 -> Malformed");

        auto bad_isz_small = MakeSyntheticBnk(32U, 32U, 64U, 0U);
        WriteU32At(bad_isz_small, 32U, 3U);
        const auto r2b = DecodeBnkSoundBank(bad_isz_small);
        Expect(!r2b && r2b.error().code == DecodeErrorCode::Malformed,
            "inner_table_bytes < 4 -> Malformed");

        auto bad_isz_big = MakeSyntheticBnk(32U, 32U, 64U, 0U);
        WriteU32At(bad_isz_big, 32U, 36U);
        const auto r3 = DecodeBnkSoundBank(bad_isz_big);
        Expect(!r3 && r3.error().code == DecodeErrorCode::Malformed,
            "inner_table_bytes > table_bytes -> Malformed");
    }

    // Tight DecodeLimits
    {
        const auto bnk = MakeSyntheticBnk(32U, 32U, 64U, 0U);

        DecodeLimits lim_in{};
        lim_in.maximum_input_bytes = 64U;
        const auto r_in = DecodeBnkSoundBank(bnk, lim_in);
        Expect(!r_in && r_in.error().code == DecodeErrorCode::LimitExceeded,
            ".BNK input limit exceeded");

        DecodeLimits lim_out{};
        lim_out.maximum_output_bytes = 8U;
        const auto r_out = DecodeBnkSoundBank(bnk, lim_out);
        Expect(!r_out && r_out.error().code == DecodeErrorCode::LimitExceeded,
            ".BNK output limit exceeded");
    }
}

std::array<std::byte, 16> MakeAdpcmBlock(
    const std::uint8_t predictor, const std::uint8_t shift, const std::uint8_t flags,
    const std::uint8_t fill_nibble_pair)
{
    std::array<std::byte, 16> block{};
    block[0] = static_cast<std::byte>(((predictor & 0x0FU) << 4U) | (shift & 0x0FU));
    block[1] = static_cast<std::byte>(flags);
    for (std::size_t i = 2U; i < 16U; ++i)
        block[i] = static_cast<std::byte>(fill_nibble_pair);
    return block;
}

std::vector<std::byte> MakeBnkWithAdpcmBlocks(
    const std::span<const std::array<std::byte, 16>> blocks, const std::size_t zero_pad_bytes = 0U)
{
    constexpr std::uint32_t kTableBytes = 16U;
    const auto payload_bytes = static_cast<std::uint32_t>(blocks.size() * 16U);
    std::vector<std::byte> out;
    out.reserve(24U + kTableBytes + payload_bytes + zero_pad_bytes);

    AppendU32(out, 3U);
    AppendU32(out, 2U);
    AppendU32(out, 24U);
    AppendU32(out, kTableBytes);
    AppendU32(out, 24U + kTableBytes);
    AppendU32(out, payload_bytes);

    out.push_back(std::byte{'S'});
    out.push_back(std::byte{'B'});
    out.push_back(std::byte{'N'});
    out.push_back(std::byte{'K'});
    AppendU32(out, 3U);
    AppendU32(out, 12U);
    AppendU32(out, 0U);

    for (const auto& blk : blocks)
        out.insert(out.end(), blk.begin(), blk.end());
    out.resize(out.size() + zero_pad_bytes, std::byte{0});
    return out;
}

void TestExtractBnkSoundBankClips()
{
    using omega::retail::ExtractBnkSoundBankClips;

    std::vector<std::array<std::byte, 16>> blocks;
    // Segment 0: 1-block SPU2 lead-out (flags 0x07 -> < 4 blocks, must be skipped)
    blocks.push_back(MakeAdpcmBlock(0U, 2U, 0x07U, 0x71U));
    // Segment 1: 3-block short fragment (< 4 blocks, must be skipped)
    blocks.push_back(MakeAdpcmBlock(1U, 2U, 0x02U, 0x62U));
    blocks.push_back(MakeAdpcmBlock(1U, 2U, 0x02U, 0x62U));
    blocks.push_back(MakeAdpcmBlock(1U, 2U, 0x03U, 0x62U));
    // Segment 2: 4-block near-silent clip (peak < 64, shift=12 & nibble=0x11 -> +-1, must be skipped)
    blocks.push_back(MakeAdpcmBlock(0U, 12U, 0x00U, 0x11U));
    blocks.push_back(MakeAdpcmBlock(0U, 12U, 0x00U, 0x11U));
    blocks.push_back(MakeAdpcmBlock(0U, 12U, 0x00U, 0x11U));
    blocks.push_back(MakeAdpcmBlock(0U, 12U, 0x01U, 0x11U));
    // Segment 3: valid 5-block combat cue A (loud, end flag on block 4)
    std::vector<std::byte> expected_a_raw;
    for (std::size_t i = 0U; i < 5U; ++i)
    {
        const auto blk = MakeAdpcmBlock(2U, 3U, i == 4U ? 0x01U : 0x00U, 0x5AU);
        blocks.push_back(blk);
        expected_a_raw.insert(expected_a_raw.end(), blk.begin(), blk.end());
    }
    // Segment 4: valid 6-block UI cue B (distinct waveform, end flag on block 5)
    for (std::size_t i = 0U; i < 6U; ++i)
        blocks.push_back(MakeAdpcmBlock(1U, 4U, i == 5U ? 0x03U : 0x02U, 0x3CU));

    const auto bnk = MakeBnkWithAdpcmBlocks(blocks, 64U);
    const auto clips = ExtractBnkSoundBankClips(bnk, 16U, 22050U);
    Expect(clips.has_value() && clips->size() == 2U,
        "ExtractBnkSoundBankClips skips <4-block and <64-peak clips and extracts 2 valid clips");
    if (clips && clips->size() == 2U)
    {
        const auto ref_a = omega::retail::DecodeVagAdpcmBlocks(expected_a_raw, 22050U);
        Expect(ref_a.has_value() && (*clips)[0] == *ref_a,
            "extracted .BNK clip 0 matches DecodeVagAdpcmBlocks byte-for-byte");
        Expect((*clips)[0].samples.size() == 5U * 28U && (*clips)[1].samples.size() == 6U * 28U,
            "extracted .BNK clips preserve exact segmented block counts");
    }

    // max_clips bound
    const auto one_clip = ExtractBnkSoundBankClips(bnk, 1U, 22050U);
    Expect(one_clip.has_value() && one_clip->size() == 1U,
        "ExtractBnkSoundBankClips honors max_clips=1");
    const auto zero_clips = ExtractBnkSoundBankClips(bnk, 0U, 22050U);
    Expect(zero_clips.has_value() && zero_clips->empty(),
        "ExtractBnkSoundBankClips honors max_clips=0");

    // Long ambient stream (> kBnkMaximumClipBlocks = 600) is capped cleanly to 600 blocks
    {
        std::vector<std::array<std::byte, 16>> long_blocks;
        long_blocks.reserve(640U);
        for (std::size_t i = 0U; i < 640U; ++i)
            long_blocks.push_back(MakeAdpcmBlock(1U, 4U, i == 639U ? 0x01U : 0x00U, 0x4BU));
        const auto long_bnk = MakeBnkWithAdpcmBlocks(long_blocks);
        const auto capped = ExtractBnkSoundBankClips(long_bnk, 4U, 22050U);
        Expect(capped.has_value() && capped->size() == 1U &&
                   (*capped)[0].samples.size() == omega::retail::kBnkMaximumClipBlocks * 28U,
            "ExtractBnkSoundBankClips caps overly long ambient segments at kBnkMaximumClipBlocks");
    }

    // Error paths: zero sample rate, invalid ADPCM predictor, tight output limit
    {
        const auto bad_rate = ExtractBnkSoundBankClips(bnk, 4U, 0U);
        Expect(!bad_rate && bad_rate.error().code == DecodeErrorCode::Malformed,
            "ExtractBnkSoundBankClips rejects zero sample_rate_hz");

        std::vector<std::array<std::byte, 16>> bad_pred_blocks{
            MakeAdpcmBlock(7U, 3U, 0x00U, 0x5AU),
            MakeAdpcmBlock(1U, 3U, 0x00U, 0x5AU),
            MakeAdpcmBlock(1U, 3U, 0x00U, 0x5AU),
            MakeAdpcmBlock(1U, 3U, 0x01U, 0x5AU),
        };
        const auto bad_pred_res = ExtractBnkSoundBankClips(MakeBnkWithAdpcmBlocks(bad_pred_blocks));
        Expect(!bad_pred_res && bad_pred_res.error().code == DecodeErrorCode::UnsupportedVariant,
            "ExtractBnkSoundBankClips rejects unsupported ADPCM predictor");

        DecodeLimits tight_out{};
        tight_out.maximum_output_bytes = 64U;
        const auto tight_res = ExtractBnkSoundBankClips(bnk, 4U, 22050U, tight_out);
        Expect(!tight_res && tight_res.error().code == DecodeErrorCode::LimitExceeded,
            "ExtractBnkSoundBankClips enforces DecodeLimits::maximum_output_bytes");
    }
}

void WriteU16At(std::vector<std::byte>& buf, const std::size_t offset, const std::uint16_t v)
{
    buf[offset + 0U] = static_cast<std::byte>(v & 0xFFU);
    buf[offset + 1U] = static_cast<std::byte>((v >> 8U) & 0xFFU);
}

struct SyntheticSblkCueSpec
{
    std::string name;
    std::vector<std::array<std::byte, 16>> blocks;
    bool prepend_non_tone_grain = false;
    bool empty_negative_grain_off = false;
    bool only_non_tone_grain = false;
    std::uint32_t override_adpcm_off = std::numeric_limits<std::uint32_t>::max();
    std::uint32_t override_tone_rel = std::numeric_limits<std::uint32_t>::max();
    std::uint32_t override_sound_index = std::numeric_limits<std::uint32_t>::max();
    std::int32_t override_grain_off = 0;
    bool use_override_grain_off = false;
};

struct BuiltSyntheticSblkBnk
{
    std::vector<std::byte> bnk_bytes;
    std::vector<std::vector<std::byte>> cue_raw_adpcm;
    std::vector<std::uint32_t> cue_adpcm_offsets;
};

BuiltSyntheticSblkBnk MakeSyntheticSblkBnk(
    const std::vector<SyntheticSblkCueSpec>& specs,
    const bool include_empty_name_slot = true,
    const std::size_t zero_pad_bytes = 32U)
{
    BuiltSyntheticSblkBnk built;
    std::vector<std::byte> payload;
    built.cue_raw_adpcm.resize(specs.size());
    built.cue_adpcm_offsets.resize(specs.size(), 0U);

    for (std::size_t i = 0U; i < specs.size(); ++i)
    {
        built.cue_adpcm_offsets[i] = static_cast<std::uint32_t>(payload.size());
        for (const auto& blk : specs[i].blocks)
        {
            payload.insert(payload.end(), blk.begin(), blk.end());
            built.cue_raw_adpcm[i].insert(built.cue_raw_adpcm[i].end(), blk.begin(), blk.end());
        }
    }

    // Build SBlk v3 inner table:
    // [0x00..0x40) header
    // [sound_table] sound_count * 12 bytes
    // [grain_table] variable * 8 bytes
    // [samp_table]  tone_count * 24 bytes
    // [name_table]  16-byte header (recs_rel=16) + records * 20 bytes
    std::vector<std::byte> sblk(0x40U, std::byte{0});
    sblk[0] = std::byte{'S'};
    sblk[1] = std::byte{'B'};
    sblk[2] = std::byte{'l'};
    sblk[3] = std::byte{'k'};
    WriteU32At(sblk, 4U, 3U);     // inner_version = 3
    WriteU32At(sblk, 8U, 0x40U);  // inner_table_bytes = 0x40
    WriteU16At(sblk, 0x16U, static_cast<std::uint16_t>(specs.size()));

    const auto sound_table_off = static_cast<std::uint32_t>(sblk.size());
    sblk.resize(sblk.size() + specs.size() * 12U, std::byte{0});

    const auto grain_table_off = static_cast<std::uint32_t>(sblk.size());
    std::vector<std::byte> grain_bytes;
    std::vector<std::byte> tone_bytes;

    for (std::size_t i = 0U; i < specs.size(); ++i)
    {
        const auto& spec = specs[i];
        const std::size_t snd_pos = sound_table_off + i * 12U;
        if (spec.empty_negative_grain_off)
        {
            WriteU32At(sblk, snd_pos + 4U, 0U);
            WriteU32At(sblk, snd_pos + 8U, static_cast<std::uint32_t>(-8));
            continue;
        }
        if (spec.use_override_grain_off)
        {
            WriteU32At(sblk, snd_pos + 4U, 1U);
            WriteU32At(sblk, snd_pos + 8U, static_cast<std::uint32_t>(spec.override_grain_off));
            continue;
        }

        const auto g_off = static_cast<std::uint32_t>(grain_bytes.size());
        std::uint32_t g_cnt = 0U;
        if (spec.prepend_non_tone_grain || spec.only_non_tone_grain)
        {
            AppendU32(grain_bytes, (27U << 24U) | 25U);
            AppendU32(grain_bytes, 0U);
            ++g_cnt;
        }
        if (!spec.only_non_tone_grain)
        {
            const std::uint32_t tone_rel =
                (spec.override_tone_rel != std::numeric_limits<std::uint32_t>::max())
                    ? spec.override_tone_rel
                    : static_cast<std::uint32_t>(tone_bytes.size());
            if (spec.override_tone_rel == std::numeric_limits<std::uint32_t>::max())
            {
                const std::uint32_t adpcm_off =
                    (spec.override_adpcm_off != std::numeric_limits<std::uint32_t>::max())
                        ? spec.override_adpcm_off
                        : built.cue_adpcm_offsets[i];
                const std::size_t tbase = tone_bytes.size();
                tone_bytes.resize(tbase + 24U, std::byte{0});
                WriteU32At(tone_bytes, tbase + 16U, adpcm_off);
            }
            AppendU32(grain_bytes, (1U << 24U) | (tone_rel & 0x00FFFFFFU));
            AppendU32(grain_bytes, 0U);
            ++g_cnt;
        }
        WriteU32At(sblk, snd_pos + 4U, g_cnt);
        WriteU32At(sblk, snd_pos + 8U, g_off);
    }

    sblk.insert(sblk.end(), grain_bytes.begin(), grain_bytes.end());
    const auto samp_table_off = static_cast<std::uint32_t>(sblk.size());
    sblk.insert(sblk.end(), tone_bytes.begin(), tone_bytes.end());

    const auto name_tbl_off = static_cast<std::uint32_t>(sblk.size());
    // 16-byte name table header (h0=0, h1=0, recs_rel=16, pad=0)
    AppendU32(sblk, 0U);
    AppendU32(sblk, 0U);
    AppendU32(sblk, 16U);
    AppendU32(sblk, 0U);

    if (include_empty_name_slot)
    {
        // Empty hash slot (first byte == 0) must be skipped cleanly.
        sblk.resize(sblk.size() + 20U, std::byte{0});
    }

    for (std::size_t i = 0U; i < specs.size(); ++i)
    {
        const std::size_t rec_pos = sblk.size();
        sblk.resize(rec_pos + 20U, std::byte{0});
        const std::size_t copy_len = std::min<std::size_t>(specs[i].name.size(), 16U);
        for (std::size_t k = 0U; k < copy_len; ++k)
            sblk[rec_pos + k] = static_cast<std::byte>(specs[i].name[k]);
        const std::uint32_t sidx =
            (specs[i].override_sound_index != std::numeric_limits<std::uint32_t>::max())
                ? specs[i].override_sound_index
                : static_cast<std::uint32_t>(i);
        WriteU32At(sblk, rec_pos + 16U, sidx);
    }
    const auto name_tbl_end = static_cast<std::uint32_t>(sblk.size());

    WriteU32At(sblk, 0x1CU, sound_table_off);
    WriteU32At(sblk, 0x20U, grain_table_off);
    WriteU32At(sblk, 0x34U, samp_table_off);
    WriteU32At(sblk, 0x38U, name_tbl_off);
    WriteU32At(sblk, 0x3CU, name_tbl_end);

    const auto table_bytes = static_cast<std::uint32_t>(sblk.size());
    const auto payload_bytes = static_cast<std::uint32_t>(payload.size());
    built.bnk_bytes.reserve(24U + table_bytes + payload_bytes + zero_pad_bytes);
    AppendU32(built.bnk_bytes, 3U);
    AppendU32(built.bnk_bytes, 2U);
    AppendU32(built.bnk_bytes, 24U);
    AppendU32(built.bnk_bytes, table_bytes);
    AppendU32(built.bnk_bytes, 24U + table_bytes);
    AppendU32(built.bnk_bytes, payload_bytes);
    built.bnk_bytes.insert(built.bnk_bytes.end(), sblk.begin(), sblk.end());
    built.bnk_bytes.insert(built.bnk_bytes.end(), payload.begin(), payload.end());
    built.bnk_bytes.resize(built.bnk_bytes.size() + zero_pad_bytes, std::byte{0});
    return built;
}

std::vector<std::array<std::byte, 16>> MakeCueBlocks(
    const std::size_t count, const std::uint8_t predictor, const std::uint8_t shift,
    const std::uint8_t nibble_pair)
{
    std::vector<std::array<std::byte, 16>> blocks;
    blocks.reserve(count);
    for (std::size_t i = 0U; i < count; ++i)
    {
        blocks.push_back(
            MakeAdpcmBlock(predictor, shift, i + 1U == count ? 0x01U : 0x00U, nibble_pair));
    }
    return blocks;
}

void TestInspectAndDecodeBnkNamedCues()
{
    using omega::retail::BnkNamedCueEntry;
    using omega::retail::DecodeBnkNamedCue;
    using omega::retail::InspectBnkNamedCues;

    // 1. Happy path: 9 valid named SBlk v3 cues interleaved with skipped/bad entries.
    const std::vector<SyntheticSblkCueSpec> specs{
        {.name = "G_RIFLE_TEST",
            .blocks = MakeCueBlocks(5U, 1U, 3U, 0x5AU),
            .prepend_non_tone_grain = true},
        {.name = "EMPTY_NEG_GOFF", .blocks = {}, .empty_negative_grain_off = true},
        {.name = "G_PISTOL_TEST", .blocks = MakeCueBlocks(6U, 2U, 3U, 0x3CU)},
        {.name = "NO_OP1_GRAIN",
            .blocks = MakeCueBlocks(5U, 1U, 3U, 0x44U),
            .only_non_tone_grain = true},
        {.name = "G_RIFLE_RELOAD", .blocks = MakeCueBlocks(7U, 1U, 4U, 0x69U)},
        {.name = "TOO_SHORT_3BLK", .blocks = MakeCueBlocks(3U, 1U, 3U, 0x5AU)},
        {.name = "G_RIFLE_DRYFIRE", .blocks = MakeCueBlocks(4U, 2U, 4U, 0x2DU)},
        {.name = "BAD_ADPCM_ALIGN",
            .blocks = MakeCueBlocks(5U, 1U, 3U, 0x5AU),
            .override_adpcm_off = 5U},
        {.name = "T_FLESH_HIT", .blocks = MakeCueBlocks(5U, 3U, 3U, 0x73U)},
        {.name = "BAD_ADPCM_OOB",
            .blocks = MakeCueBlocks(5U, 1U, 3U, 0x5AU),
            .override_adpcm_off = 0x00100000U},
        {.name = "F_CONCRETE", .blocks = MakeCueBlocks(8U, 1U, 3U, 0x4EU)},
        {.name = "BAD_SOUND_IDX",
            .blocks = MakeCueBlocks(5U, 1U, 3U, 0x5AU),
            .override_sound_index = 999U},
        {.name = "GS_SELECT", .blocks = MakeCueBlocks(6U, 2U, 4U, 0x1FU)},
        {.name = "BAD_TONE_REL",
            .blocks = MakeCueBlocks(5U, 1U, 3U, 0x5AU),
            .override_tone_rel = 0x000FFFF0U},
        {.name = "GS_OBJTIV_DONE", .blocks = MakeCueBlocks(9U, 1U, 3U, 0x62U)},
        {.name = "NEG_INT32_MIN",
            .blocks = {},
            .override_grain_off = std::numeric_limits<std::int32_t>::min(),
            .use_override_grain_off = true},
        {.name = "POS_INT32_MAX",
            .blocks = {},
            .override_grain_off = std::numeric_limits<std::int32_t>::max(),
            .use_override_grain_off = true},
        {.name = "V_NPC_DETH", .blocks = MakeCueBlocks(10U, 2U, 3U, 0x7AU)},
    };
    const std::array<std::size_t, 9> expected_spec_indices{
        0U, 2U, 4U, 6U, 8U, 10U, 12U, 14U, 17U};

    const auto built = MakeSyntheticSblkBnk(specs);
    const auto inspected = InspectBnkNamedCues(built.bnk_bytes);
    Expect(inspected.has_value() && inspected->size() == expected_spec_indices.size(),
        "InspectBnkNamedCues resolves exactly the 9 valid named SBlk v3 cues and skips invalid/short ones");
    if (inspected && inspected->size() == expected_spec_indices.size())
    {
        for (std::size_t i = 0U; i < expected_spec_indices.size(); ++i)
        {
            const std::size_t si = expected_spec_indices[i];
            const BnkNamedCueEntry& entry = (*inspected)[i];
            Expect(entry.name == specs[si].name &&
                       entry.sound_index == static_cast<std::uint32_t>(si) &&
                       entry.adpcm_byte_offset == built.cue_adpcm_offsets[si] &&
                       entry.adpcm_byte_length ==
                           static_cast<std::uint32_t>(built.cue_raw_adpcm[si].size()),
                "InspectBnkNamedCues preserves exact cue name, sound_index, and ADPCM byte range");

            const auto decoded = DecodeBnkNamedCue(built.bnk_bytes, entry, 22050U);
            const auto expected_pcm =
                omega::retail::DecodeVagAdpcmBlocks(built.cue_raw_adpcm[si], 22050U);
            Expect(decoded.has_value() && expected_pcm.has_value() && *decoded == *expected_pcm,
                "DecodeBnkNamedCue decodes exact PCM16 waveform matching DecodeVagAdpcmBlocks");
        }
    }

    // 2. Fail-soft for minimal/synthetic .BNK without SBlk v3 name table.
    {
        const auto minimal = MakeSyntheticBnk(48U, 36U, 160U, 0U);
        const auto r_sbnk = InspectBnkNamedCues(minimal);
        Expect(r_sbnk.has_value() && r_sbnk->empty(),
            "InspectBnkNamedCues returns empty cleanly for non-SBlk inner tag");

        auto short_sblk = MakeSyntheticBnk(48U, 36U, 160U, 0U);
        short_sblk[24U] = std::byte{'S'};
        short_sblk[25U] = std::byte{'B'};
        short_sblk[26U] = std::byte{'l'};
        short_sblk[27U] = std::byte{'k'};
        const auto r_short = InspectBnkNamedCues(short_sblk);
        Expect(r_short.has_value() && r_short->empty(),
            "InspectBnkNamedCues returns empty cleanly when SBlk table_bytes < 0x40");

        auto no_name_tbl = built.bnk_bytes;
        WriteU32At(no_name_tbl, 24U + 0x38U, 0U);
        WriteU32At(no_name_tbl, 24U + 0x3CU, 0U);
        const auto r_noname = InspectBnkNamedCues(no_name_tbl);
        Expect(r_noname.has_value() && r_noname->empty(),
            "InspectBnkNamedCues returns empty cleanly when SBlk name_tbl_off == 0");
    }

    // 3. Long cue (> kBnkMaximumClipBlocks = 600) is capped cleanly in both inspect & decode.
    {
        const auto long_built = MakeSyntheticSblkBnk(
            {{.name = "G_LONG_STREAM", .blocks = MakeCueBlocks(640U, 1U, 4U, 0x4BU)}}, false, 0U);
        const auto long_insp = InspectBnkNamedCues(long_built.bnk_bytes);
        Expect(long_insp.has_value() && long_insp->size() == 1U &&
                   (*long_insp)[0].adpcm_byte_length ==
                       omega::retail::kBnkMaximumClipBlocks * omega::retail::kBnkAdpcmBlockBytes,
            "InspectBnkNamedCues caps overly long cue length at kBnkMaximumClipBlocks");

        BnkNamedCueEntry full_span{
            .name = "G_LONG_STREAM",
            .sound_index = 0U,
            .adpcm_byte_offset = 0U,
            .adpcm_byte_length = 640U * 16U,
        };
        const auto capped_pcm = DecodeBnkNamedCue(long_built.bnk_bytes, full_span, 22050U);
        Expect(capped_pcm.has_value() &&
                   capped_pcm->samples.size() == omega::retail::kBnkMaximumClipBlocks * 28U,
            "DecodeBnkNamedCue caps in-bounds long cues at kBnkMaximumClipBlocks");
    }

    // 4. Malformed SBlk header offsets & DecodeLimits fail closed.
    {
        auto bad_name_end = built.bnk_bytes;
        WriteU32At(bad_name_end, 24U + 0x3CU, 0x00FFFFFFU);
        const auto r1 = InspectBnkNamedCues(bad_name_end);
        Expect(!r1 && r1.error().code == DecodeErrorCode::Malformed,
            "InspectBnkNamedCues rejects out-of-range name_tbl_end");

        auto bad_name_order = built.bnk_bytes;
        WriteU32At(bad_name_order, 24U + 0x38U, 0x80U);
        WriteU32At(bad_name_order, 24U + 0x3CU, 0x60U);
        const auto r2 = InspectBnkNamedCues(bad_name_order);
        Expect(!r2 && r2.error().code == DecodeErrorCode::Malformed,
            "InspectBnkNamedCues rejects name_tbl_end < name_tbl_off");

        auto bad_recs_rel = built.bnk_bytes;
        const std::uint32_t orig_name_off =
            static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bad_recs_rel[24U + 0x38U])) |
            (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bad_recs_rel[24U + 0x39U])) << 8U) |
            (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bad_recs_rel[24U + 0x3AU])) << 16U) |
            (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bad_recs_rel[24U + 0x3BU])) << 24U);
        WriteU32At(bad_recs_rel, 24U + static_cast<std::size_t>(orig_name_off) + 8U, 0x00FFFFFFU);
        const auto r2b = InspectBnkNamedCues(bad_recs_rel);
        Expect(!r2b && r2b.error().code == DecodeErrorCode::Malformed,
            "InspectBnkNamedCues rejects out-of-range name record table offset");

        auto bad_snd_tbl = built.bnk_bytes;
        WriteU32At(bad_snd_tbl, 24U + 0x1CU, 0xFFFFFFFCU);
        const auto r3 = InspectBnkNamedCues(bad_snd_tbl);
        Expect(!r3 && r3.error().code == DecodeErrorCode::Malformed,
            "InspectBnkNamedCues rejects overflowing sound_table_off");

        auto bad_grain_tbl = built.bnk_bytes;
        WriteU32At(bad_grain_tbl, 24U + 0x20U, 0x00FFFFFFU);
        const auto r4 = InspectBnkNamedCues(bad_grain_tbl);
        Expect(!r4 && r4.error().code == DecodeErrorCode::Malformed,
            "InspectBnkNamedCues rejects out-of-range grain_table_off");

        auto bad_samp_tbl = built.bnk_bytes;
        WriteU32At(bad_samp_tbl, 24U + 0x34U, 0x00FFFFFFU);
        const auto r5 = InspectBnkNamedCues(bad_samp_tbl);
        Expect(!r5 && r5.error().code == DecodeErrorCode::Malformed,
            "InspectBnkNamedCues rejects out-of-range samp_table_off");

        DecodeLimits lim_str{};
        lim_str.maximum_string_bytes = 4U;
        const auto r_str = InspectBnkNamedCues(built.bnk_bytes, lim_str);
        Expect(!r_str && r_str.error().code == DecodeErrorCode::LimitExceeded,
            "InspectBnkNamedCues enforces maximum_string_bytes");

        DecodeLimits lim_items{};
        lim_items.maximum_items = 2U;
        const auto r_items = InspectBnkNamedCues(built.bnk_bytes, lim_items);
        Expect(!r_items && r_items.error().code == DecodeErrorCode::LimitExceeded,
            "InspectBnkNamedCues enforces maximum_items");

        DecodeLimits lim_out{};
        lim_out.maximum_output_bytes = 64U;
        const auto r_out = InspectBnkNamedCues(built.bnk_bytes, lim_out);
        Expect(!r_out && r_out.error().code == DecodeErrorCode::LimitExceeded,
            "InspectBnkNamedCues enforces maximum_output_bytes");
    }

    // 5. DecodeBnkNamedCue bounds, overflow, alignment, predictor, and limit failure paths.
    {
        const BnkNamedCueEntry valid_entry =
            (inspected && !inspected->empty())
                ? (*inspected)[0]
                : BnkNamedCueEntry{.name = "FALLBACK", .adpcm_byte_offset = 0U, .adpcm_byte_length = 64U};

        const auto r_rate = DecodeBnkNamedCue(built.bnk_bytes, valid_entry, 0U);
        Expect(!r_rate && r_rate.error().code == DecodeErrorCode::Malformed,
            "DecodeBnkNamedCue rejects zero sample_rate_hz");

        BnkNamedCueEntry zero_len = valid_entry;
        zero_len.adpcm_byte_length = 0U;
        const auto r_zlen = DecodeBnkNamedCue(built.bnk_bytes, zero_len);
        Expect(!r_zlen && r_zlen.error().code == DecodeErrorCode::Malformed,
            "DecodeBnkNamedCue rejects zero adpcm_byte_length");

        BnkNamedCueEntry bad_align = valid_entry;
        bad_align.adpcm_byte_offset = 4U;
        const auto r_align = DecodeBnkNamedCue(built.bnk_bytes, bad_align);
        Expect(!r_align && r_align.error().code == DecodeErrorCode::Malformed,
            "DecodeBnkNamedCue rejects unaligned adpcm_byte_offset");

        BnkNamedCueEntry wrap_overflow{
            .name = "OVERFLOW",
            .sound_index = 0U,
            .adpcm_byte_offset = 0xFFFFFFF0U,
            .adpcm_byte_length = 0x20U,
        };
        const auto r_wrap = DecodeBnkNamedCue(built.bnk_bytes, wrap_overflow);
        Expect(!r_wrap && r_wrap.error().code == DecodeErrorCode::Truncated,
            "DecodeBnkNamedCue rejects uint32 offset+length wraparound fail-closed");

        BnkNamedCueEntry past_eof = valid_entry;
        past_eof.adpcm_byte_length = 0x00100000U;
        const auto r_eof = DecodeBnkNamedCue(built.bnk_bytes, past_eof);
        Expect(!r_eof && r_eof.error().code == DecodeErrorCode::Truncated,
            "DecodeBnkNamedCue rejects cue range extending past payload EOF");

        DecodeLimits tight_out{};
        tight_out.maximum_output_bytes = 64U;
        const auto r_lim = DecodeBnkNamedCue(built.bnk_bytes, valid_entry, 22050U, tight_out);
        Expect(!r_lim && r_lim.error().code == DecodeErrorCode::LimitExceeded,
            "DecodeBnkNamedCue enforces maximum_output_bytes");

        const auto bad_pred_bnk = MakeSyntheticSblkBnk(
            {{.name = "G_BAD_PRED", .blocks = MakeCueBlocks(4U, 7U, 3U, 0x5AU)}}, false, 0U);
        const auto bad_pred_cues = InspectBnkNamedCues(bad_pred_bnk.bnk_bytes);
        Expect(bad_pred_cues.has_value() && bad_pred_cues->size() == 1U,
            "bad-predictor SBlk cue inspects structurally before ADPCM decode");
        if (bad_pred_cues && bad_pred_cues->size() == 1U)
        {
            const auto r_pred = DecodeBnkNamedCue(bad_pred_bnk.bnk_bytes, (*bad_pred_cues)[0]);
            Expect(!r_pred && r_pred.error().code == DecodeErrorCode::UnsupportedVariant,
                "DecodeBnkNamedCue rejects unsupported ADPCM predictor");
        }
    }
}
} // namespace

int main()
{
    TestBnkSoundBankDecoder();
    TestExtractBnkSoundBankClips();
    TestInspectAndDecodeBnkNamedCues();
    if (g_failures != 0)
    {
        std::cerr << "bnk_sound_bank_decoder_tests FAILED (" << g_failures << " failures)\n";
        return 1;
    }
    std::cout << "bnk_sound_bank_decoder_tests PASSED\n";
    return 0;
}
