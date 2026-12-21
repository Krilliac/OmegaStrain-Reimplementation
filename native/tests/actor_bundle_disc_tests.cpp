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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

struct MaterialCoverage
{
    std::uint64_t bound = 0U;
    std::uint64_t with_uv_area = 0U;
    std::uint64_t subtexel = 0U;
};

// Run after index, range and finiteness validation. Solid materials may
// legitimately use one texel, so UV area and span are diagnostic only.
// Require a bound material without emitting coordinates, identifiers or colors.
[[nodiscard]] bool MeasureMaterialCoverage(
    const content::LoadedSkinnedActorBundle& bundle, MaterialCoverage& coverage)
{
    const auto previous = coverage.bound;
    for (const auto& range : bundle.part_ranges)
    {
        if (range.texture_index >= bundle.part_textures.size() || range.index_count == 0U)
            continue;
        const auto& tex = bundle.part_textures[range.texture_index];
        if (tex.width == 0U || tex.height == 0U || tex.rgba8_pixels.size() % 4U != 0U ||
            tex.rgba8_pixels.size() / 4U != static_cast<std::uint64_t>(tex.width) * tex.height)
            return false;
        ++coverage.bound;
        const auto uv = [&](const std::size_t i) {
            return bundle.part_uvs[bundle.model.mesh.triangle_indices[range.first_index + i]];
        };
        auto low = uv(0U);
        auto high = low;
        bool has_area = false;
        for (std::size_t i = 0U; i < range.index_count; i += 3U)
        {
            const auto a = uv(i);
            const auto b = uv(i + 1U);
            const auto c = uv(i + 2U);
            for (std::size_t axis = 0U; axis < 2U; ++axis)
            {
                low[axis] = std::min({low[axis], a[axis], b[axis], c[axis]});
                high[axis] = std::max({high[axis], a[axis], b[axis], c[axis]});
            }
            const double area = (double(b[0]) - a[0]) * (double(c[1]) - a[1]) -
                                (double(b[1]) - a[1]) * (double(c[0]) - a[0]);
            has_area = has_area || area != 0.0;
        }
        if (has_area)
            ++coverage.with_uv_area;
        if ((double(high[0]) - low[0]) * tex.width <= 1.0 &&
            (double(high[1]) - low[1]) * tex.height <= 1.0)
            ++coverage.subtexel;
    }
    return coverage.bound > previous;
}

[[nodiscard]] bool CheckCoverageControls()
{
    content::LoadedSkinnedActorBundle sample{};
    sample.model.mesh.triangle_indices = {0U, 1U, 2U};
    sample.part_ranges = {{.first_index = 0U, .index_count = 3U, .texture_index = 0U}};
    sample.part_uvs.assign(3U, {0.75F, 0.25F});
    sample.part_textures = {{.width = 1U, .height = 1U, .rgba8_pixels = {0U, 255U, 0U, 255U}}};
    MaterialCoverage metrics{};
    if (!MeasureMaterialCoverage(sample, metrics) || metrics.bound != 1U ||
        metrics.with_uv_area != 0U || metrics.subtexel != 1U)
        return false;
    sample.part_uvs = {{0.0F, 0.0F}, {1.0F, 0.0F}, {0.0F, 1.0F}};
    if (!MeasureMaterialCoverage(sample, metrics) || metrics.with_uv_area != 1U)
        return false;
    sample.part_textures.front().rgba8_pixels.pop_back();
    if (MeasureMaterialCoverage(sample, metrics))
        return false;
    sample.part_ranges.front().texture_index = static_cast<std::size_t>(-1);
    return !MeasureMaterialCoverage(sample, metrics);
}

