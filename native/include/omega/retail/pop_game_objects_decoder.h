#pragma once

#include "omega/asset/decode.h"
#include "omega/asset/geometry_ir.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace omega::retail
{
// PROVISIONAL / EXPERIMENTAL. This header exposes a candidate decoder for the post-terrain game
// object sections of a level container. The record layouts below are project hypotheses read from
// the byte stream; they are not proven retail behavior, and the result carries no gameplay
// semantics. It is deliberately outside the canonical omega::asset IR.

// Structural handle id identifying the mission-start player actor record in an NPC: section.
inline constexpr std::uint32_t kPopPlayerStartNpcId = 0x0801U;

// One decoded spawn candidate from the NPC: section: the source handle id, the model/type name,
// the world position, optional 3x3 orientation basis matrix (9 floats), and whether the record
// carries the structural player-start handle id. Carries no behavior -- only placement + type.
struct PopNpcSpawn
{
    std::uint32_t id = 0U;
    std::string model;
    asset::Float3IR position{};
    std::array<float, 9U> basis_3x3{};
    bool has_basis_3x3 = false;
    bool is_player_start = false;

    bool operator==(const PopNpcSpawn&) const = default;
};

// [any thread; reentrant; zero-alloc] Returns true iff `npc` represents a structural player-start
// NPC: record (`is_player_start` or handle id `kPopPlayerStartNpcId`).
[[nodiscard]] constexpr bool IsPopPlayerStartNpc(const PopNpcSpawn& npc) noexcept
{
    return npc.is_player_start || npc.id == kPopPlayerStartNpcId;
}

// [any thread; reentrant; zero-alloc] Returns true iff `name` ends with the `.par` particle
// emitter extension suffix (ASCII case-insensitive).
[[nodiscard]] constexpr bool IsPopParticleEmitterName(const std::string_view name) noexcept
{
    if (name.size() < 4U)
        return false;
    const auto ascii_lower = [](const char ch) constexpr noexcept -> char {
        return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : ch;
    };
    const std::size_t n = name.size();
    return name[n - 4U] == '.' && ascii_lower(name[n - 3U]) == 'p' &&
           ascii_lower(name[n - 2U]) == 'a' && ascii_lower(name[n - 1U]) == 'r';
}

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

// One decoded player spawn candidate from the PLR: section: handle id, printable ASCII name,
// world position, and 3x3 orientation basis matrix (9 floats).
struct PopPlayerSpawn
{
    std::uint32_t id = 0U;
    std::string name;
    asset::Float3IR position{};
    std::array<float, 9U> basis_3x3{};

    bool operator==(const PopPlayerSpawn&) const = default;
};

// One decoded environment record from the ENV: section (76 bytes / 19 words).
struct PopEnvironmentParams
{
    std::uint32_t id = 0U;
    std::uint32_t flags = 0U;
    asset::Float3IR ambient_rgb{};
    float fog_near = 0.0F;
    float fog_far = 0.0F;
    asset::Float3IR fog_rgb{};

    bool operator==(const PopEnvironmentParams&) const = default;
};

// One decoded directional light candidate from the DIR: section (44 bytes / 11 words).
struct PopDirectionalLight
{
    std::uint32_t id = 0U;
    asset::Float3IR direction{};
    asset::Float3IR color_rgb{};
    float intensity = 0.0F;

    bool operator==(const PopDirectionalLight&) const = default;
};

// One decoded point light candidate from the PNT: section (88 bytes / 22 words).
struct PopPointLight
{
    std::uint32_t id = 0U;
    asset::Float3IR position{};
    asset::Float3IR color_rgb{};
    float inner_radius = 0.0F;
    float outer_radius = 0.0F;

    bool operator==(const PopPointLight&) const = default;
};

// One decoded inventory/item placement candidate from the INV: section (84 bytes / 21 words).
struct PopInventoryPlacement
{
    std::uint32_t id = 0U;
    asset::Float3IR position{};
    std::uint32_t category_word = 0U;
    std::uint32_t subtype_word = 0U;

    bool operator==(const PopInventoryPlacement&) const = default;
};

// One decoded weapon/loadout array record from the WPN: section.
struct PopWeaponLoadoutEntry
{
    std::vector<std::uint32_t> item_ids;

    bool operator==(const PopWeaponLoadoutEntry&) const = default;
};

// One decoded camera placement record from the CAM: fixed 56-byte header table.
struct PopCameraPlacement
{
    std::uint32_t id = 0U;
    std::array<float, 12U> params{};

    [[nodiscard]] constexpr asset::Float3IR position() const noexcept
    {
        return asset::Float3IR{.x = params[0], .y = params[1], .z = params[2]};
    }

    [[nodiscard]] constexpr asset::Float3IR axis_right() const noexcept
    {
        return asset::Float3IR{.x = params[3], .y = params[4], .z = params[5]};
    }

    [[nodiscard]] constexpr asset::Float3IR axis_up() const noexcept
    {
        return asset::Float3IR{.x = params[6], .y = params[7], .z = params[8]};
    }

    [[nodiscard]] constexpr asset::Float3IR axis_forward() const noexcept
    {
        return asset::Float3IR{.x = params[9], .y = params[10], .z = params[11]};
    }

    bool operator==(const PopCameraPlacement&) const = default;
};

// One cross-reference link attached to a POP SND: sound emitter record.
struct PopSoundEmitterLink
{
    std::uint32_t level_id = 0U;
    std::uint32_t ref_id = 0U;

    bool operator==(const PopSoundEmitterLink&) const = default;
};

// One decoded sound emitter candidate from the SND: section.
struct PopSoundEmitter
{
    std::uint32_t id = 0U;
    std::uint32_t level_id = 0U;
    std::string name;
    asset::Float3IR position{};
    std::array<float, 9U> basis_3x3{};
    std::vector<PopSoundEmitterLink> links;

    bool operator==(const PopSoundEmitter&) const = default;
};

// One decoded sky descriptor candidate from the SKY: section.
struct PopSkyDescriptor
{
    std::uint32_t id = 0U;
    std::string name;
    float param0 = 0.0F;
    float param1 = 0.0F;
    std::uint32_t flags = 0U;

    bool operator==(const PopSkyDescriptor&) const = default;
};

// One decoded instance link record from the INL: section (36 bytes / 9 words).
// `id` = level/sub-map ID, `param1` = unique per-level zone ID (referenced by ACL: and
// GOB: links), `param2` = index into `acl_entries` (0 .. acl_entries.size() - 1).
struct PopInstanceLink
{
    std::uint32_t id = 0U;
    std::uint32_t param1 = 0U;
    std::uint32_t param2 = 0U;
    asset::Float3IR aabb_min{};
    asset::Float3IR aabb_max{};
    asset::Float3IR position{};

    bool operator==(const PopInstanceLink&) const = default;
};

// One cross-reference link attached to a POP GOB: record.
// For `links`, `(level_id, ref_id)` references `(INL::id, INL::param1)`; for
// `attached_links`, `(level_id, ref_id)` references `(GOB::level_id, GOB::object_id)`.
struct PopGameObjectLink
{
    std::uint32_t level_id = 0U;
    std::uint32_t ref_id = 0U;

    bool operator==(const PopGameObjectLink&) const = default;
};

// One decoded animation keyframe from a POP GOB: kind=2/3 record (position + quaternion).
struct PopGameObjectKeyframe
{
    asset::Float3IR position{};
    std::array<float, 4U> quaternion{};

    bool operator==(const PopGameObjectKeyframe&) const = default;
};

// One decoded object placement/link record from the GOB: section.
struct PopGameObject
{
    std::uint32_t kind = 0U;
    std::uint32_t level_id = 0U;
    std::uint32_t object_id = 0U;
    std::string name;
    std::string secondary_name;
    asset::Float3IR position{};
    std::array<float, 9U> basis_3x3{};
    std::vector<PopGameObjectLink> links;
    std::vector<PopGameObjectLink> extra_links;
    std::uint32_t anim_flags = 0U;
    float anim_param0 = 0.0F;
    float anim_param1 = 0.0F;
    std::vector<PopGameObjectKeyframe> keyframes;
    std::vector<PopGameObjectLink> attached_links;

    bool operator==(const PopGameObject&) const = default;
};

// One (level_id, zone_p2) PVS reference inside `acl_entries[INL::param2]`.
// Across all 18 retail levels, `zone_p2` references `INL::param1` (the zone ID).
struct PopAclVisibleZone
{
    std::uint32_t level_id = 0U;
    std::uint32_t zone_p2 = 0U;

    bool operator==(const PopAclVisibleZone&) const = default;
};

// One decoded PVS visibility list entry from the ACL: section.
struct PopAclEntry
{
    std::vector<PopAclVisibleZone> visible_zones;

    bool operator==(const PopAclEntry&) const = default;
};

// Decoded POP game objects across GOB:, ACL:, NPC:, NOD:, PLR:, ENV:, DIR:, PNT:, INV:, WPN:,
// CAM:, INL:, SND:, and SKY:, plus declared section counts (BOX: remains a count only).
// Variant/malformed records are skipped fail-soft so decoded vector sizes never exceed declared
// section counts where bounded.
struct PopGameObjectsIR
{
    std::vector<PopGameObject> game_objects;
    std::vector<PopAclEntry> acl_entries;
    std::vector<PopNpcSpawn> npc_spawns;
    std::vector<PopNavNode> nav_nodes;
    std::vector<PopPlayerSpawn> player_spawns;
    std::vector<PopEnvironmentParams> environments;
    std::vector<PopDirectionalLight> directional_lights;
    std::vector<PopPointLight> point_lights;
    std::vector<PopInventoryPlacement> inventory_placements;
    std::vector<PopWeaponLoadoutEntry> weapon_loadouts;
    std::vector<PopCameraPlacement> cameras;
    std::vector<PopInstanceLink> instance_links;
    std::vector<PopSoundEmitter> sound_emitters;
    std::vector<PopSkyDescriptor> skies;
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

    bool operator==(const PopGameObjectsIR&) const = default;
};

// [any thread; reentrant; zero-alloc] Returns a non-owning pointer to the first finite NPC:
// record matching `IsPopPlayerStartNpc` (handle id `kPopPlayerStartNpcId`), or nullptr if none.
// Lifetime is tied to `pop.npc_spawns`.
[[nodiscard]] inline const PopNpcSpawn* FindPrimaryPlayerStartNpc(
    const PopGameObjectsIR& pop) noexcept
{
    for (const PopNpcSpawn& npc : pop.npc_spawns)
    {
        if (IsPopPlayerStartNpc(npc) && std::isfinite(npc.position.x) &&
            std::isfinite(npc.position.y) && std::isfinite(npc.position.z))
        {
            return &npc;
        }
    }
    return nullptr;
}

// [any worker thread; reentrant] Decodes the POP file's post-TER GOB game-object sections.
// Locates the fixed typed sections (each: 4-char tag + u32 count) and extracts GOB: objects,
// ACL: PVS entries, NPC: spawns, NOD: nav-graph nodes, PLR: player spawns, ENV: environment/fog
// params, DIR: directional lights, PNT: point lights, INV: inventory placements, WPN: weapon
// loadout entries, CAM: camera records, INL: instance links, SND: sound emitters, and SKY:
// descriptors, plus declared section counts (including BOX:). Missing or variant sections fail
// soft without aborting already-valid sections; caller DecodeLimits can only tighten the fixed
// decoder ceilings (the asset::DecodeLimits defaults) and fail closed on LimitExceeded or
// Overflow. Errors never include input-derived text.
[[nodiscard]] asset::DecodeResult<PopGameObjectsIR> DecodePopGameObjects(
    std::span<const std::byte> pop_bytes, asset::DecodeLimits limits = {});
} // namespace omega::retail
