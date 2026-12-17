#include "omega/runtime/cooked_sandbox_loader.h"

#include "omega/asset/cooked_asset_container.h"

#include <algorithm>
#include <cmath>
#include <new>
#include <string>
#include <utility>
#include <variant>

namespace omega::runtime
{
namespace
{
[[nodiscard]] bool IsRenderableSpatialMesh(const asset::SpatialMeshIR& mesh) noexcept
{
    if (mesh.vertices.empty() || mesh.triangles.empty())
        return false;
    for (const asset::Float3IR& v : mesh.vertices)
    {
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
            return false;
    }
    for (const asset::SpatialTriangleIR& tri : mesh.triangles)
    {
        for (const std::uint32_t idx : tri.vertex_indices)
        {
            if (idx >= mesh.vertices.size())
                return false;
        }
    }
    return true;
}

[[nodiscard]] bool IsValidLoadLimits(const CookedSandboxLoadLimits& limits) noexcept
{
    const asset::CookedContainerLimits default_container_limits{};
    return limits.maximum_package_bytes > 0U &&
           limits.maximum_package_bytes <= default_container_limits.maximum_package_bytes &&
           limits.maximum_spatial_chunks > 0U &&
           limits.maximum_spatial_chunks <= default_container_limits.maximum_chunks &&
           limits.maximum_audio_clips > 0U &&
           limits.maximum_audio_clips <= default_container_limits.maximum_chunks;
}
} // namespace

std::expected<CookedSandboxScene, std::string> LoadCookedSandboxSceneFromPackage(
    const asset::CookedAssetPackage& package, const CookedSandboxLoadLimits& limits)
{
    if (!IsValidLoadLimits(limits))
    {
        return std::unexpected(
            std::string{"cooked sandbox load limits are invalid"});
    }

    try
    {
        CookedSandboxScene scene{};
        scene.total_package_chunks =
            static_cast<std::uint32_t>(package.chunks.size());

        bool has_renderable_spatial = false;
        for (const asset::CookedAssetChunk& chunk : package.chunks)
        {
            if (const auto* const spatial_mesh =
                    std::get_if<asset::SpatialMeshIR>(&chunk.payload))
            {
                if (scene.spatial_chunk_count >= limits.maximum_spatial_chunks)
                {
                    return std::unexpected(
                        std::string{"cooked sandbox spatial chunk budget exceeded"});
                }
                if (IsRenderableSpatialMesh(*spatial_mesh))
                    has_renderable_spatial = true;
                scene.spatial.terrain_cells.push_back(*spatial_mesh);
                ++scene.spatial_chunk_count;
            }
            else if (const auto* const audio_clip =
                         std::get_if<asset::MonoPcm16IR>(&chunk.payload))
            {
                if (scene.audio_chunk_count < limits.maximum_audio_clips &&
                    audio_clip->sample_rate_hz >= 4000U &&
                    audio_clip->sample_rate_hz <= 192000U &&
                    !audio_clip->samples.empty())
                {
                    scene.audio_clips.push_back(*audio_clip);
                    ++scene.audio_chunk_count;
                }
            }
            else if (const auto* const manifest =
                         std::get_if<asset::CookedSceneManifestIR>(&chunk.payload))
            {
                if (!scene.scene_manifest.has_value() || chunk.key == "scene/manifest")
                {
                    scene.scene_manifest = *manifest;
                }
            }
        }

        if (!has_renderable_spatial)
        {
            return std::unexpected(
                std::string{"cooked sandbox package contains no renderable spatial mesh"});
        }
        return scene;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            std::string{"cooked sandbox scene allocation failed"});
    }
}

std::expected<StagedCookedSandboxLoad, std::string>
LoadCookedSandboxSceneAndStagePackageFromFile(
    const std::filesystem::path& path,
    const asset::CookedContainerLimits& container_limits,
    const CookedSandboxLoadLimits& limits)
{
    if (!IsValidLoadLimits(limits))
    {
        return std::unexpected(
            std::string{"cooked sandbox load limits are invalid"});
    }

    try
    {
        asset::CookedContainerLimits effective_limits = container_limits;
        effective_limits.maximum_package_bytes = std::min(
            effective_limits.maximum_package_bytes, limits.maximum_package_bytes);
        effective_limits.maximum_payload_bytes = std::min(
            effective_limits.maximum_payload_bytes,
            effective_limits.maximum_package_bytes);

        auto loaded = asset::ReadCookedPackageFile(path, effective_limits);
        if (!loaded)
        {
            return std::unexpected(
                "cooked package [" +
                std::string(asset::CookedContainerErrorCodeName(loaded.error().code)) +
                "]: " + std::string(loaded.error().message));
        }

        auto scene = LoadCookedSandboxSceneFromPackage(*loaded, limits);
        if (!scene)
            return std::unexpected(std::move(scene.error()));

        return StagedCookedSandboxLoad{
            .scene = std::move(*scene),
            .package = std::move(*loaded),
        };
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            std::string{"cooked sandbox scene allocation failed"});
    }
}

std::expected<CookedSandboxScene, std::string> LoadCookedSandboxSceneFromFile(
    const std::filesystem::path& path, const CookedSandboxLoadLimits& limits)
{
    auto staged = LoadCookedSandboxSceneAndStagePackageFromFile(
        path, asset::CookedContainerLimits{}, limits);
    if (!staged)
        return std::unexpected(std::move(staged.error()));
    staged->scene.staged_package.emplace(std::move(staged->package));
    return std::move(staged->scene);
}
} // namespace omega::runtime