// Independent of the loader's quantized coverage check. Merge the actual
// triangle height intervals and reject gaps spanning over 40% of the figure.
[[nodiscard]] bool HasContinuousFigure(const content::LoadedSkinnedActorBundle& bundle)
{
    const auto& mesh = bundle.model.mesh;
    if (mesh.triangle_indices.empty() || mesh.triangle_indices.size() % 3U != 0U)
        return false;
    std::vector<std::pair<float, float>> spans;
    spans.reserve(mesh.triangle_indices.size() / 3U);
    for (std::size_t i = 0U; i < mesh.triangle_indices.size(); i += 3U)
    {
        const float a = mesh.positions.at(mesh.triangle_indices[i]).z;
        const float b = mesh.positions.at(mesh.triangle_indices[i + 1U]).z;
        const float c = mesh.positions.at(mesh.triangle_indices[i + 2U]).z;
        if (!std::isfinite(a) || !std::isfinite(b) || !std::isfinite(c))
            return false;
        spans.emplace_back(std::min({a, b, c}), std::max({a, b, c}));
    }
    std::sort(spans.begin(), spans.end());
    double top = spans.front().second;
    double gap = 0.0;
    for (const auto& [low, high] : spans)
    {
        gap = std::max(gap, low - top);
        top = std::max(top, static_cast<double>(high));
    }
    const double height = top - spans.front().first;
    return height > 0.0 && gap <= height * 0.40;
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
// A numbered face is a material change, never a different body. Compare
// the resolved textures and require every exposed choice to be distinct.
[[nodiscard]] bool CheckCreationFaces(const content::GameDataService& service,
    const std::string_view level, const std::uint32_t body)
{
    const auto base = service.LoadSkinnedActorBundle(
        level, {}, content::PackAgentVariant(body, 0U));
    if (!base || !ValidateActorBundle(*base, true) || !base->creation_hair_slot ||
        *base->creation_hair_slot >= base->part_textures.size() ||
        std::count_if(base->part_ranges.begin(), base->part_ranges.end(),
            [&](const auto& part) { return part.texture_index == *base->creation_hair_slot; }) != 1)
        return false;
    std::optional<std::size_t> changed_part;
    std::vector<content::OwnedRgba8Texture> faces;
    for (std::uint32_t head = 1U; head < content::kMaxAgentHeadVariants; ++head)
    {
        auto pick = service.LoadSkinnedActorBundle(
            level, {}, content::PackAgentVariant(body, head));
        if (!pick || !ValidateActorBundle(*pick, true) || base->model != pick->model ||
            base->part_uvs != pick->part_uvs || base->part_normals != pick->part_normals ||
            base->part_ranges != pick->part_ranges ||
            base->creation_hair_slot != pick->creation_hair_slot ||
            *base->creation_hair_slot >= pick->part_textures.size() ||
            base->part_textures[*base->creation_hair_slot] !=
                pick->part_textures[*base->creation_hair_slot])
            return false;
        std::optional<std::size_t> difference;
        for (std::size_t i = 0; i < base->part_ranges.size(); ++i)
        {
            const auto slot = base->part_ranges[i].texture_index;
            if (slot >= base->part_textures.size() || slot >= pick->part_textures.size())
                return false;
            if (base->part_textures[slot] != pick->part_textures[slot])
            {
                if (difference)
                    return false;
                difference = i;
            }
        }
        if (!difference || (changed_part && difference != changed_part))
            return false;
        changed_part = difference;
        const auto slot = pick->part_ranges[*difference].texture_index;
        auto& face = pick->part_textures[slot];
        if (std::find(faces.begin(), faces.end(), face) != faces.end())
            return false;
        faces.push_back(std::move(face));
    }
    return changed_part.has_value();
}
} // namespace

int main()
{
    if (!CheckCoverageControls())
    {
        std::cout << "ERROR material coverage controls failed\n";
        return 1;
    }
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

    MaterialCoverage coverage{};
    std::uint64_t previews = 0U;
    std::uint64_t bound_previews = 0U;
    bool verified_modular_variants = false;
    for (const content::AvailableLevelInfo& info : *levels)
    {
        ++levels_checked;
        const auto items = service->LoadWeaponPreviewMeshes(info.level_code, 3U);
        if (!items || items->size() != 3U)
            ++errors;
        if (items)
        {
            for (const auto& item : *items)
            {
                ++previews;
                if (!item.standalone_exact_rig)
                    ++errors;
                if (item.texture && item.texture->width > 0U && item.texture->height > 0U &&
                    item.texture->rgba8_pixels.size() ==
                        4ULL * item.texture->width * item.texture->height &&
                    !item.uvs.empty() && item.uvs.size() == item.model.mesh.positions.size())
                    ++bound_previews;
                else
                    ++errors;
            }
        }
        const auto bundle = service->LoadSkinnedActorBundle(info.level_code);
        if (!bundle || !ValidateActorBundle(*bundle) || !MeasureMaterialCoverage(*bundle, coverage))
        {
            ++errors;
            continue;
        }

        if (!verified_modular_variants)
        {
            verified_modular_variants = true;
            // The shared automatic selection pool is common to the levels.
            for (std::uint32_t body = 0U; body < content::kMaxAgentBodyVariants; ++body)
            {
                const auto selection = service->LoadSkinnedActorBundle(
                    info.level_code, {}, content::PackAgentVariant(body, 0U));
                if (!selection || !ValidateActorBundle(*selection) || !HasContinuousFigure(*selection))
                    ++errors;
            }
            if (!CheckCreationFaces(*service, info.level_code, 0U) ||
                !CheckCreationFaces(*service, info.level_code, 1U))
                ++errors;

            // Continue checking actual geometry swaps in the shared catalog.
            const auto first = service->LoadSkinnedActorBundle(
                info.level_code, {}, content::PackAgentVariant(2U, 1U));
            const auto second = service->LoadSkinnedActorBundle(
                info.level_code, {}, content::PackAgentVariant(3U, 2U));
            if (!first || !second || !ValidateActorBundle(*first, true) ||
                !ValidateActorBundle(*second, true) ||
                !HasDistinctMeshGeometry(*bundle, *first) ||
                !HasDistinctMeshGeometry(*bundle, *second) ||
                !HasDistinctMeshGeometry(*first, *second))
                ++errors;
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
              << " bound_parts=" << Shown(coverage.bound)
              << " uv_area_parts=" << Shown(coverage.with_uv_area)
              << " subtexel_parts=" << Shown(coverage.subtexel)
              << " previews=" << Shown(previews)
              << " bound_previews=" << Shown(bound_previews)
              << " errors=" << errors << "\n";

    if (levels_checked == 0U || loaded_count != levels_checked || total_parts == 0U ||
        total_verts == 0U || total_tris == 0U || total_clips == 0U)
    {
        std::cout << "ERROR non-vacuity check failed for actor_bundle_disc_tests\n";
        return 1;
    }

    return errors == 0U ? 0 : 1;
}
