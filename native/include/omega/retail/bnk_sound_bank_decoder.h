#pragma once

#include "omega/asset/audio_ir.h"
#include "omega/asset/decode.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace omega::retail
{
// PROVISIONAL / STRUCTURAL CANDIDATE DECODER.
// Decodes retail .BNK sound bank outer/inner container headers and validates bounded PS2 SPU2
// ADPCM payload framing and zero-only trailing sector padding into an owned project IR. Assigns
// no verified retail voice mapping, patch table, or audio playback parity semantics.

inline constexpr std::size_t kBnkOuterHeaderBytes = 24U;
inline constexpr std::size_t kBnkInnerHeaderBytes = 12U;
inline constexpr std::size_t kBnkMinimumBytes = kBnkOuterHeaderBytes + kBnkInnerHeaderBytes;
inline constexpr std::uint32_t kBnkMinimumInnerTableBytes = 4U;
inline constexpr std::uint32_t kBnkExpectedVersion = 3U;
inline constexpr std::uint32_t kBnkExpectedType = 2U;
inline constexpr std::uint32_t kBnkExpectedInnerVersion = 3U;
inline constexpr std::uint32_t kBnkAdpcmBlockBytes = 16U;
inline constexpr std::size_t kBnkMinimumClipBlocks = 4U;
inline constexpr std::size_t kBnkMaximumClipBlocks = 600U;
inline constexpr std::int32_t kBnkMinimumClipPeakSample = 64;
inline constexpr std::array<std::uint8_t, 4> kBnkSblkInnerTag{'S', 'B', 'l', 'k'};
inline constexpr std::size_t kBnkSblkMinimumTableBytes = 0x40U;

struct BnkSoundBankIR
{
    std::uint32_t version = 0U;
    std::uint32_t type = 0U;
    std::uint32_t table_bytes = 0U;
    std::uint32_t payload_offset = 0U;
    std::uint32_t payload_bytes = 0U;
    std::uint32_t adpcm_block_count = 0U;
    std::array<std::uint8_t, 4> inner_tag{};
    std::uint32_t inner_version = 0U;
    std::uint32_t inner_table_bytes = 0U;
    std::uint64_t zero_pad_bytes = 0U;

    bool operator==(const BnkSoundBankIR&) const = default;
};

struct BnkNamedCueEntry
{
    std::string name;
    std::uint32_t sound_index = 0U;
    std::uint32_t adpcm_byte_offset = 0U;
    std::uint32_t adpcm_byte_length = 0U;

    bool operator==(const BnkNamedCueEntry&) const = default;
};

// [any worker thread; reentrant] Decodes a binary .BNK sound bank envelope:
// 24-byte outer header ([version=3, type=2, header_bytes=24, table_bytes>=12,
// payload_offset=24+table_bytes, payload_bytes (16-byte aligned)]), 12-byte inner header at +0x18
// ([4B inner_tag, inner_version=3, inner_table_bytes in 4..table_bytes]), bounded payload extent,
// and zero-only trailing sector padding. Rejects truncated, misaligned, non-zero-padded, invalid
// header, and DecodeLimits-exceeding inputs.
[[nodiscard]] asset::DecodeResult<BnkSoundBankIR> DecodeBnkSoundBank(
    std::span<const std::byte> bnk_bytes, asset::DecodeLimits limits = {});

// [any worker thread; reentrant] Validates a .BNK sound bank via DecodeBnkSoundBank, segments
// 16-byte PS2 SPU2 ADPCM payload blocks on the end-of-sample flag ((block[1] & 0x01) != 0),
// skips < 4-block silent lead-outs and clips whose peak absolute PCM16 sample is < 64, caps
// per-clip length to kBnkMaximumClipBlocks (600 blocks, ~0.76s at 22050 Hz), and decodes up to
// max_clips owned MonoPcm16IR clips via DecodeVagAdpcmBlocks.
[[nodiscard]] asset::DecodeResult<std::vector<asset::MonoPcm16IR>> ExtractBnkSoundBankClips(
    std::span<const std::byte> bytes,
    std::size_t max_clips = 16U,
    std::uint32_t sample_rate_hz = 22050U,
    asset::DecodeLimits limits = {});

// [any worker thread; reentrant] Validates a .BNK sound bank via DecodeBnkSoundBank and inspects
// an embedded SBlk v3 cue-name table (inner_tag == "SBlk", table_bytes >= 0x40, non-zero name
// table) to resolve each named sound's first valid tone-grain (op == 1) PS2 SPU2 ADPCM payload
// range (skipping sounds with no valid tone grain or < kBnkMinimumClipBlocks blocks, and capping
// each cue length to kBnkMaximumClipBlocks blocks). Returns an empty vector cleanly for minimal
// or synthetic .BNK containers that do not carry an SBlk v3 name table.
[[nodiscard]] asset::DecodeResult<std::vector<BnkNamedCueEntry>> InspectBnkNamedCues(
    std::span<const std::byte> bytes, asset::DecodeLimits limits = {});

// [any worker thread; reentrant] Validates a .BNK sound bank via DecodeBnkSoundBank and `entry`
// ADPCM payload bounds (non-empty, 16-byte aligned, inside payload, capped to
// kBnkMaximumClipBlocks * kBnkAdpcmBlockBytes), then decodes that single cue via
// DecodeVagAdpcmBlocks into an owned MonoPcm16IR.
[[nodiscard]] asset::DecodeResult<asset::MonoPcm16IR> DecodeBnkNamedCue(
    std::span<const std::byte> bytes,
    const BnkNamedCueEntry& entry,
    std::uint32_t sample_rate_hz = 22050U,
    asset::DecodeLimits limits = {});
} // namespace omega::retail
