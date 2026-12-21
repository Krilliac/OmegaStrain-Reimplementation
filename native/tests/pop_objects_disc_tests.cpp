// Opt-in private-data aggregate structural verification for extended .POP game-object decoding
// (GOB:, ACL:, NPC:, NOD:, PLR:, ENV:, DIR:, PNT:, INV:, WPN:, CAM:, INL:, SND:, SKY:). Skips
// (exit 77) unless
// OPENOMEGA_PRIVATE_RETAIL_DATA names an ISO image or an extracted disc folder. Reads only;
// never writes disc data.
//
// Scope: structural/provisional only. Confirms bounded decode, numeric invariants, and zero
// decode errors across all mounted levels; asserts no retail gameplay semantics parity.
//
// Privacy: prints ONE aggregate SUMMARY line. Zero level codes, paths, object names, hashes,
// offsets, or payload bytes are ever printed; any nonzero aggregate below the 32-item cohort
// floor is reported as "suppressed".

#include "omega/content/game_data_service.h"
#include "omega/retail/pop_game_objects_decoder.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>

namespace
{
using namespace omega;

constexpr std::uint64_t kCohortFloor = 32U;

[[nodiscard]] std::optional<std::filesystem::path> PrivateRetailDataPath()
{
#if defined(_WIN32)
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
    const wchar_t* const value = _wgetenv(L"OPENOMEGA_PRIVATE_RETAIL_DATA");
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
    if (value == nullptr || value[0] == L'\0')
        return std::nullopt;
    return std::filesystem::path(value);
#else
    const char* const value = std::getenv("OPENOMEGA_PRIVATE_RETAIL_DATA");
    if (value == nullptr || value[0] == '\0')
        return std::nullopt;
    return std::filesystem::path(value);
#endif
}

[[nodiscard]] std::string Shown(const std::uint64_t value)
{
    if (value > 0U && value < kCohortFloor)
        return "suppressed";
    return std::to_string(value);
}

[[nodiscard]] bool IsFinite3(const asset::Float3IR& v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] bool IsColor3(const asset::Float3IR& v) noexcept
{
    return IsFinite3(v) && v.x >= 0.0F && v.x <= 4.0F && v.y >= 0.0F && v.y <= 4.0F &&
           v.z >= 0.0F && v.z <= 4.0F;
}
} // namespace

