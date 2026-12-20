#pragma once

#include "omega/asset/decode.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace omega::retail
{
// PROVISIONAL / STRUCTURAL CANDIDATE DECODER.
// Decodes retail .SUB sector-padded timed subtitle scripts into owned project IRs. Assigns no
// verified retail audio synchronization or localization parity semantics.

inline constexpr std::size_t kSubMaximumCueTextBytes = 192U;
inline constexpr std::size_t kSubMaximumSpeakerTagBytes = 64U;
inline constexpr std::size_t kSubMaximumBodyLinesPerCue = 4U;

struct SubCueIR
{
    std::uint32_t start_ms = 0U;
    std::uint32_t end_ms = 0U;
    std::string speaker_tag;
    std::string text;

    bool operator==(const SubCueIR&) const = default;
};

struct SubScriptIR
{
    std::vector<SubCueIR> cues;
    std::uint32_t comment_line_count = 0U;

    bool operator==(const SubScriptIR&) const = default;
};

// [any worker thread; reentrant] Decodes a sector-padded .SUB timed subtitle script with CRLF or
// LF line endings, `#` comment lines, `<start_ts> <end_ts> [tag1] [tag2]` cue headers (`M:SS:FF`
// or `MM:SS:FF`), 0..4 body lines joined with ASCII space and CP1252-safe ASCII sanitization, and
// zero-only trailing sector padding. Rejects interior NUL bytes, non-whitespace control bytes,
// malformed timestamps, inverted cue intervals, and caller DecodeLimits breaches.
[[nodiscard]] asset::DecodeResult<SubScriptIR> DecodeSubScript(
    std::span<const std::byte> sub_bytes, asset::DecodeLimits limits = {});
} // namespace omega::retail
