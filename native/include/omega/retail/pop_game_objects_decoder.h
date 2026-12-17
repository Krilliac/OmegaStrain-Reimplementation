#pragma once

#include "omega/asset/decode.h"
#include "omega/asset/geometry_ir.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace omega::retail
{
// PROVISIONAL / EXPERIMENTAL. This header exposes a candidate decoder for the post-terrain game
// object sections of a level container. The record layouts below are project hypotheses read from
// the byte stream; they are not proven retail behavior, and the result carries no gameplay
// semantics. It is deliberately outside the canonical omega::asset IR.

// One decoded spawn candidate from the NPC: section: the source handle id, the model/type name,
// and the world position. Carries no behavior -- only placement + type.
struct PopNpcSpawn
{
    std::uint32_t id = 0U;
    std::string model;
    asset::Float3IR position;

    bool operator==(const PopNpcSpawn&) const = default;
};

// One adjacency edge of a nav node: the neighbor node index and its edge weight.
struct PopNavLink
{
    std::uint32_t neighbor = 0U;
    std::uint32_t weight = 0U;

    bool operator==(const PopNavLink&) const = default;
};

// One decoded NOD: nav-graph node candidate: the source handle id, world position, and its
// adjacency list. Every neighbor index is strictly below the section's declared node count, but
// nodes this walk skipped may be referenced; consumers must still treat indices as untrusted.
struct PopNavNode
{
    std::uint32_t id = 0U;
    asset::Float3IR position;
    std::vector<PopNavLink> links;

    bool operator==(const PopNavNode&) const = default;
};

// Decoded POP game objects. NPC: spawn candidates and the NOD: nav-graph nodes actually decoded,
// plus the declared section counts (a node may be skipped when its variant layout is not cleanly
// walkable, so nav_nodes.size() <= nav_node_count always holds). BOX: is a count only.
struct PopGameObjectsIR
{
    std::vector<PopNpcSpawn> npc_spawns;
    std::vector<PopNavNode> nav_nodes;
    std::uint32_t npc_section_count = 0U;
    std::uint32_t nav_node_count = 0U;
    std::uint32_t hotbox_count = 0U;

    bool operator==(const PopGameObjectsIR&) const = default;
};

// [any worker thread; reentrant] Decodes the POP file's post-TER GOB game-object sections.
// Locates the fixed typed sections (each: 4-char tag + u32 count) and extracts NPC: spawn
// candidates. Each NPC record is
//   section_tag(u32 in 1..64, defaulting to 12) + id(u32) + NUL-terminated model name + params +
//   f32 pos[3] + orientation
// so the world position is read at align4(8 + name_len + 1) + 12 from the record start. The walk
// resolves each section's leading record tag (falling back fail-closed to 12), splits on that
// delimiter, and only emits records that carry a valid model name and a finite, bounded position
// -- fail-soft: variant / nameless records are skipped, never aborting the decode. Also reports
// the NOD: and BOX: declared counts. Caller limits can only tighten the fixed decoder ceilings
// (the asset::DecodeLimits defaults); a larger caller value is clamped. Errors never include
// input-derived text.
[[nodiscard]] asset::DecodeResult<PopGameObjectsIR> DecodePopGameObjects(
    std::span<const std::byte> pop_bytes, asset::DecodeLimits limits = {});
} // namespace omega::retail
