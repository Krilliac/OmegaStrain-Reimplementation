#include "omega/retail/bnk_sound_bank_decoder.h"
#include "omega/retail/vag_adpcm_decoder.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <span>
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
} // namespace

int main()
{
    TestBnkSoundBankDecoder();
    TestExtractBnkSoundBankClips();
    if (g_failures != 0)
    {
        std::cerr << "bnk_sound_bank_decoder_tests FAILED (" << g_failures << " failures)\n";
        return 1;
    }
    std::cout << "bnk_sound_bank_decoder_tests PASSED\n";
    return 0;
}
