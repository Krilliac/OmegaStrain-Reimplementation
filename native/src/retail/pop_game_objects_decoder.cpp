#include "omega/retail/pop_game_objects_decoder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <limits>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace omega::retail
{
namespace
{
// Default leading record tag and inclusive upper bound for per-section record
// tag words (1..64) in the provisional structural section-delimiter contract.
constexpr std::uint32_t kDefaultRecordTag = 12U;
constexpr std::uint32_t kMaximumSectionRecordTag = 64U;
// A record's name length bound (project safety limit); also bounds the search.
constexpr std::size_t kMaximumNameBytes = 48U;
// Reject absurd position magnitudes (project safety bound, not an observed maximum).
constexpr float kMaximumCoordinate = 1.0e6F;
// Color channel ceiling for ENV:/DIR:/PNT: normalized RGB components.
constexpr float kMaximumColorChannel = 4.0F;
// Intensity scalar ceiling for DIR: light records.
constexpr float kMaximumLightIntensity = 16.0F;
// The three parameter words (flags + two params) between the 4-aligned name end
// and the position triple in the candidate NPC layout, followed optionally by a
// 9-float (36-byte) orthogonal orientation basis matrix before the next record.
constexpr std::size_t kParamsBytesBeforePosition = 12U;
constexpr std::size_t kNpcBasis3x3Bytes = 36U;
constexpr float kNpcBasisMinAxisNorm = 0.5F;
constexpr float kNpcBasisMaxAxisNorm = 32.0F;
constexpr float kNpcBasisMaxAbsDot = 0.1F;

// A NOD record's fixed pre-link candidate layout: class + id +
// field_a + field_b (4 words), then position (3 f32) at +16, then a 6-word
// transform, then link_count(u32) at +52, then link_count (neighbor,weight) u32
// pairs. The tighter coordinate bound (project safety bound) filters class-delimiter false
// positives from garbage floats.
constexpr std::size_t kNavNodePositionOffset = 16U;
constexpr std::size_t kNavNodeLinkCountOffset = 52U;
constexpr std::uint32_t kMaximumNavLinks = 64U;
constexpr float kNavCoordinateBound = 4000.0F;

// Fixed-stride section record sizes and variable caps (verified across all 18 levels).
constexpr std::size_t kPlrPrefixBytes = 16U;
constexpr std::size_t kPlrTransformBytes = 48U;
constexpr std::size_t kEnvRecordBytes = 76U;
constexpr std::size_t kDirRecordBytes = 44U;
constexpr std::size_t kPntRecordBytes = 88U;
constexpr std::size_t kInvRecordBytes = 84U;
constexpr std::size_t kCamRecordBytes = 56U;
constexpr std::size_t kInlRecordBytes = 36U;
constexpr std::uint32_t kMaximumWeaponItemsPerEntry = 64U;
constexpr std::size_t kSndPrefixBytes = 12U;
constexpr std::uint32_t kSndSeparatorWord = 0xFFFFFF00U;
constexpr std::size_t kSndTransformBytes = 48U;
constexpr std::size_t kSndTrailerBytes = 8U;
constexpr std::uint32_t kMaximumSoundEmitterLinks = 64U;
constexpr std::size_t kSkyPrefixBytes = 8U;
constexpr std::size_t kSkyPayloadBytes = 16U;
constexpr std::size_t kGobPrefixBytes = 12U;
constexpr std::uint32_t kGobMaxKind = 6U;
constexpr std::uint32_t kGobMaxLevelId = 64U;
constexpr std::uint32_t kGobSeparatorWord = 0xFFFFFF00U;
constexpr std::size_t kGobTransformBytes = 48U;
constexpr std::uint32_t kGobMaxLinks = 64U;
constexpr std::uint32_t kGobMaxKeyframes = 256U;
constexpr std::size_t kGobKeyframeBytes = 28U;
constexpr std::uint32_t kAclMaxPairsPerEntry = 4096U;

struct GobObjectLayout
{
    std::uint32_t kind = 0U;
    std::uint32_t level_id = 0U;
    std::uint32_t object_id = 0U;
    std::size_t name_offset = 0U;
    std::size_t name_length = 0U;
    std::size_t secondary_name_offset = 0U;
    std::size_t secondary_name_length = 0U;
    asset::Float3IR position{};
    std::array<float, 9U> basis_3x3{};
    std::size_t links_offset = 0U;
    std::uint32_t link_count = 0U;
    std::size_t extra_links_offset = 0U;
    std::uint32_t extra_link_count = 0U;
    std::uint32_t anim_flags = 0U;
    float anim_param0 = 0.0F;
    float anim_param1 = 0.0F;
    std::size_t keyframes_offset = 0U;
    std::uint32_t keyframe_count = 0U;
    std::size_t attached_links_offset = 0U;
    std::uint32_t attached_link_count = 0U;
};

struct AclEntryLayout
{
    std::size_t zones_offset = 0U;
    std::uint32_t pair_count = 0U;
};

struct NpcLayout
{
    std::uint32_t id = 0U;
    std::size_t model_offset = 0U;
    std::size_t model_length = 0U;
    asset::Float3IR position{};
    std::array<float, 9U> basis_3x3{};
    bool has_basis_3x3 = false;
};

struct NavNodeLayout
{
    std::uint32_t id = 0U;
    std::size_t links_offset = 0U;
    std::uint32_t link_count = 0U;
    asset::Float3IR position;
};

struct PlayerSpawnLayout
{
    std::uint32_t id = 0U;
    std::size_t name_offset = 0U;
    std::size_t name_length = 0U;
    asset::Float3IR position{};
    std::array<float, 9U> basis_3x3{};
};

struct WeaponLoadoutLayout
{
    std::size_t items_offset = 0U;
    std::uint32_t item_count = 0U;
};

struct SoundEmitterLayout
{
    std::uint32_t id = 0U;
    std::uint32_t level_id = 0U;
    std::size_t name_offset = 0U;
    std::size_t name_length = 0U;
    asset::Float3IR position{};
    std::array<float, 9U> basis_3x3{};
    std::size_t links_offset = 0U;
    std::uint32_t link_count = 0U;
};

struct SkyDescriptorLayout
{
    std::uint32_t id = 0U;
    std::size_t name_offset = 0U;
    std::size_t name_length = 0U;
    float param0 = 0.0F;
    float param1 = 0.0F;
    std::uint32_t flags = 0U;
};

struct PopLayout
{
    std::vector<GobObjectLayout> game_objects;
    std::vector<AclEntryLayout> acl_entries;
    std::vector<NpcLayout> npc_spawns;
    std::vector<NavNodeLayout> nav_nodes;
    std::vector<PlayerSpawnLayout> player_spawns;
    std::vector<PopEnvironmentParams> environments;
    std::vector<PopDirectionalLight> directional_lights;
    std::vector<PopPointLight> point_lights;
    std::vector<PopInventoryPlacement> inventory_placements;
    std::vector<WeaponLoadoutLayout> weapon_loadouts;
    std::vector<PopCameraPlacement> cameras;
    std::vector<PopInstanceLink> instance_links;
    std::vector<SoundEmitterLayout> sound_emitters;
    std::vector<SkyDescriptorLayout> skies;
    std::uint32_t gob_section_count = 0U;
    std::uint32_t acl_section_count = 0U;
    std::uint32_t npc_section_count = 0U;
    std::uint32_t nav_node_count = 0U;
    std::uint32_t hotbox_count = 0U;
    std::uint32_t plr_section_count = 0U;
    std::uint32_t wpn_section_count = 0U;
    std::uint32_t dir_section_count = 0U;
    std::uint32_t pnt_section_count = 0U;
    std::uint32_t env_section_count = 0U;
    std::uint32_t inv_section_count = 0U;
    std::uint32_t inl_section_count = 0U;
    std::uint32_t cam_section_count = 0U;
    std::uint32_t snd_section_count = 0U;
    std::uint32_t sky_section_count = 0U;
    std::uint64_t decoded_items = 0U;
    std::uint64_t logical_output_bytes = sizeof(PopGameObjectsIR);
    std::uint64_t scratch_bytes = 0U;
};

// Fixed, unraiseable decoder ceilings: the asset::DecodeLimits defaults. Caller limits can only
// tighten them.
[[nodiscard]] asset::DecodeLimits TightenToCeilings(const asset::DecodeLimits requested) noexcept
{
    const asset::DecodeLimits ceiling{};
    return asset::DecodeLimits{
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

[[nodiscard]] asset::DecodeError Error(
    const asset::DecodeErrorCode code, std::string message,
    const std::optional<std::uint64_t> byte_offset = std::nullopt)
{
    return asset::DecodeError{
        .code = code,
        .byte_offset = byte_offset,
        .message = std::move(message),
    };
}

[[nodiscard]] bool Add(const std::uint64_t left, const std::uint64_t right,
                       std::uint64_t& result) noexcept
{
    if (right > std::numeric_limits<std::uint64_t>::max() - left)
        return false;
    result = left + right;
    return true;
}

[[nodiscard]] bool Multiply(const std::uint64_t left, const std::uint64_t right,
                            std::uint64_t& result) noexcept
{
    if (left != 0U && right > std::numeric_limits<std::uint64_t>::max() / left)
        return false;
    result = left * right;
    return true;
}

[[nodiscard]] asset::DecodeResult<void> Accumulate(std::uint64_t& total, const std::uint64_t amount,
                                                   const std::uint64_t limit,
                                                   const char* overflow_message,
                                                   const char* limit_message,
                                                   const std::optional<std::uint64_t> byte_offset)
{
    std::uint64_t next = 0U;
    if (!Add(total, amount, next))
        return std::unexpected(
            Error(asset::DecodeErrorCode::Overflow, overflow_message, byte_offset));
    if (next > limit)
        return std::unexpected(
            Error(asset::DecodeErrorCode::LimitExceeded, limit_message, byte_offset));
    total = next;
    return {};
}

[[nodiscard]] asset::DecodeResult<void> ChargeFixedObject(
    PopLayout& layout, const std::uint64_t item_count, const std::uint64_t object_bytes,
    const asset::DecodeLimits& limits, const std::uint64_t byte_offset)
{
    auto charged = Accumulate(layout.decoded_items, item_count, limits.maximum_items,
                              "POP decoded item count overflows",
                              "POP objects exceed the decoder item limit", byte_offset);
    if (!charged)
        return std::unexpected(charged.error());

    charged = Accumulate(layout.logical_output_bytes, object_bytes, limits.maximum_output_bytes,
                         "POP decoded output size overflows",
                         "POP objects exceed the decoder output limit", byte_offset);
    if (!charged)
        return std::unexpected(charged.error());

    charged = Accumulate(layout.scratch_bytes, object_bytes, limits.maximum_scratch_bytes,
                         "POP decoder scratch size overflows",
                         "POP objects exceed the decoder scratch limit", byte_offset);
    if (!charged)
        return std::unexpected(charged.error());
    return {};
}

[[nodiscard]] std::optional<std::uint32_t> ReadU32(const std::span<const std::byte> bytes,
                                                   const std::size_t offset) noexcept
{
    if (offset > bytes.size() || bytes.size() - offset < 4U)
        return std::nullopt;
    std::uint32_t value = 0U;
    std::memcpy(&value, bytes.data() + offset, 4U);
    return value;
}

[[nodiscard]] std::optional<float> ReadF32(const std::span<const std::byte> bytes,
                                           const std::size_t offset) noexcept
{
    if (offset > bytes.size() || bytes.size() - offset < 4U)
        return std::nullopt;
    float value = 0.0F;
    std::memcpy(&value, bytes.data() + offset, 4U);
    return value;
}

[[nodiscard]] constexpr std::size_t Align4(const std::size_t value) noexcept
{
    return (value + 3U) & ~static_cast<std::size_t>(3U);
}

// First byte offset of a 4-char section tag starting at `start_offset`, or nullopt.
[[nodiscard]] std::optional<std::size_t> FindTagFrom(const std::span<const std::byte> bytes,
                                                     const std::size_t start_offset,
                                                     const std::string_view tag) noexcept
{
    if (tag.empty() || start_offset > bytes.size() || bytes.size() - start_offset < tag.size())
        return std::nullopt;
    const std::size_t last_start = bytes.size() - tag.size();
    for (std::size_t i = start_offset; i <= last_start; ++i)
    {
        if (std::memcmp(bytes.data() + i, tag.data(), tag.size()) == 0)
            return i;
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<std::size_t> FindTag(const std::span<const std::byte> bytes,
                                                 const std::string_view tag) noexcept
{
    return FindTagFrom(bytes, 0U, tag);
}

[[nodiscard]] std::uint32_t SectionCount(const std::span<const std::byte> bytes,
                                         const std::string_view tag) noexcept
{
    const auto offset = FindTag(bytes, tag);
    if (!offset)
        return 0U;
    return ReadU32(bytes, *offset + 4U).value_or(0U);
}

struct SectionBodyView
{
    std::size_t begin = 0U;
    std::span<const std::byte> body{};
};

[[nodiscard]] std::optional<SectionBodyView> LocateSectionBody(
    const std::span<const std::byte> pop_bytes, const std::string_view start_tag,
    const std::string_view end_tag) noexcept
{
    const auto start_offset = FindTag(pop_bytes, start_tag);
    if (!start_offset || pop_bytes.size() - *start_offset < 8U)
        return std::nullopt;
    const std::size_t body_begin = *start_offset + 8U;
    const auto end_offset = FindTagFrom(pop_bytes, body_begin, end_tag);
    const std::size_t body_end =
        end_offset && *end_offset >= body_begin ? *end_offset : pop_bytes.size();
    return SectionBodyView{
        .begin = body_begin,
        .body = pop_bytes.subspan(body_begin, body_end - body_begin),
    };
}

[[nodiscard]] std::optional<SectionBodyView> LocateSectionBodyBeforeAny(
    const std::span<const std::byte> pop_bytes, const std::string_view start_tag,
    const std::span<const std::string_view> end_tags) noexcept
{
    const auto start_offset = FindTag(pop_bytes, start_tag);
    if (!start_offset || pop_bytes.size() - *start_offset < 8U)
        return std::nullopt;
    const std::size_t body_begin = *start_offset + 8U;
    std::size_t body_end = pop_bytes.size();
    for (const std::string_view end_tag : end_tags)
    {
        if (const auto end_offset = FindTagFrom(pop_bytes, body_begin, end_tag);
            end_offset && *end_offset >= body_begin && *end_offset < body_end)
        {
            body_end = *end_offset;
        }
    }
    return SectionBodyView{
        .begin = body_begin,
        .body = pop_bytes.subspan(body_begin, body_end - body_begin),
    };
}

// Returns the content length of a NUL-terminated printable-ASCII name at
// `offset`. The preflight retains only a byte span; no string is allocated.
[[nodiscard]] std::optional<std::size_t> ReadAsciiNameLength(const std::span<const std::byte> bytes,
                                                             const std::size_t offset,
                                                             const std::size_t minimum_length) noexcept
{
    for (std::size_t i = 0U; i <= kMaximumNameBytes; ++i)
    {
        if (offset >= bytes.size() || i >= bytes.size() - offset)
            return std::nullopt;
        const auto character = static_cast<unsigned char>(bytes[offset + i]);
        if (character == 0U)
            return i >= minimum_length ? std::optional<std::size_t>(i) : std::nullopt;
        if (i == kMaximumNameBytes || character < 0x20U || character > 0x7EU)
            return std::nullopt;
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<std::size_t> ReadModelNameLength(const std::span<const std::byte> bytes,
                                                             const std::size_t offset) noexcept
{
    // Preserves the exact prior NPC: model-name bound (< kMaximumNameBytes, >= 2).
    for (std::size_t i = 0U; i < kMaximumNameBytes; ++i)
    {
        if (offset >= bytes.size() || i >= bytes.size() - offset)
            return std::nullopt;
        const auto character = static_cast<unsigned char>(bytes[offset + i]);
        if (character == 0U)
            return i >= 2U ? std::optional<std::size_t>(i) : std::nullopt;
        if (character < 0x20U || character > 0x7EU)
            return std::nullopt;
    }
    return std::nullopt;
}

[[nodiscard]] bool IsFiniteCoordinate(const float value) noexcept
{
    return std::isfinite(value) && std::fabs(value) < kMaximumCoordinate;
}

[[nodiscard]] bool IsNavCoordinate(const float value) noexcept
{
    return std::isfinite(value) && std::fabs(value) < kNavCoordinateBound;
}

[[nodiscard]] bool IsValidColorChannel(const float value) noexcept
{
    return std::isfinite(value) && value >= 0.0F && value <= kMaximumColorChannel;
}

[[nodiscard]] asset::DecodeResult<void> ChargeNpc(PopLayout& layout, const std::size_t model_length,
                                                  const asset::DecodeLimits& limits,
                                                  const std::uint64_t byte_offset)
{
    std::uint64_t object_bytes = 0U;
    if (!Add(sizeof(PopNpcSpawn), model_length, object_bytes))
        return std::unexpected(Error(asset::DecodeErrorCode::Overflow,
                                     "POP decoded output size overflows", byte_offset));
    // maximum_items is one shared semantic budget: one NPC plus its model string.
    return ChargeFixedObject(layout, 2U, object_bytes, limits, byte_offset);
}

[[nodiscard]] asset::DecodeResult<void> ChargeNavNode(PopLayout& layout,
                                                      const std::uint32_t link_count,
                                                      const asset::DecodeLimits& limits,
                                                      const std::uint64_t byte_offset)
{
    std::uint64_t item_count = 0U;
    if (!Add(1U, link_count, item_count))
        return std::unexpected(Error(asset::DecodeErrorCode::Overflow,
                                     "POP decoded item count overflows", byte_offset));

    std::uint64_t link_bytes = 0U;
    std::uint64_t object_bytes = 0U;
    if (!Multiply(link_count, sizeof(PopNavLink), link_bytes) ||
        !Add(sizeof(PopNavNode), link_bytes, object_bytes))
        return std::unexpected(Error(asset::DecodeErrorCode::Overflow,
                                     "POP decoded output size overflows", byte_offset));
    return ChargeFixedObject(layout, item_count, object_bytes, limits, byte_offset);
}

[[nodiscard]] asset::DecodeResult<void> ChargePlayerSpawn(PopLayout& layout,
                                                          const std::size_t name_length,
                                                          const asset::DecodeLimits& limits,
                                                          const std::uint64_t byte_offset)
{
    std::uint64_t object_bytes = 0U;
    if (!Add(sizeof(PopPlayerSpawn), name_length, object_bytes))
        return std::unexpected(Error(asset::DecodeErrorCode::Overflow,
                                     "POP decoded output size overflows", byte_offset));
    return ChargeFixedObject(layout, 2U, object_bytes, limits, byte_offset);
}

[[nodiscard]] asset::DecodeResult<void> ChargeWeaponLoadout(PopLayout& layout,
                                                            const std::uint32_t item_count,
                                                            const asset::DecodeLimits& limits,
                                                            const std::uint64_t byte_offset)
{
    std::uint64_t total_items = 0U;
    if (!Add(1U, item_count, total_items))
        return std::unexpected(Error(asset::DecodeErrorCode::Overflow,
                                     "POP decoded item count overflows", byte_offset));

    std::uint64_t id_bytes = 0U;
    std::uint64_t object_bytes = 0U;
    if (!Multiply(item_count, sizeof(std::uint32_t), id_bytes) ||
        !Add(sizeof(PopWeaponLoadoutEntry), id_bytes, object_bytes))
        return std::unexpected(Error(asset::DecodeErrorCode::Overflow,
                                     "POP decoded output size overflows", byte_offset));
    return ChargeFixedObject(layout, total_items, object_bytes, limits, byte_offset);
}

struct ParsedNpcRecord
{
    std::uint32_t id = 0U;
    std::size_t model_length = 0U;
    std::size_t position_offset = 0U;
    asset::Float3IR position;
};

struct ParsedNavRecord
{
    std::uint32_t id = 0U;
    std::uint32_t link_count = 0U;
    std::size_t links_end_offset = 0U;
    asset::Float3IR position;
};

[[nodiscard]] std::optional<ParsedNpcRecord> TryParseNpcRecord(
    const std::span<const std::byte> body, const std::size_t offset) noexcept
{
    if (offset > body.size() || body.size() - offset < 12U)
        return std::nullopt;
    const std::uint32_t id = ReadU32(body, offset + 4U).value_or(0U);
    const auto model_length = ReadModelNameLength(body, offset + 8U);
    if (id == 0U || id >= 0x10000000U || !model_length)
        return std::nullopt;
    const std::size_t position_offset =
        offset + Align4(8U + *model_length + 1U) + kParamsBytesBeforePosition;
    const auto x = ReadF32(body, position_offset);
    const auto y = ReadF32(body, position_offset + 4U);
    const auto z = ReadF32(body, position_offset + 8U);
    if (!x || !y || !z || !IsFiniteCoordinate(*x) || !IsFiniteCoordinate(*y) ||
        !IsFiniteCoordinate(*z))
    {
        return std::nullopt;
    }
    return ParsedNpcRecord{
        .id = id,
        .model_length = *model_length,
        .position_offset = position_offset,
        .position = asset::Float3IR{.x = *x, .y = *y, .z = *z},
    };
}

[[nodiscard]] std::uint32_t ResolveNpcSectionRecordTag(
    const std::span<const std::byte> body) noexcept
{
    const auto first = ReadU32(body, 0U);
    if (first && *first >= 1U && *first <= kMaximumSectionRecordTag &&
        TryParseNpcRecord(body, 0U).has_value())
    {
        return *first;
    }
    return kDefaultRecordTag;
}

[[nodiscard]] std::optional<ParsedNavRecord> TryParseNavRecord(
    const std::span<const std::byte> body, const std::size_t offset,
    const std::uint32_t nav_node_count) noexcept
{
    if (offset > body.size() || body.size() - offset < kNavNodeLinkCountOffset + 4U)
        return std::nullopt;
    const std::uint32_t id = ReadU32(body, offset + 4U).value_or(0U);
    const auto x = ReadF32(body, offset + kNavNodePositionOffset);
    const auto y = ReadF32(body, offset + kNavNodePositionOffset + 4U);
    const auto z = ReadF32(body, offset + kNavNodePositionOffset + 8U);
    const auto link_count = ReadU32(body, offset + kNavNodeLinkCountOffset);
    if (id == 0U || !x || !y || !z || !IsNavCoordinate(*x) || !IsNavCoordinate(*y) ||
        !IsNavCoordinate(*z) || !link_count || *link_count > kMaximumNavLinks)
    {
        return std::nullopt;
    }

    std::size_t link_offset = offset + kNavNodeLinkCountOffset + 4U;
    for (std::uint32_t link = 0U; link < *link_count; ++link)
    {
        const auto neighbor = ReadU32(body, link_offset);
        const auto weight = ReadU32(body, link_offset + 4U);
        if (!neighbor || !weight || *neighbor >= nav_node_count)
            return std::nullopt;
        link_offset += 8U;
    }
    return ParsedNavRecord{
        .id = id,
        .link_count = *link_count,
        .links_end_offset = link_offset,
        .position = asset::Float3IR{.x = *x, .y = *y, .z = *z},
    };
}

[[nodiscard]] std::uint32_t ResolveNavSectionRecordTag(
    const std::span<const std::byte> body, const std::uint32_t nav_node_count) noexcept
{
    const auto first = ReadU32(body, 0U);
    if (first && *first >= 1U && *first <= kMaximumSectionRecordTag &&
        TryParseNavRecord(body, 0U, nav_node_count).has_value())
    {
        return *first;
    }
    return kDefaultRecordTag;
}

[[nodiscard]] std::optional<std::array<float, 9U>> TryReadNpcBasis3x3(
    const std::span<const std::byte> body, const std::size_t basis_offset,
    const std::size_t record_end) noexcept
{
    if (record_end > body.size() || basis_offset > record_end ||
        record_end - basis_offset < kNpcBasis3x3Bytes)
    {
        return std::nullopt;
    }

    std::array<float, 9U> basis{};
    for (std::size_t idx = 0U; idx < basis.size(); ++idx)
    {
        const auto value = ReadF32(body, basis_offset + idx * 4U);
        if (!value || !std::isfinite(*value) || std::fabs(*value) > kNpcBasisMaxAxisNorm)
            return std::nullopt;
        basis[idx] = *value;
    }

    std::array<std::array<float, 3U>, 3U> unit_rows{};
    for (std::size_t row = 0U; row < 3U; ++row)
    {
        const float rx = basis[row * 3U];
        const float ry = basis[row * 3U + 1U];
        const float rz = basis[row * 3U + 2U];
        const float norm = std::sqrt(rx * rx + ry * ry + rz * rz);
        if (!std::isfinite(norm) || norm < kNpcBasisMinAxisNorm || norm > kNpcBasisMaxAxisNorm)
            return std::nullopt;
        unit_rows[row] = {rx / norm, ry / norm, rz / norm};
    }

    for (std::size_t col = 0U; col < 3U; ++col)
    {
        const float cx = basis[col];
        const float cy = basis[3U + col];
        const float cz = basis[6U + col];
        const float norm = std::sqrt(cx * cx + cy * cy + cz * cz);
        if (!std::isfinite(norm) || norm < kNpcBasisMinAxisNorm || norm > kNpcBasisMaxAxisNorm)
            return std::nullopt;
    }

    const auto abs_dot = [](const std::array<float, 3U>& a,
                            const std::array<float, 3U>& b) noexcept -> float {
        return std::fabs(a[0] * b[0] + a[1] * b[1] + a[2] * b[2]);
    };
    if (abs_dot(unit_rows[0], unit_rows[1]) > kNpcBasisMaxAbsDot ||
        abs_dot(unit_rows[0], unit_rows[2]) > kNpcBasisMaxAbsDot ||
        abs_dot(unit_rows[1], unit_rows[2]) > kNpcBasisMaxAbsDot)
    {
        return std::nullopt;
    }

    return basis;
}

[[nodiscard]] asset::DecodeResult<void> PreflightNpcSection(
    const std::span<const std::byte> pop_bytes, PopLayout& layout,
    const asset::DecodeLimits& limits)
{
    const auto section = LocateSectionBody(pop_bytes, "NPC:", "WPN:");
    if (!section || section->body.empty())
        return {};
    const std::span<const std::byte> body = section->body;
    const std::size_t body_begin = section->begin;
    const std::uint32_t section_record_tag = ResolveNpcSectionRecordTag(body);

    // Walk records: split on the resolved section record tag, and retain only
    // records that carry a valid model name and finite position. Variant
    // records remain fail-soft, but a valid record that exceeds a caller budget
    // fails closed.
    std::size_t i = 0U;
    while (i <= body.size() && body.size() - i >= 4U)
    {
        if (ReadU32(body, i).value_or(0U) != section_record_tag)
        {
            i += 4U;
            continue;
        }
        const auto parsed = TryParseNpcRecord(body, i);
        if (!parsed)
        {
            i += 4U;
            continue;
        }
        if (parsed->model_length > limits.maximum_string_bytes)
            return std::unexpected(Error(asset::DecodeErrorCode::LimitExceeded,
                                         "POP model name exceeds the decoder string limit",
                                         body_begin + i + 8U));

        auto charged = ChargeNpc(layout, parsed->model_length, limits, body_begin + i);
        if (!charged)
            return std::unexpected(charged.error());

        const std::size_t basis_offset = parsed->position_offset + 12U;
        std::size_t next = basis_offset;
        while (next <= body.size() && body.size() - next >= 4U &&
               ReadU32(body, next).value_or(0U) != section_record_tag)
        {
            next += 4U;
        }
        const auto basis = TryReadNpcBasis3x3(body, basis_offset, next);

        layout.npc_spawns.push_back(NpcLayout{
            .id = parsed->id,
            .model_offset = body_begin + i + 8U,
            .model_length = parsed->model_length,
            .position = parsed->position,
            .basis_3x3 = basis.value_or(std::array<float, 9U>{}),
            .has_basis_3x3 = basis.has_value(),
        });

        i = next;
    }
    return {};
}

[[nodiscard]] asset::DecodeResult<void> PreflightNavSection(
    const std::span<const std::byte> pop_bytes, PopLayout& layout,
    const asset::DecodeLimits& limits)
{
    const auto section = LocateSectionBody(pop_bytes, "NOD:", "GEN:");
    if (!section || section->body.empty())
        return {};
    const std::span<const std::byte> body = section->body;
    const std::size_t body_begin = section->begin;
    const std::uint32_t section_record_tag =
        ResolveNavSectionRecordTag(body, layout.nav_node_count);

    std::size_t i = 0U;
    while (i <= body.size() && body.size() - i >= 4U)
    {
        if (ReadU32(body, i).value_or(0U) != section_record_tag)
        {
            i += 4U;
            continue;
        }
        const auto parsed = TryParseNavRecord(body, i, layout.nav_node_count);
        if (!parsed)
        {
            i += 4U;
            continue;
        }

        // The decoded node list never exceeds the declared section count.
        if (layout.nav_nodes.size() >= layout.nav_node_count)
            return {};

        auto charged = ChargeNavNode(layout, parsed->link_count, limits, body_begin + i);
        if (!charged)
            return std::unexpected(charged.error());
        layout.nav_nodes.push_back(NavNodeLayout{
            .id = parsed->id,
            .links_offset = body_begin + i + kNavNodeLinkCountOffset + 4U,
            .link_count = parsed->link_count,
            .position = parsed->position,
        });

        std::size_t next = parsed->links_end_offset;
        while (next <= body.size() && body.size() - next >= 4U &&
               ReadU32(body, next).value_or(0U) != section_record_tag)
        {
            next += 4U;
        }
        i = next;
    }
    return {};
}

[[nodiscard]] asset::DecodeResult<void> PreflightPlayerSection(
    const std::span<const std::byte> pop_bytes, PopLayout& layout,
    const asset::DecodeLimits& limits)
{
    if (layout.plr_section_count == 0U)
        return {};
    const auto section = LocateSectionBody(pop_bytes, "PLR:", "SKY:");
    if (!section || section->body.empty())
        return {};

    const std::span<const std::byte> body = section->body;
    const std::size_t body_begin = section->begin;
    std::size_t cursor = 0U;

    for (std::uint32_t record = 0U; record < layout.plr_section_count; ++record)
    {
        if (cursor > body.size() || body.size() - cursor < kPlrPrefixBytes)
            break;
        const std::uint32_t id = ReadU32(body, cursor + 4U).value_or(0U);
        const std::size_t name_offset = cursor + kPlrPrefixBytes;
        const auto name_length = ReadAsciiNameLength(body, name_offset, 0U);
        if (!name_length)
            break;

        const std::size_t aligned_name_bytes = Align4(*name_length + 1U);
        if (aligned_name_bytes > body.size() - name_offset)
            break;
        const std::size_t transform_offset = name_offset + aligned_name_bytes;
        if (body.size() - transform_offset < kPlrTransformBytes)
            break;

        const auto px = ReadF32(body, transform_offset);
        const auto py = ReadF32(body, transform_offset + 4U);
        const auto pz = ReadF32(body, transform_offset + 8U);
        std::array<float, 9U> basis{};
        bool basis_ok = px && py && pz && IsFiniteCoordinate(*px) && IsFiniteCoordinate(*py) &&
                        IsFiniteCoordinate(*pz);
        for (std::size_t b = 0U; b < basis.size() && basis_ok; ++b)
        {
            const auto value = ReadF32(body, transform_offset + 12U + b * 4U);
            if (!value || !IsFiniteCoordinate(*value))
                basis_ok = false;
            else
                basis[b] = *value;
        }

        const std::size_t record_offset = cursor;
        cursor = transform_offset + kPlrTransformBytes;
        if (!basis_ok)
            continue;

        if (*name_length > limits.maximum_string_bytes)
        {
            return std::unexpected(Error(asset::DecodeErrorCode::LimitExceeded,
                                         "POP player name exceeds the decoder string limit",
                                         body_begin + name_offset));
        }

        auto charged = ChargePlayerSpawn(layout, *name_length, limits, body_begin + record_offset);
        if (!charged)
            return std::unexpected(charged.error());

        layout.player_spawns.push_back(PlayerSpawnLayout{
            .id = id,
            .name_offset = body_begin + name_offset,
            .name_length = *name_length,
            .position = asset::Float3IR{.x = *px, .y = *py, .z = *pz},
            .basis_3x3 = basis,
        });
    }
    return {};
}

[[nodiscard]] asset::DecodeResult<void> PreflightEnvironmentSection(
    const std::span<const std::byte> pop_bytes, PopLayout& layout,
    const asset::DecodeLimits& limits)
{
    if (layout.env_section_count == 0U)
        return {};
    const auto section = LocateSectionBody(pop_bytes, "ENV:", "NOD:");
    if (!section || section->body.empty())
        return {};

    std::uint64_t expected_bytes = 0U;
    if (!Multiply(layout.env_section_count, kEnvRecordBytes, expected_bytes) ||
        expected_bytes != section->body.size())
    {
        return {};
    }

    const std::span<const std::byte> body = section->body;
    const std::size_t body_begin = section->begin;
    for (std::uint32_t i = 0U; i < layout.env_section_count; ++i)
    {
        const std::size_t off = static_cast<std::size_t>(i) * kEnvRecordBytes;
        const auto id = ReadU32(body, off);
        const auto flags = ReadU32(body, off + 4U);
        const auto ar = ReadF32(body, off + 8U);
        const auto ag = ReadF32(body, off + 12U);
        const auto ab = ReadF32(body, off + 16U);
        const auto fog_near = ReadF32(body, off + 28U);
        const auto fog_far = ReadF32(body, off + 32U);
        const auto fr = ReadF32(body, off + 36U);
        const auto fg = ReadF32(body, off + 40U);
        const auto fb = ReadF32(body, off + 44U);
        if (!id || !flags || !ar || !ag || !ab || !fog_near || !fog_far || !fr || !fg || !fb)
            continue;
        if (!IsValidColorChannel(*ar) || !IsValidColorChannel(*ag) || !IsValidColorChannel(*ab) ||
            !IsValidColorChannel(*fr) || !IsValidColorChannel(*fg) || !IsValidColorChannel(*fb) ||
            !std::isfinite(*fog_near) || !std::isfinite(*fog_far) || *fog_near < 0.0F ||
            *fog_near > *fog_far || *fog_far >= kMaximumCoordinate)
        {
            continue;
        }

        auto charged =
            ChargeFixedObject(layout, 1U, sizeof(PopEnvironmentParams), limits, body_begin + off);
        if (!charged)
            return std::unexpected(charged.error());

        layout.environments.push_back(PopEnvironmentParams{
            .id = *id,
            .flags = *flags,
            .ambient_rgb = asset::Float3IR{.x = *ar, .y = *ag, .z = *ab},
            .fog_near = *fog_near,
            .fog_far = *fog_far,
            .fog_rgb = asset::Float3IR{.x = *fr, .y = *fg, .z = *fb},
        });
    }
    return {};
}

[[nodiscard]] asset::DecodeResult<void> PreflightDirectionalLightSection(
    const std::span<const std::byte> pop_bytes, PopLayout& layout,
    const asset::DecodeLimits& limits)
{
    if (layout.dir_section_count == 0U)
        return {};
    const auto section = LocateSectionBody(pop_bytes, "DIR:", "ENV:");
    if (!section || section->body.empty())
        return {};

    std::uint64_t expected_bytes = 0U;
    if (!Multiply(layout.dir_section_count, kDirRecordBytes, expected_bytes) ||
        expected_bytes != section->body.size())
    {
        return {};
    }

    const std::span<const std::byte> body = section->body;
    const std::size_t body_begin = section->begin;
    for (std::uint32_t i = 0U; i < layout.dir_section_count; ++i)
    {
        const std::size_t off = static_cast<std::size_t>(i) * kDirRecordBytes;
        const auto id = ReadU32(body, off);
        const auto dx = ReadF32(body, off + 12U);
        const auto dy = ReadF32(body, off + 16U);
        const auto dz = ReadF32(body, off + 20U);
        const auto cr = ReadF32(body, off + 24U);
        const auto cg = ReadF32(body, off + 28U);
        const auto cb = ReadF32(body, off + 32U);
        const auto intensity = ReadF32(body, off + 40U);
        if (!id || !dx || !dy || !dz || !cr || !cg || !cb || !intensity)
            continue;
        if (!std::isfinite(*dx) || !std::isfinite(*dy) || !std::isfinite(*dz))
            continue;
        const float len_sq = (*dx) * (*dx) + (*dy) * (*dy) + (*dz) * (*dz);
        if (!std::isfinite(len_sq) || !(len_sq > 1.0e-6F))
            continue;
        if (!IsValidColorChannel(*cr) || !IsValidColorChannel(*cg) || !IsValidColorChannel(*cb) ||
            !std::isfinite(*intensity) || *intensity < 0.0F || *intensity > kMaximumLightIntensity)
        {
            continue;
        }

        auto charged =
            ChargeFixedObject(layout, 1U, sizeof(PopDirectionalLight), limits, body_begin + off);
        if (!charged)
            return std::unexpected(charged.error());

        layout.directional_lights.push_back(PopDirectionalLight{
            .id = *id,
            .direction = asset::Float3IR{.x = *dx, .y = *dy, .z = *dz},
            .color_rgb = asset::Float3IR{.x = *cr, .y = *cg, .z = *cb},
            .intensity = *intensity,
        });
    }
    return {};
}

[[nodiscard]] asset::DecodeResult<void> PreflightPointLightSection(
    const std::span<const std::byte> pop_bytes, PopLayout& layout,
    const asset::DecodeLimits& limits)
{
    if (layout.pnt_section_count == 0U)
        return {};
    const auto section = LocateSectionBody(pop_bytes, "PNT:", "DIR:");
    if (!section || section->body.empty())
        return {};

    std::uint64_t expected_bytes = 0U;
    if (!Multiply(layout.pnt_section_count, kPntRecordBytes, expected_bytes) ||
        expected_bytes != section->body.size())
    {
        return {};
    }

    const std::span<const std::byte> body = section->body;
    const std::size_t body_begin = section->begin;
    for (std::uint32_t i = 0U; i < layout.pnt_section_count; ++i)
    {
        const std::size_t off = static_cast<std::size_t>(i) * kPntRecordBytes;
        const auto id = ReadU32(body, off);
        const auto px = ReadF32(body, off + 20U);
        const auto py = ReadF32(body, off + 24U);
        const auto pz = ReadF32(body, off + 28U);
        const auto cr = ReadF32(body, off + 32U);
        const auto cg = ReadF32(body, off + 36U);
        const auto cb = ReadF32(body, off + 40U);
        const auto inner = ReadF32(body, off + 44U);
        const auto outer = ReadF32(body, off + 48U);
        if (!id || !px || !py || !pz || !cr || !cg || !cb || !inner || !outer)
            continue;
        if (!IsFiniteCoordinate(*px) || !IsFiniteCoordinate(*py) || !IsFiniteCoordinate(*pz) ||
            !IsValidColorChannel(*cr) || !IsValidColorChannel(*cg) || !IsValidColorChannel(*cb) ||
            !std::isfinite(*inner) || !std::isfinite(*outer) || *inner < 0.0F || *outer < 0.0F ||
            *inner >= kMaximumCoordinate || *outer >= kMaximumCoordinate)
        {
            continue;
        }

        auto charged =
            ChargeFixedObject(layout, 1U, sizeof(PopPointLight), limits, body_begin + off);
        if (!charged)
            return std::unexpected(charged.error());

        layout.point_lights.push_back(PopPointLight{
            .id = *id,
            .position = asset::Float3IR{.x = *px, .y = *py, .z = *pz},
            .color_rgb = asset::Float3IR{.x = *cr, .y = *cg, .z = *cb},
            .inner_radius = *inner,
            .outer_radius = *outer,
        });
    }
    return {};
}

[[nodiscard]] asset::DecodeResult<void> PreflightInventorySection(
    const std::span<const std::byte> pop_bytes, PopLayout& layout,
    const asset::DecodeLimits& limits)
{
    if (layout.inv_section_count == 0U)
        return {};
    const auto section = LocateSectionBody(pop_bytes, "INV:", "BUG:");
    if (!section || section->body.empty())
        return {};

    std::uint64_t expected_bytes = 0U;
    if (!Multiply(layout.inv_section_count, kInvRecordBytes, expected_bytes) ||
        expected_bytes != section->body.size())
    {
        return {};
    }

    const std::span<const std::byte> body = section->body;
    const std::size_t body_begin = section->begin;
    for (std::uint32_t i = 0U; i < layout.inv_section_count; ++i)
    {
        const std::size_t off = static_cast<std::size_t>(i) * kInvRecordBytes;
        const auto id = ReadU32(body, off);
        const auto px = ReadF32(body, off + 8U);
        const auto py = ReadF32(body, off + 12U);
        const auto pz = ReadF32(body, off + 16U);
        const auto category = ReadU32(body, off + 24U);
        const auto subtype = ReadU32(body, off + 28U);
        if (!id || !px || !py || !pz || !category || !subtype)
            continue;
        if (!IsFiniteCoordinate(*px) || !IsFiniteCoordinate(*py) || !IsFiniteCoordinate(*pz))
            continue;

        auto charged =
            ChargeFixedObject(layout, 1U, sizeof(PopInventoryPlacement), limits, body_begin + off);
        if (!charged)
            return std::unexpected(charged.error());

        layout.inventory_placements.push_back(PopInventoryPlacement{
            .id = *id,
            .position = asset::Float3IR{.x = *px, .y = *py, .z = *pz},
            .category_word = *category,
            .subtype_word = *subtype,
        });
    }
    return {};
}

[[nodiscard]] asset::DecodeResult<void> PreflightWeaponSection(
    const std::span<const std::byte> pop_bytes, PopLayout& layout,
    const asset::DecodeLimits& limits)
{
    if (layout.wpn_section_count == 0U)
        return {};
    const auto section = LocateSectionBody(pop_bytes, "WPN:", "PLR:");
    if (!section || section->body.empty())
        return {};

    const std::span<const std::byte> body = section->body;
    const std::size_t body_begin = section->begin;
    std::size_t cursor = 0U;

    for (std::uint32_t record = 0U; record < layout.wpn_section_count; ++record)
    {
        const auto item_count = ReadU32(body, cursor);
        if (!item_count || *item_count > kMaximumWeaponItemsPerEntry)
            break;

        const std::size_t record_bytes = 4U + static_cast<std::size_t>(*item_count) * 4U;
        if (record_bytes > body.size() - cursor)
            break;

        auto charged = ChargeWeaponLoadout(layout, *item_count, limits, body_begin + cursor);
        if (!charged)
            return std::unexpected(charged.error());

        layout.weapon_loadouts.push_back(WeaponLoadoutLayout{
            .items_offset = body_begin + cursor + 4U,
            .item_count = *item_count,
        });
        cursor += record_bytes;
    }
    return {};
}

[[nodiscard]] asset::DecodeResult<void> PreflightCameraSection(
    const std::span<const std::byte> pop_bytes, PopLayout& layout,
    const asset::DecodeLimits& limits)
{
    if (layout.cam_section_count == 0U)
        return {};
    const auto start_offset = FindTag(pop_bytes, "CAM:");
    if (!start_offset || pop_bytes.size() - *start_offset < 8U)
        return {};
    const std::size_t body_begin = *start_offset + 8U;

    std::size_t body_end = pop_bytes.size();
    if (const auto nis_offset = FindTagFrom(pop_bytes, body_begin, "NIS:");
        nis_offset && *nis_offset < body_end)
    {
        body_end = *nis_offset;
    }
    if (const auto inv_offset = FindTagFrom(pop_bytes, body_begin, "INV:");
        inv_offset && *inv_offset < body_end)
    {
        body_end = *inv_offset;
    }

    const std::span<const std::byte> body = pop_bytes.subspan(body_begin, body_end - body_begin);
    std::uint64_t expected_bytes = 0U;
    if (!Multiply(layout.cam_section_count, kCamRecordBytes, expected_bytes) ||
        expected_bytes > body.size())
    {
        return {};
    }

    for (std::uint32_t i = 0U; i < layout.cam_section_count; ++i)
    {
        const std::size_t off = static_cast<std::size_t>(i) * kCamRecordBytes;
        const auto id = ReadU32(body, off);
        if (!id)
            continue;

        std::array<float, 12U> params{};
        for (std::size_t p = 0U; p < params.size(); ++p)
        {
            const auto value = ReadF32(body, off + 8U + p * 4U);
            params[p] = (value && IsFiniteCoordinate(*value)) ? *value : 0.0F;
        }

        auto charged =
            ChargeFixedObject(layout, 1U, sizeof(PopCameraPlacement), limits, body_begin + off);
        if (!charged)
            return std::unexpected(charged.error());

        layout.cameras.push_back(PopCameraPlacement{
            .id = *id,
            .params = params,
        });
    }
    return {};
}

[[nodiscard]] asset::DecodeResult<void> PreflightInstanceLinkSection(
    const std::span<const std::byte> pop_bytes, PopLayout& layout,
    const asset::DecodeLimits& limits)
{
    if (layout.inl_section_count == 0U)
        return {};
    const auto section = LocateSectionBody(pop_bytes, "INL:", "NPC:");
    if (!section || section->body.empty())
        return {};

    std::uint64_t expected_bytes = 0U;
    if (!Multiply(layout.inl_section_count, kInlRecordBytes, expected_bytes) ||
        expected_bytes != section->body.size())
    {
        return {};
    }

    const std::span<const std::byte> body = section->body;
    const std::size_t body_begin = section->begin;
    for (std::uint32_t i = 0U; i < layout.inl_section_count; ++i)
    {
        const std::size_t off = static_cast<std::size_t>(i) * kInlRecordBytes;
        const auto id = ReadU32(body, off);
        const auto param1 = ReadU32(body, off + 4U);
        const auto param2 = ReadU32(body, off + 8U);
        const auto min_x = ReadF32(body, off + 12U);
        const auto min_y = ReadF32(body, off + 16U);
        const auto min_z = ReadF32(body, off + 20U);
        const auto px = ReadF32(body, off + 24U);
        const auto py = ReadF32(body, off + 28U);
        const auto pz = ReadF32(body, off + 32U);
        if (!id || !param1 || !param2 || !min_x || !min_y || !min_z || !px || !py || !pz)
            continue;
        if (!IsFiniteCoordinate(*min_x) || !IsFiniteCoordinate(*min_y) ||
            !IsFiniteCoordinate(*min_z) || !IsFiniteCoordinate(*px) ||
            !IsFiniteCoordinate(*py) || !IsFiniteCoordinate(*pz))
        {
            continue;
        }

        auto charged =
            ChargeFixedObject(layout, 1U, sizeof(PopInstanceLink), limits, body_begin + off);
        if (!charged)
            return std::unexpected(charged.error());

        const asset::Float3IR aabb_min{
            .x = std::min(*min_x, *px),
            .y = std::min(*min_y, *py),
            .z = std::min(*min_z, *pz),
        };
        const asset::Float3IR aabb_max{
            .x = std::max(*min_x, *px),
            .y = std::max(*min_y, *py),
            .z = std::max(*min_z, *pz),
        };
        layout.instance_links.push_back(PopInstanceLink{
            .id = *id,
            .param1 = *param1,
            .param2 = *param2,
            .aabb_min = aabb_min,
            .aabb_max = aabb_max,
            .position = asset::Float3IR{.x = *px, .y = *py, .z = *pz},
        });
    }
    return {};
}

[[nodiscard]] asset::DecodeResult<void> PreflightSoundEmitterSection(
    const std::span<const std::byte> pop_bytes, PopLayout& layout,
    const asset::DecodeLimits& limits)
{
    if (layout.snd_section_count == 0U)
        return {};
    const auto section = LocateSectionBody(pop_bytes, "SND:", "INL:");
    if (!section || section->body.empty())
        return {};

    const std::span<const std::byte> body = section->body;
    const std::size_t body_begin = section->begin;
    std::size_t cursor = 0U;

    for (std::uint32_t record = 0U; record < layout.snd_section_count; ++record)
    {
        if (cursor > body.size() || body.size() - cursor < kSndPrefixBytes)
            break;
        const std::uint32_t level_id = ReadU32(body, cursor + 4U).value_or(0U);
        const std::uint32_t id = ReadU32(body, cursor + 8U).value_or(0U);
        const std::size_t name_offset = cursor + kSndPrefixBytes;
        const auto name_length = ReadAsciiNameLength(body, name_offset, 0U);
        if (!name_length)
            break;

        const std::size_t aligned_name_bytes = Align4(*name_length + 1U);
        if (aligned_name_bytes > body.size() - name_offset)
            break;
        const std::size_t sep_offset = name_offset + aligned_name_bytes;
        if (body.size() - sep_offset < 4U + kSndTransformBytes + 4U)
            break;
        const auto sep = ReadU32(body, sep_offset);
        if (!sep || *sep != kSndSeparatorWord)
            break;

        const std::size_t transform_offset = sep_offset + 4U;
        const auto px = ReadF32(body, transform_offset);
        const auto py = ReadF32(body, transform_offset + 4U);
        const auto pz = ReadF32(body, transform_offset + 8U);
        std::array<float, 9U> basis{};
        bool basis_ok = px && py && pz && IsFiniteCoordinate(*px) && IsFiniteCoordinate(*py) &&
                        IsFiniteCoordinate(*pz);
        for (std::size_t b = 0U; b < basis.size() && basis_ok; ++b)
        {
            const auto value = ReadF32(body, transform_offset + 12U + b * 4U);
            if (!value || !IsFiniteCoordinate(*value))
                basis_ok = false;
            else
                basis[b] = *value;
        }

        const std::size_t link_count_offset = transform_offset + kSndTransformBytes;
        const auto link_count = ReadU32(body, link_count_offset);
        if (!link_count || *link_count > kMaximumSoundEmitterLinks)
            break;

        const std::size_t links_offset = link_count_offset + 4U;
        const std::size_t links_bytes = static_cast<std::size_t>(*link_count) * 8U;
        if (links_bytes + kSndTrailerBytes > body.size() - links_offset)
            break;

        const std::size_t record_offset = cursor;
        cursor = links_offset + links_bytes + kSndTrailerBytes;
        if (!basis_ok)
            continue;

        if (*name_length > limits.maximum_string_bytes)
        {
            return std::unexpected(Error(asset::DecodeErrorCode::LimitExceeded,
                                         "POP sound emitter name exceeds the decoder string limit",
                                         body_begin + name_offset));
        }

        std::uint64_t link_output_bytes = 0U;
        std::uint64_t record_output_bytes = 0U;
        if (!Multiply(*link_count, sizeof(PopSoundEmitterLink), link_output_bytes) ||
            !Add(sizeof(PopSoundEmitter), *name_length, record_output_bytes) ||
            !Add(record_output_bytes, link_output_bytes, record_output_bytes))
        {
            return std::unexpected(Error(asset::DecodeErrorCode::Overflow,
                                         "POP sound emitter output size overflows",
                                         body_begin + record_offset));
        }
        auto charged = ChargeFixedObject(
            layout, 1ULL + static_cast<std::uint64_t>(*link_count), record_output_bytes, limits,
            body_begin + record_offset);
        if (!charged)
            return std::unexpected(charged.error());

        layout.sound_emitters.push_back(SoundEmitterLayout{
            .id = id,
            .level_id = level_id,
            .name_offset = body_begin + name_offset,
            .name_length = *name_length,
            .position = asset::Float3IR{.x = *px, .y = *py, .z = *pz},
            .basis_3x3 = basis,
            .links_offset = body_begin + links_offset,
            .link_count = *link_count,
        });
    }
    return {};
}

[[nodiscard]] asset::DecodeResult<void> PreflightSkySection(
    const std::span<const std::byte> pop_bytes, PopLayout& layout,
    const asset::DecodeLimits& limits)
{
    if (layout.sky_section_count == 0U)
        return {};
    const auto section = LocateSectionBody(pop_bytes, "SKY:", "PNT:");
    if (!section || section->body.empty())
        return {};

    const std::span<const std::byte> body = section->body;
    const std::size_t body_begin = section->begin;
    std::size_t cursor = 0U;

    for (std::uint32_t record = 0U; record < layout.sky_section_count; ++record)
    {
        if (cursor > body.size() || body.size() - cursor < kSkyPrefixBytes)
            break;
        const std::uint32_t id = ReadU32(body, cursor + 4U).value_or(0U);
        const std::size_t name_offset = cursor + kSkyPrefixBytes;
        const auto name_length = ReadAsciiNameLength(body, name_offset, 0U);
        if (!name_length)
            break;

        const std::size_t aligned_name_bytes = Align4(*name_length + 1U);
        if (aligned_name_bytes > body.size() - name_offset)
            break;
        const std::size_t payload_offset = name_offset + aligned_name_bytes;
        if (body.size() - payload_offset < kSkyPayloadBytes)
            break;

        const auto p0 = ReadF32(body, payload_offset);
        const auto p1 = ReadF32(body, payload_offset + 4U);
        const auto flags = ReadU32(body, payload_offset + 12U);

        const std::size_t record_offset = cursor;
        cursor = payload_offset + kSkyPayloadBytes;
        if (!p0 || !p1 || !flags || !IsFiniteCoordinate(*p0) || !IsFiniteCoordinate(*p1))
            continue;

        if (*name_length > limits.maximum_string_bytes)
        {
            return std::unexpected(Error(asset::DecodeErrorCode::LimitExceeded,
                                         "POP sky name exceeds the decoder string limit",
                                         body_begin + name_offset));
        }

        std::uint64_t record_output_bytes = 0U;
        if (!Add(sizeof(PopSkyDescriptor), *name_length, record_output_bytes))
        {
            return std::unexpected(Error(asset::DecodeErrorCode::Overflow,
                                         "POP sky output size overflows",
                                         body_begin + record_offset));
        }
        auto charged =
            ChargeFixedObject(layout, 1ULL, record_output_bytes, limits, body_begin + record_offset);
        if (!charged)
            return std::unexpected(charged.error());

        layout.skies.push_back(SkyDescriptorLayout{
            .id = id,
            .name_offset = body_begin + name_offset,
            .name_length = *name_length,
            .param0 = *p0,
            .param1 = *p1,
            .flags = *flags,
        });
    }
    return {};
}

[[nodiscard]] asset::DecodeResult<void> PreflightGobSection(
    const std::span<const std::byte> pop_bytes, PopLayout& layout,
    const asset::DecodeLimits& limits)
{
    if (layout.gob_section_count == 0U)
        return {};
    static constexpr std::array<std::string_view, 17U> kEndTags{
        "SND:", "ACL:", "INL:", "NPC:", "WPN:", "PLR:", "SKY:", "PNT:", "DIR:",
        "ENV:", "NOD:", "GEN:", "GRP:", "BOX:", "CAM:", "INV:", "BUG:",
    };
    const auto section = LocateSectionBodyBeforeAny(pop_bytes, "GOB:", kEndTags);
    if (!section || section->body.empty())
        return {};

    const std::span<const std::byte> body = section->body;
    const std::size_t body_begin = section->begin;
    std::size_t cursor = 0U;

    for (std::uint32_t record = 0U; record < layout.gob_section_count; ++record)
    {
        const std::size_t record_offset = cursor;
        if (cursor > body.size() || body.size() - cursor < kGobPrefixBytes)
            break;

        const auto kind = ReadU32(body, cursor);
        const auto level_id = ReadU32(body, cursor + 4U);
        const auto object_id = ReadU32(body, cursor + 8U);
        if (!kind || !level_id || !object_id || *kind == 0U || *kind > kGobMaxKind ||
            *level_id == 0U || *level_id > kGobMaxLevelId)
        {
            break;
        }

        const std::size_t name1_offset = cursor + kGobPrefixBytes;
        const auto name1_length = ReadAsciiNameLength(body, name1_offset, 1U);
        if (!name1_length)
            break;
        const std::size_t aligned_name1 = Align4(*name1_length + 1U);
        if (aligned_name1 > body.size() - name1_offset)
            break;
        std::size_t q = name1_offset + aligned_name1;

        std::size_t name2_offset = 0U;
        std::size_t name2_length = 0U;
        const auto sep_or_pad = ReadU32(body, q);
        if (!sep_or_pad)
            break;
        if (*sep_or_pad == kGobSeparatorWord)
        {
            q += 4U;
        }
        else if (*sep_or_pad == 0U && ReadU32(body, q + 4U) == kGobSeparatorWord)
        {
            q += 8U;
        }
        else
        {
            const auto parsed_name2 = ReadAsciiNameLength(body, q, 1U);
            if (!parsed_name2)
                break;
            const std::size_t aligned_name2 = Align4(*parsed_name2 + 1U);
            if (aligned_name2 > body.size() - q)
                break;
            name2_offset = q;
            name2_length = *parsed_name2;
            q += aligned_name2;
            if (const auto post_name2 = ReadU32(body, q);
                post_name2 && *post_name2 == kGobSeparatorWord)
            {
                q += 4U;
            }
            else if (post_name2 && *post_name2 == 0U &&
                     ReadU32(body, q + 4U) == kGobSeparatorWord)
            {
                q += 8U;
            }
        }

        if (body.size() - q < kGobTransformBytes)
            break;
        const auto px = ReadF32(body, q);
        const auto py = ReadF32(body, q + 4U);
        const auto pz = ReadF32(body, q + 8U);
        std::array<float, 9U> basis{};
        bool transform_ok = px && py && pz && IsFiniteCoordinate(*px) &&
                            IsFiniteCoordinate(*py) && IsFiniteCoordinate(*pz);
        for (std::size_t b = 0U; b < basis.size() && transform_ok; ++b)
        {
            const auto value = ReadF32(body, q + 12U + b * 4U);
            if (!value || !IsFiniteCoordinate(*value))
                transform_ok = false;
            else
                basis[b] = *value;
        }
        q += kGobTransformBytes;

        const auto link_count = ReadU32(body, q);
        if (!link_count || *link_count > kGobMaxLinks)
            break;
        const std::size_t links_offset = q + 4U;
        const std::size_t links_bytes = static_cast<std::size_t>(*link_count) * 8U;
        if (links_bytes > body.size() - links_offset)
            break;
        q = links_offset + links_bytes;

        const auto extra_count = ReadU32(body, q);
        if (!extra_count || *extra_count > kGobMaxLinks)
            break;
        const std::size_t extra_offset = q + 4U;
        const std::size_t extra_bytes = static_cast<std::size_t>(*extra_count) * 8U;
        if (extra_bytes > body.size() - extra_offset)
            break;
        q = extra_offset + extra_bytes;

        std::uint32_t anim_flags = 0U;
        float anim_param0 = 0.0F;
        float anim_param1 = 0.0F;
        std::size_t keyframes_offset = 0U;
        std::uint32_t keyframe_count = 0U;
        std::size_t attached_offset = 0U;
        std::uint32_t attached_count = 0U;
        bool anim_ok = true;

        if (*kind == 2U || *kind == 3U)
        {
            const auto flags = ReadU32(body, q);
            if (!flags || *flags > 3U)
                break;
            anim_flags = *flags;
            q += 4U;

            if (anim_flags >= 1U)
            {
                if (body.size() - q < 12U)
                    break;
                const auto p0 = ReadF32(body, q);
                const auto p1 = ReadF32(body, q + 4U);
                const auto kc = ReadU32(body, q + 8U);
                if (!p0 || !p1 || !kc || *kc > kGobMaxKeyframes)
                    break;
                const std::size_t kf_offset = q + 12U;
                const std::size_t kf_bytes = static_cast<std::size_t>(*kc) * kGobKeyframeBytes;
                if (kf_bytes > body.size() - kf_offset)
                    break;
                if (!std::isfinite(*p0) || !std::isfinite(*p1))
                    anim_ok = false;
                for (std::uint32_t k = 0U; k < *kc && anim_ok; ++k)
                {
                    const std::size_t base = kf_offset + static_cast<std::size_t>(k) * kGobKeyframeBytes;
                    for (std::size_t f = 0U; f < 7U; ++f)
                    {
                        const auto v = ReadF32(body, base + f * 4U);
                        if (!v || !std::isfinite(*v))
                        {
                            anim_ok = false;
                            break;
                        }
                    }
                }
                anim_param0 = *p0;
                anim_param1 = *p1;
                keyframes_offset = kf_offset;
                keyframe_count = *kc;
                q = kf_offset + kf_bytes;
            }

            if (*kind == 3U)
            {
                const auto ac = ReadU32(body, q);
                if (!ac || *ac > kGobMaxLinks)
                    break;
                const std::size_t ac_offset = q + 4U;
                const std::size_t ac_bytes = static_cast<std::size_t>(*ac) * 8U;
                if (ac_bytes > body.size() - ac_offset)
                    break;
                attached_offset = ac_offset;
                attached_count = *ac;
                q = ac_offset + ac_bytes;
            }
        }

        cursor = q;
        if (!transform_ok || !anim_ok)
            continue;

        if (*name1_length > limits.maximum_string_bytes)
        {
            return std::unexpected(Error(asset::DecodeErrorCode::LimitExceeded,
                                         "POP GOB object name exceeds the decoder string limit",
                                         body_begin + name1_offset));
        }
        if (name2_length > limits.maximum_string_bytes)
        {
            return std::unexpected(Error(asset::DecodeErrorCode::LimitExceeded,
                                         "POP GOB secondary name exceeds the decoder string limit",
                                         body_begin + name2_offset));
        }

        const std::uint64_t total_links = static_cast<std::uint64_t>(*link_count) +
                                          static_cast<std::uint64_t>(*extra_count) +
                                          static_cast<std::uint64_t>(attached_count);
        const std::uint64_t item_count = 2ULL + (name2_length > 0U ? 1ULL : 0ULL) +
                                         total_links + static_cast<std::uint64_t>(keyframe_count);

        std::uint64_t link_bytes = 0U;
        std::uint64_t keyframe_bytes = 0U;
        std::uint64_t object_bytes = 0U;
        if (!Multiply(total_links, sizeof(PopGameObjectLink), link_bytes) ||
            !Multiply(keyframe_count, sizeof(PopGameObjectKeyframe), keyframe_bytes) ||
            !Add(sizeof(PopGameObject), *name1_length, object_bytes) ||
            !Add(object_bytes, name2_length, object_bytes) ||
            !Add(object_bytes, link_bytes, object_bytes) ||
            !Add(object_bytes, keyframe_bytes, object_bytes))
        {
            return std::unexpected(Error(asset::DecodeErrorCode::Overflow,
                                         "POP GOB object output size overflows",
                                         body_begin + record_offset));
        }

        auto charged =
            ChargeFixedObject(layout, item_count, object_bytes, limits, body_begin + record_offset);
        if (!charged)
            return std::unexpected(charged.error());

        layout.game_objects.push_back(GobObjectLayout{
            .kind = *kind,
            .level_id = *level_id,
            .object_id = *object_id,
            .name_offset = body_begin + name1_offset,
            .name_length = *name1_length,
            .secondary_name_offset = name2_length > 0U ? body_begin + name2_offset : 0U,
            .secondary_name_length = name2_length,
            .position = asset::Float3IR{.x = *px, .y = *py, .z = *pz},
            .basis_3x3 = basis,
            .links_offset = body_begin + links_offset,
            .link_count = *link_count,
            .extra_links_offset = body_begin + extra_offset,
            .extra_link_count = *extra_count,
            .anim_flags = anim_flags,
            .anim_param0 = anim_param0,
            .anim_param1 = anim_param1,
            .keyframes_offset = keyframe_count > 0U ? body_begin + keyframes_offset : 0U,
            .keyframe_count = keyframe_count,
            .attached_links_offset = attached_count > 0U ? body_begin + attached_offset : 0U,
            .attached_link_count = attached_count,
        });
    }
    return {};
}

[[nodiscard]] asset::DecodeResult<void> PreflightAclSection(
    const std::span<const std::byte> pop_bytes, PopLayout& layout,
    const asset::DecodeLimits& limits)
{
    if (layout.acl_section_count == 0U)
        return {};
    static constexpr std::array<std::string_view, 17U> kEndTags{
        "GOB:", "SND:", "INL:", "NPC:", "WPN:", "PLR:", "SKY:", "PNT:", "DIR:", "ENV:",
        "NOD:", "GEN:", "GRP:", "BOX:", "CAM:", "INV:", "BUG:",
    };
    const auto section = LocateSectionBodyBeforeAny(pop_bytes, "ACL:", kEndTags);
    if (!section || section->body.empty())
        return {};

    const std::span<const std::byte> body = section->body;
    const std::size_t body_begin = section->begin;
    std::size_t cursor = 0U;

    for (std::uint32_t entry = 0U; entry < layout.acl_section_count; ++entry)
    {
        const std::size_t record_offset = cursor;
        const auto word_count = ReadU32(body, cursor);
        if (!word_count || (*word_count % 2U) != 0U)
            break;

        const std::uint32_t pair_count = *word_count / 2U;
        if (pair_count > kAclMaxPairsPerEntry)
            break;

        const std::size_t zones_offset = cursor + 4U;
        const std::size_t zones_bytes = static_cast<std::size_t>(pair_count) * 8U;
        if (zones_bytes > body.size() - zones_offset)
            break;

        cursor = zones_offset + zones_bytes;

        std::uint64_t zone_output_bytes = 0U;
        std::uint64_t entry_output_bytes = 0U;
        if (!Multiply(pair_count, sizeof(PopAclVisibleZone), zone_output_bytes) ||
            !Add(sizeof(PopAclEntry), zone_output_bytes, entry_output_bytes))
        {
            return std::unexpected(Error(asset::DecodeErrorCode::Overflow,
                                         "POP ACL entry output size overflows",
                                         body_begin + record_offset));
        }

        auto charged = ChargeFixedObject(
            layout, 1ULL + static_cast<std::uint64_t>(pair_count), entry_output_bytes, limits,
            body_begin + record_offset);
        if (!charged)
            return std::unexpected(charged.error());

        layout.acl_entries.push_back(AclEntryLayout{
            .zones_offset = body_begin + zones_offset,
            .pair_count = pair_count,
        });
    }
    return {};
}

[[nodiscard]] asset::DecodeResult<PopLayout> Preflight(const std::span<const std::byte> pop_bytes,
                                                       const asset::DecodeLimits limits)
{
    if (pop_bytes.size() > limits.maximum_input_bytes)
        return std::unexpected(Error(asset::DecodeErrorCode::LimitExceeded,
                                     "POP input exceeds the decoder input limit"));

    PopLayout layout{
        .gob_section_count = SectionCount(pop_bytes, "GOB:"),
        .acl_section_count = SectionCount(pop_bytes, "ACL:"),
        .npc_section_count = SectionCount(pop_bytes, "NPC:"),
        .nav_node_count = SectionCount(pop_bytes, "NOD:"),
        .hotbox_count = SectionCount(pop_bytes, "BOX:"),
        .plr_section_count = SectionCount(pop_bytes, "PLR:"),
        .wpn_section_count = SectionCount(pop_bytes, "WPN:"),
        .dir_section_count = SectionCount(pop_bytes, "DIR:"),
        .pnt_section_count = SectionCount(pop_bytes, "PNT:"),
        .env_section_count = SectionCount(pop_bytes, "ENV:"),
        .inv_section_count = SectionCount(pop_bytes, "INV:"),
        .inl_section_count = SectionCount(pop_bytes, "INL:"),
        .cam_section_count = SectionCount(pop_bytes, "CAM:"),
        .snd_section_count = SectionCount(pop_bytes, "SND:"),
        .sky_section_count = SectionCount(pop_bytes, "SKY:"),
    };
    if (layout.logical_output_bytes > limits.maximum_output_bytes)
        return std::unexpected(Error(asset::DecodeErrorCode::LimitExceeded,
                                     "POP objects exceed the decoder output limit"));

    try
    {
        auto decoded = PreflightGobSection(pop_bytes, layout, limits);
        if (!decoded)
            return std::unexpected(decoded.error());
        decoded = PreflightAclSection(pop_bytes, layout, limits);
        if (!decoded)
            return std::unexpected(decoded.error());
        decoded = PreflightNpcSection(pop_bytes, layout, limits);
        if (!decoded)
            return std::unexpected(decoded.error());
        decoded = PreflightNavSection(pop_bytes, layout, limits);
        if (!decoded)
            return std::unexpected(decoded.error());
        decoded = PreflightPlayerSection(pop_bytes, layout, limits);
        if (!decoded)
            return std::unexpected(decoded.error());
        decoded = PreflightEnvironmentSection(pop_bytes, layout, limits);
        if (!decoded)
            return std::unexpected(decoded.error());
        decoded = PreflightDirectionalLightSection(pop_bytes, layout, limits);
        if (!decoded)
            return std::unexpected(decoded.error());
        decoded = PreflightPointLightSection(pop_bytes, layout, limits);
        if (!decoded)
            return std::unexpected(decoded.error());
        decoded = PreflightInventorySection(pop_bytes, layout, limits);
        if (!decoded)
            return std::unexpected(decoded.error());
        decoded = PreflightWeaponSection(pop_bytes, layout, limits);
        if (!decoded)
            return std::unexpected(decoded.error());
        decoded = PreflightCameraSection(pop_bytes, layout, limits);
        if (!decoded)
            return std::unexpected(decoded.error());
        decoded = PreflightInstanceLinkSection(pop_bytes, layout, limits);
        if (!decoded)
            return std::unexpected(decoded.error());
        decoded = PreflightSoundEmitterSection(pop_bytes, layout, limits);
        if (!decoded)
            return std::unexpected(decoded.error());
        decoded = PreflightSkySection(pop_bytes, layout, limits);
        if (!decoded)
            return std::unexpected(decoded.error());
        return layout;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            Error(asset::DecodeErrorCode::LimitExceeded, "POP decoder allocation"));
    }
    catch (const std::length_error&)
    {
        return std::unexpected(
            Error(asset::DecodeErrorCode::Overflow, "POP decoder allocation length"));
    }
}
} // namespace

asset::DecodeResult<PopGameObjectsIR> DecodePopGameObjects(
    const std::span<const std::byte> pop_bytes, const asset::DecodeLimits requested_limits)
{
    const asset::DecodeLimits limits = TightenToCeilings(requested_limits);
    auto layout = Preflight(pop_bytes, limits);
    if (!layout)
        return std::unexpected(layout.error());

    try
    {
        PopGameObjectsIR result{
            .gob_section_count = layout->gob_section_count,
            .acl_section_count = layout->acl_section_count,
            .npc_section_count = layout->npc_section_count,
            .nav_node_count = layout->nav_node_count,
            .hotbox_count = layout->hotbox_count,
            .plr_section_count = layout->plr_section_count,
            .wpn_section_count = layout->wpn_section_count,
            .dir_section_count = layout->dir_section_count,
            .pnt_section_count = layout->pnt_section_count,
            .env_section_count = layout->env_section_count,
            .inv_section_count = layout->inv_section_count,
            .inl_section_count = layout->inl_section_count,
            .cam_section_count = layout->cam_section_count,
            .snd_section_count = layout->snd_section_count,
            .sky_section_count = layout->sky_section_count,
        };
        result.game_objects.reserve(layout->game_objects.size());
        auto read_links = [&pop_bytes](const std::size_t offset, const std::uint32_t count,
                                       std::vector<PopGameObjectLink>& out) {
            out.reserve(count);
            for (std::uint32_t idx = 0U; idx < count; ++idx)
            {
                const std::size_t off = offset + static_cast<std::size_t>(idx) * 8U;
                out.push_back(PopGameObjectLink{
                    .level_id = *ReadU32(pop_bytes, off),
                    .ref_id = *ReadU32(pop_bytes, off + 4U),
                });
            }
        };
        for (const GobObjectLayout& gob : layout->game_objects)
        {
            PopGameObject obj{
                .kind = gob.kind,
                .level_id = gob.level_id,
                .object_id = gob.object_id,
                .name =
                    std::string(reinterpret_cast<const char*>(pop_bytes.data() + gob.name_offset),
                                gob.name_length),
                .secondary_name =
                    gob.secondary_name_length > 0U
                        ? std::string(reinterpret_cast<const char*>(pop_bytes.data() +
                                                                    gob.secondary_name_offset),
                                      gob.secondary_name_length)
                        : std::string(),
                .position = gob.position,
                .basis_3x3 = gob.basis_3x3,
                .anim_flags = gob.anim_flags,
                .anim_param0 = gob.anim_param0,
                .anim_param1 = gob.anim_param1,
            };
            read_links(gob.links_offset, gob.link_count, obj.links);
            read_links(gob.extra_links_offset, gob.extra_link_count, obj.extra_links);
            obj.keyframes.reserve(gob.keyframe_count);
            for (std::uint32_t idx = 0U; idx < gob.keyframe_count; ++idx)
            {
                const std::size_t off =
                    gob.keyframes_offset + static_cast<std::size_t>(idx) * kGobKeyframeBytes;
                obj.keyframes.push_back(PopGameObjectKeyframe{
                    .position =
                        asset::Float3IR{
                            .x = *ReadF32(pop_bytes, off),
                            .y = *ReadF32(pop_bytes, off + 4U),
                            .z = *ReadF32(pop_bytes, off + 8U),
                        },
                    .quaternion =
                        std::array<float, 4U>{
                            *ReadF32(pop_bytes, off + 12U),
                            *ReadF32(pop_bytes, off + 16U),
                            *ReadF32(pop_bytes, off + 20U),
                            *ReadF32(pop_bytes, off + 24U),
                        },
                });
            }
            read_links(gob.attached_links_offset, gob.attached_link_count, obj.attached_links);
            result.game_objects.push_back(std::move(obj));
        }

        result.acl_entries.reserve(layout->acl_entries.size());
        for (const AclEntryLayout& acl : layout->acl_entries)
        {
            PopAclEntry entry{};
            entry.visible_zones.reserve(acl.pair_count);
            for (std::uint32_t idx = 0U; idx < acl.pair_count; ++idx)
            {
                const std::size_t off = acl.zones_offset + static_cast<std::size_t>(idx) * 8U;
                entry.visible_zones.push_back(PopAclVisibleZone{
                    .level_id = *ReadU32(pop_bytes, off),
                    .zone_p2 = *ReadU32(pop_bytes, off + 4U),
                });
            }
            result.acl_entries.push_back(std::move(entry));
        }

        result.npc_spawns.reserve(layout->npc_spawns.size());
        for (const NpcLayout& npc : layout->npc_spawns)
        {
            result.npc_spawns.push_back(PopNpcSpawn{
                .id = npc.id,
                .model =
                    std::string(reinterpret_cast<const char*>(pop_bytes.data() + npc.model_offset),
                                npc.model_length),
                .position = npc.position,
                .basis_3x3 = npc.basis_3x3,
                .has_basis_3x3 = npc.has_basis_3x3,
                .is_player_start = (npc.id == kPopPlayerStartNpcId),
            });
        }

        result.nav_nodes.reserve(layout->nav_nodes.size());
        for (const NavNodeLayout& node_layout : layout->nav_nodes)
        {
            PopNavNode node{
                .id = node_layout.id,
                .position = node_layout.position,
            };
            node.links.reserve(node_layout.link_count);
            std::size_t link_offset = node_layout.links_offset;
            for (std::uint32_t link = 0U; link < node_layout.link_count; ++link)
            {
                node.links.push_back(PopNavLink{
                    .neighbor = *ReadU32(pop_bytes, link_offset),
                    .weight = *ReadU32(pop_bytes, link_offset + 4U),
                });
                link_offset += 8U;
            }
            result.nav_nodes.push_back(std::move(node));
        }

        result.player_spawns.reserve(layout->player_spawns.size());
        for (const PlayerSpawnLayout& plr : layout->player_spawns)
        {
            result.player_spawns.push_back(PopPlayerSpawn{
                .id = plr.id,
                .name =
                    std::string(reinterpret_cast<const char*>(pop_bytes.data() + plr.name_offset),
                                plr.name_length),
                .position = plr.position,
                .basis_3x3 = plr.basis_3x3,
            });
        }

        result.environments = std::move(layout->environments);
        result.directional_lights = std::move(layout->directional_lights);
        result.point_lights = std::move(layout->point_lights);
        result.inventory_placements = std::move(layout->inventory_placements);
        result.cameras = std::move(layout->cameras);
        result.instance_links = std::move(layout->instance_links);

        result.weapon_loadouts.reserve(layout->weapon_loadouts.size());
        for (const WeaponLoadoutLayout& wpn : layout->weapon_loadouts)
        {
            PopWeaponLoadoutEntry entry{};
            entry.item_ids.reserve(wpn.item_count);
            for (std::uint32_t idx = 0U; idx < wpn.item_count; ++idx)
            {
                entry.item_ids.push_back(
                    *ReadU32(pop_bytes, wpn.items_offset + static_cast<std::size_t>(idx) * 4U));
            }
            result.weapon_loadouts.push_back(std::move(entry));
        }

        result.sound_emitters.reserve(layout->sound_emitters.size());
        for (const SoundEmitterLayout& snd : layout->sound_emitters)
        {
            PopSoundEmitter emitter{
                .id = snd.id,
                .level_id = snd.level_id,
                .name =
                    std::string(reinterpret_cast<const char*>(pop_bytes.data() + snd.name_offset),
                                snd.name_length),
                .position = snd.position,
                .basis_3x3 = snd.basis_3x3,
            };
            emitter.links.reserve(snd.link_count);
            for (std::uint32_t idx = 0U; idx < snd.link_count; ++idx)
            {
                const std::size_t off = snd.links_offset + static_cast<std::size_t>(idx) * 8U;
                emitter.links.push_back(PopSoundEmitterLink{
                    .level_id = *ReadU32(pop_bytes, off),
                    .ref_id = *ReadU32(pop_bytes, off + 4U),
                });
            }
            result.sound_emitters.push_back(std::move(emitter));
        }

        result.skies.reserve(layout->skies.size());
        for (const SkyDescriptorLayout& sky : layout->skies)
        {
            result.skies.push_back(PopSkyDescriptor{
                .id = sky.id,
                .name =
                    std::string(reinterpret_cast<const char*>(pop_bytes.data() + sky.name_offset),
                                sky.name_length),
                .param0 = sky.param0,
                .param1 = sky.param1,
                .flags = sky.flags,
            });
        }

        return result;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            Error(asset::DecodeErrorCode::LimitExceeded, "POP decoder allocation"));
    }
    catch (const std::length_error&)
    {
        return std::unexpected(
            Error(asset::DecodeErrorCode::Overflow, "POP decoder allocation length"));
    }
}
} // namespace omega::retail