int main()
{
    const auto root = PrivateRetailDataPath();
    if (!root)
    {
        std::cout << "SKIP pop_objects_disc_tests: OPENOMEGA_PRIVATE_RETAIL_DATA is unset\n";
        return 77;
    }

    auto service = content::GameDataService::Open({.root = *root});
    if (!service)
    {
        std::cout << "ERROR open failed: " << content::GameDataErrorCodeName(service.error().code)
                  << "\n";
        return 1;
    }

    const auto levels = service->ListAvailableLevels();
    if (!levels || levels->empty())
    {
        std::cout << "ERROR no levels enumerated\n";
        return 1;
    }

    std::uint64_t levels_checked = 0U;
    std::uint64_t total_gobs = 0U;
    std::uint64_t total_acls = 0U;
    std::uint64_t total_npcs = 0U;
    std::uint64_t total_nav_nodes = 0U;
    std::uint64_t total_players = 0U;
    std::uint64_t total_envs = 0U;
    std::uint64_t total_dirs = 0U;
    std::uint64_t total_pnts = 0U;
    std::uint64_t total_invs = 0U;
    std::uint64_t total_wpns = 0U;
    std::uint64_t total_cams = 0U;
    std::uint64_t total_inls = 0U;
    std::uint64_t total_snds = 0U;
    std::uint64_t total_skies = 0U;
    std::uint64_t errors = 0U;

    for (const content::AvailableLevelInfo& info : *levels)
    {
        ++levels_checked;
        const auto loaded = service->LoadLevelGameObjects(info.level_code);
        if (!loaded)
        {
            ++errors;
            continue;
        }
        const retail::PopGameObjectsIR& pop = *loaded;

        if (pop.game_objects.size() != pop.gob_section_count ||
            pop.acl_entries.size() != pop.acl_section_count ||
            pop.nav_nodes.size() > pop.nav_node_count ||
            pop.player_spawns.size() > pop.plr_section_count ||
            pop.environments.size() > pop.env_section_count ||
            pop.directional_lights.size() > pop.dir_section_count ||
            pop.point_lights.size() > pop.pnt_section_count ||
            pop.inventory_placements.size() > pop.inv_section_count ||
            pop.weapon_loadouts.size() > pop.wpn_section_count ||
            pop.cameras.size() > pop.cam_section_count ||
            pop.instance_links.size() > pop.inl_section_count ||
            pop.sound_emitters.size() > pop.snd_section_count ||
            pop.skies.size() > pop.sky_section_count)
        {
            ++errors;
        }

        for (const retail::PopGameObject& gob : pop.game_objects)
        {
            if (gob.name.empty() || !IsFinite3(gob.position))
                ++errors;
            for (const float v : gob.basis_3x3)
            {
                if (!std::isfinite(v))
                    ++errors;
            }
            if (!std::isfinite(gob.anim_param0) || !std::isfinite(gob.anim_param1))
                ++errors;
            for (const retail::PopGameObjectKeyframe& kf : gob.keyframes)
            {
                if (!IsFinite3(kf.position))
                    ++errors;
                for (const float q : kf.quaternion)
                {
                    if (!std::isfinite(q))
                        ++errors;
                }
            }
        }
        for (const retail::PopNpcSpawn& npc : pop.npc_spawns)
        {
            if (npc.model.empty() || !IsFinite3(npc.position))
                ++errors;
        }
        for (const retail::PopNavNode& node : pop.nav_nodes)
        {
            if (!IsFinite3(node.position))
                ++errors;
        }
        for (const retail::PopPlayerSpawn& plr : pop.player_spawns)
        {
            if (!IsFinite3(plr.position))
                ++errors;
            for (const float v : plr.basis_3x3)
            {
                if (!std::isfinite(v))
                    ++errors;
            }
        }
        for (const retail::PopEnvironmentParams& env : pop.environments)
        {
            if (!IsColor3(env.ambient_rgb) || !IsColor3(env.fog_rgb) ||
                !std::isfinite(env.fog_near) || !std::isfinite(env.fog_far) ||
                env.fog_near < 0.0F || env.fog_near > env.fog_far)
            {
                ++errors;
            }
        }
        for (const retail::PopDirectionalLight& dir : pop.directional_lights)
        {
            const float mag = std::sqrt(dir.direction.x * dir.direction.x +
                                        dir.direction.y * dir.direction.y +
                                        dir.direction.z * dir.direction.z);
            if (!IsFinite3(dir.direction) || !std::isfinite(mag) || mag < 0.95F || mag > 1.05F ||
                !IsColor3(dir.color_rgb) || !std::isfinite(dir.intensity) || dir.intensity < 0.0F)
            {
                ++errors;
            }
        }
        for (const retail::PopPointLight& pnt : pop.point_lights)
        {
            if (!IsFinite3(pnt.position) || !IsColor3(pnt.color_rgb) ||
                !std::isfinite(pnt.inner_radius) || !std::isfinite(pnt.outer_radius) ||
                pnt.inner_radius < 0.0F || pnt.outer_radius < 0.0F)
            {
                ++errors;
            }
        }
        for (const retail::PopInventoryPlacement& inv : pop.inventory_placements)
        {
            if (!IsFinite3(inv.position))
                ++errors;
        }
        for (const retail::PopCameraPlacement& cam : pop.cameras)
        {
            for (const float v : cam.params)
            {
                if (!std::isfinite(v))
                    ++errors;
            }
        }
        for (const retail::PopInstanceLink& inl : pop.instance_links)
        {
            if (!IsFinite3(inl.position))
                ++errors;
        }
        for (const retail::PopSoundEmitter& snd : pop.sound_emitters)
        {
            if (!IsFinite3(snd.position))
                ++errors;
            for (const float v : snd.basis_3x3)
            {
                if (!std::isfinite(v))
                    ++errors;
            }
        }
        for (const retail::PopSkyDescriptor& sky : pop.skies)
        {
            if (sky.name.empty() || !std::isfinite(sky.param0) || !std::isfinite(sky.param1))
                ++errors;
        }

        total_gobs += pop.game_objects.size();
        total_acls += pop.acl_entries.size();
        total_npcs += pop.npc_spawns.size();
        total_nav_nodes += pop.nav_nodes.size();
        total_players += pop.player_spawns.size();
        total_envs += pop.environments.size();
        total_dirs += pop.directional_lights.size();
        total_pnts += pop.point_lights.size();
        total_invs += pop.inventory_placements.size();
        total_wpns += pop.weapon_loadouts.size();
        total_cams += pop.cameras.size();
        total_inls += pop.instance_links.size();
        total_snds += pop.sound_emitters.size();
        total_skies += pop.skies.size();
    }

    std::cout << "SUMMARY pop_objects_disc_tests: levels=" << levels_checked
              << " gobs=" << Shown(total_gobs)
              << " acls=" << Shown(total_acls)
              << " npcs=" << Shown(total_npcs)
              << " nav_nodes=" << Shown(total_nav_nodes)
              << " players=" << Shown(total_players)
              << " envs=" << Shown(total_envs)
              << " dirs=" << Shown(total_dirs)
              << " pnts=" << Shown(total_pnts)
              << " invs=" << Shown(total_invs)
              << " wpns=" << Shown(total_wpns)
              << " cams=" << Shown(total_cams)
              << " inls=" << Shown(total_inls)
              << " snds=" << Shown(total_snds)
              << " skies=" << Shown(total_skies)
              << " errors=" << errors << "\n";

    // Non-vacuity: ensure every major extended .POP family decoded nonzero items across the disc.
    if (levels_checked == 0U || total_gobs == 0U || total_acls == 0U || total_npcs == 0U ||
        total_nav_nodes == 0U ||
        total_players == 0U || total_envs == 0U || total_dirs == 0U ||
        total_pnts == 0U || total_invs == 0U || total_wpns == 0U || total_inls == 0U ||
        total_snds == 0U || total_skies == 0U)
    {
        std::cout << "ERROR non-vacuity check failed for decoded POP families\n";
        return 1;
    }

    return errors == 0U ? 0 : 1;
}
