#pragma once

#include "omega/asset/audio_ir.h"
#include "omega/asset/decode.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace omega::retail
{
// [any worker thread; reentrant] Decodes raw 16-byte PS2 SPU/SPU2 ADPCM blocks
// (28 mono PCM16 samples per block) without a VAGp container header. Retains
// per-block source flag bytes and sample offsets without applying loop/end
// playback policy.
[[nodiscard]] asset::DecodeResult<asset::MonoPcm16IR> DecodeVagAdpcmBlocks(
    std::span<const std::byte> adpcm_bytes,
    std::uint32_t sample_rate_hz = 22050U,
    asset::DecodeLimits limits = {});

// [any worker thread; reentrant] Decodes the independently documented mono VAG
// envelope and PS-ADPCM frames into canonical owned PCM16. Source frame flags
// and their sample offsets are retained without applying end, repeat, loop,
// resampling, mixing, or playback policy.
[[nodiscard]] asset::DecodeResult<asset::MonoPcm16IR> DecodeVagAdpcm(
    std::span<const std::byte> bytes, asset::DecodeLimits limits = {});
} // namespace omega::retail
