// Opt-in private-data aggregate verification for GameDataService::LoadSkinnedActorBundle across
// all mounted retail levels (ISO image or extracted disc folder). Skips (exit 77) unless
// OPENOMEGA_PRIVATE_RETAIL_DATA is set. Reads only; never writes disc data.
//
// Scope: provisional diagnostic actor bundle assembly only; makes zero retail parity claims.
//
// Privacy: prints ONE aggregate SUMMARY line. Zero level codes, archive/member names, paths,
// hashes, offsets, or payload bytes are ever printed; any nonzero count below the 32-item cohort
// floor is reported as "suppressed".

#include "omega/content/game_data_service.h"

#include <array>
#include <cmath>
#include <cstddef>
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

[[nodiscard]] bool ValidateActorBundle(
    const content::LoadedSkinnedActorBundle& bundle, const bool require_head_joint = false)
{
    if (bundle.model.mesh.positions.empty() || bundle.model.mesh.triangle_indices.empty() ||
        (bundle.model.mesh.triangle_indices.size() % 3U) != 0U ||
        bundle.decoded_part_count == 0U || bundle.total_triangles == 0U ||
        bundle.part_uvs.size() != bundle.model.mesh.positions.size() ||
        bundle.part_ranges.empty() ||
        bundle.part_ranges.size() != bundle.decoded_part_count ||
        bundle.part_textures.empty() ||
        !bundle.has_skeleton || !bundle.model.skeleton.has_value() ||
        bundle.model.skeleton->joints.empty() || !bundle.model.skin_influences.has_value() ||
        bundle.model.skin_influences->size() != bundle.model.mesh.positions.size() ||
        bundle.clips.empty())
    {
        return false;
    }

    for (const asset::Float3IR& p : bundle.model.mesh.positions)
    {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
            return false;
    }
    for (const std::array<float, 2>& uv : bundle.part_uvs)
    {
        if (!std::isfinite(uv[0]) || !std::isfinite(uv[1]))
            return false;
    }
    const std::size_t icount = bundle.model.mesh.triangle_indices.size();
    for (const content::LoadedActorPartRange& range : bundle.part_ranges)
    {
        if (range.first_index > icount || range.index_count > icount - range.first_index ||
            (range.index_count % 3U) != 0U ||
            (range.texture_index != static_cast<std::size_t>(-1) &&
             range.texture_index >= bundle.part_textures.size()))
        {
            return false;
        }
    }
    for (const asset::CookedAnimationClipIR& clip : bundle.clips)
    {
        if (clip.clip_name.empty() || clip.clip_name.rfind("actor_clip_", 0U) == 0U)
            return false;
    }
    const std::size_t vcount = bundle.model.mesh.positions.size();
    for (const std::uint32_t idx : bundle.model.mesh.triangle_indices)
    {
        if (static_cast<std::size_t>(idx) >= vcount)
            return false;
    }
    const std::size_t jcount = bundle.model.skeleton->joints.size();
    bool saw_head_joint = false;
    for (const asset::SkinInfluenceIR& inf : *bundle.model.skin_influences)
    {
        if (inf.used_influences == 0U ||
            inf.used_influences > asset::kMaximumSkinInfluencesPerVertex)
        {
            return false;
        }
        for (std::size_t k = 0U; k < inf.used_influences; ++k)
        {
            if (inf.joint_indices[k] >= jcount || !std::isfinite(inf.weights[k]) ||
                inf.weights[k] < 0.0F)
            {
                return false;
            }
            if (inf.joint_indices[k] == 14U && inf.weights[k] > 0.0F)
                saw_head_joint = true;
        }
    }
    if (require_head_joint && (!saw_head_joint || jcount < 21U))
        return false;
    return true;
}

[[nodiscard]] bool HasDistinctMeshGeometry(
    const content::LoadedSkinnedActorBundle& a, const content::LoadedSkinnedActorBundle& b)
{
    return a.model.mesh.positions != b.model.mesh.positions ||
           a.model.mesh.triangle_indices != b.model.mesh.triangle_indices;
}
} // namespace

int main()
{
    const auto root = PrivateRetailDataPath();
    if (!root)
    {
        std::cout << "SKIP actor_bundle_disc_tests: OPENOMEGA_PRIVATE_RETAIL_DATA is unset\n";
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
    std::uint64_t loaded_count = 0U;
    std::uint64_t total_parts = 0U;
    std::uint64_t total_verts = 0U;
    std::uint64_t total_tris = 0U;
    std::uint64_t total_clips = 0U;
    std::uint64_t textured_count = 0U;
    std::uint64_t errors = 0U;

    bool verified_modular_variants = false;
    for (const content::AvailableLevelInfo& info : *levels)
    {
        ++levels_checked;
        const auto bundle = service->LoadSkinnedActorBundle(info.level_code);
        if (!bundle || !ValidateActorBundle(*bundle))
        {
            ++errors;
            continue;
        }

        if (!verified_modular_variants)
        {
            verified_modular_variants = true;
            const auto mod_0_1 = service->LoadSkinnedActorBundle(
                info.level_code, {}, content::PackAgentVariant(0U, 1U));
            const auto mod_1_2 = service->LoadSkinnedActorBundle(
                info.level_code, {}, content::PackAgentVariant(1U, 2U));
            if (!mod_0_1 || !mod_1_2 ||
                !ValidateActorBundle(*mod_0_1, true) ||
                !ValidateActorBundle(*mod_1_2, true) ||
                !HasDistinctMeshGeometry(*bundle, *mod_0_1) ||
                !HasDistinctMeshGeometry(*bundle, *mod_1_2) ||
                !HasDistinctMeshGeometry(*mod_0_1, *mod_1_2))
            {
                ++errors;
            }
        }

        ++loaded_count;
        total_parts += bundle->decoded_part_count;
        total_verts += bundle->model.mesh.positions.size();
        total_tris += bundle->total_triangles;
        total_clips += bundle->clips.size();
        if (bundle->texture.has_value() && bundle->texture->width > 0U &&
            bundle->texture->height > 0U && !bundle->texture->rgba8_pixels.empty())
        {
            ++textured_count;
        }
    }

    if (!verified_modular_variants)
        ++errors;

    std::cout << "SUMMARY actor_bundle_disc_tests: levels=" << levels_checked
              << " loaded=" << loaded_count
              << " parts=" << Shown(total_parts)
              << " verts=" << Shown(total_verts)
              << " tris=" << Shown(total_tris)
              << " clips=" << Shown(total_clips)
              << " textured=" << Shown(textured_count)
              << " errors=" << errors << "\n";

    if (levels_checked == 0U || loaded_count != levels_checked || total_parts == 0U ||
        total_verts == 0U || total_tris == 0U || total_clips == 0U)
    {
        std::cout << "ERROR non-vacuity check failed for actor_bundle_disc_tests\n";
        return 1;
    }

    return errors == 0U ? 0 : 1;
}
