#pragma once

#include "omega/asset/decode.h"
#include "omega/retail/container_descriptors.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace omega::retail
{
struct SkaContainerDescriptor
{
    std::uint32_t format_version = 0;
    std::uint32_t observed_word_0x04 = 0;
    std::uint32_t observed_word_0x08 = 0;
    std::uint32_t observed_word_0x10 = 0;
    // Derived, structural-only layout. These restate the validated counted-word extent formula
    // (112-byte prefix, then 4 * counted_words_per_group * counted_group_count bytes) and add no
    // retail meaning: "group" and "words per group" are arithmetic names, not frames, channels,
    // bones or transforms, and no playback is verified.
    ObservedByteRange header_region;
    std::uint64_t counted_group_count = 0;
    std::uint64_t counted_words_per_group = 0;
    // The *declared* counted region. It extends past the input when the extent relation is
    // ExceedsInput, which is classified rather than rejected.
    ObservedByteRange counted_region;
    // Input bytes after the logical extent, whether all-zero or not (see logical_extent.relation).
    // Empty, at the input end, when the span is exact or the counted region exceeds the input.
    ObservedByteRange tail_region;
    ObservedExtent logical_extent;

    [[nodiscard]] bool operator==(const SkaContainerDescriptor& other) const
    {
        return format_version == other.format_version &&
               observed_word_0x04 == other.observed_word_0x04 &&
               observed_word_0x08 == other.observed_word_0x08 &&
               observed_word_0x10 == other.observed_word_0x10 &&
               header_region == other.header_region &&
               counted_group_count == other.counted_group_count &&
               counted_words_per_group == other.counted_words_per_group &&
               counted_region == other.counted_region && tail_region == other.tail_region &&
               logical_extent.observed_bytes == other.logical_extent.observed_bytes &&
               logical_extent.input_bytes == other.logical_extent.input_bytes &&
               logical_extent.relation == other.logical_extent.relation;
    }
};

// [any worker thread; reentrant] Retail-only passive observed-family inspection. The fixed-size
// descriptor retains no input bytes and classifies the correlated counted-word extent without
// treating a nonzero tail or an extent beyond the input as malformed structure. It assigns no
// animation, timing, channel, transform, bone, compression, or payload semantics to the observed
// words or counted region. SKAS is a separate text family and is intentionally outside this API.
[[nodiscard]] asset::DecodeResult<SkaContainerDescriptor> InspectSkaContainer(
    std::span<const std::byte> bytes, asset::DecodeLimits limits = {});
} // namespace omega::retail
