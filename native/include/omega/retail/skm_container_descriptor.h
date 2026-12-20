#pragma once

#include "omega/asset/decode.h"
#include "omega/retail/container_descriptors.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace omega::retail
{
struct SkmChunkDescriptor
{
    std::uint8_t qword_count = 0;
    std::uint8_t observed_secondary_count = 0;
    ObservedByteRange payload_region;

    bool operator==(const SkmChunkDescriptor&) const = default;
};

struct SkmContainerDescriptor
{
    std::uint8_t format_version = 0;
    ObservedByteRange chunk_table_region;
    ObservedByteRange aligned_header_region;
    std::vector<SkmChunkDescriptor> chunks;
    // Derived, structural-only layout restating the validated chunk table: the payload region
    // spans from the aligned header end through the last chunk's counted payload, and the tail
    // region is the zero padding after it (empty, at the input end, when the span is exact). The
    // totals only sum the per-chunk counts. No vertex, bone, weight, or secondary-count meaning
    // is assigned, and no playback is verified.
    ObservedByteRange payload_region;
    ObservedByteRange tail_region;
    std::uint64_t total_qword_count = 0;
    std::uint64_t total_secondary_count = 0;
    ObservedExtent logical_extent;

    [[nodiscard]] bool operator==(const SkmContainerDescriptor& other) const
    {
        return format_version == other.format_version &&
               chunk_table_region == other.chunk_table_region &&
               aligned_header_region == other.aligned_header_region && chunks == other.chunks &&
               payload_region == other.payload_region && tail_region == other.tail_region &&
               total_qword_count == other.total_qword_count &&
               total_secondary_count == other.total_secondary_count &&
               logical_extent.observed_bytes == other.logical_extent.observed_bytes &&
               logical_extent.input_bytes == other.logical_extent.input_bytes &&
               logical_extent.relation == other.logical_extent.relation;
    }
};

// [any worker thread; reentrant] Passive structural inspection only. The descriptor retains no
// input span and assigns no semantics to chunk payloads or the observed secondary count.
[[nodiscard]] asset::DecodeResult<SkmContainerDescriptor> InspectSkmContainer(
    std::span<const std::byte> bytes, asset::DecodeLimits limits = {});
} // namespace omega::retail
