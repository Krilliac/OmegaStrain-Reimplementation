#include "omega/runtime/cooked_sandbox_loader.h"

#include "omega/asset/cooked_asset_container.h"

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
} // namespace

std::expected<CookedSandboxScene, std::string> LoadCookedSandboxSceneFromFile(
    const std::filesystem::path& path, const CookedSandboxLoadLimits& limits)
{
    const asset::CookedContainerLimits default_container_limits{};
    if (limits.maximum_package_bytes == 0U ||
        limits.maximum_package_bytes > default_container_limits.maximum_package_bytes ||
        limits.maximum_spatial_chunks == 0U ||
        limits.maximum_spatial_chunks > default_container_limits.maximum_chunks ||
        limits.maximum_audio_clips == 0U ||
        limits.maximum_audio_clips > default_container_limits.maximum_chunks)
    {
        return std::unexpected(
            std::string{"cooked sandbox load limits are invalid"});
    }

    try
    {
        asset::CookedContainerLimits container_limits = default_container_limits;
        container_limits.maximum_package_bytes = limits.maximum_package_bytes;
        container_limits.maximum_payload_bytes = limits.maximum_package_bytes;

        auto loaded = asset::ReadCookedPackageFile(path, container_limits);
        if (!loaded)
        {
            return std::unexpected(
                "cooked package [" +
                std::string(asset::CookedContainerErrorCodeName(loaded.error().code)) +
                "]: " + std::string(loaded.error().message));
        }

        CookedSandboxScene scene{};
        scene.total_package_chunks =
            static_cast<std::uint32_t>(loaded->chunks.size());

        bool has_renderable_spatial = false;
        for (asset::CookedAssetChunk& chunk : loaded->chunks)
        {
            if (auto* const spatial_mesh =
                    std::get_if<asset::SpatialMeshIR>(&chunk.payload))
            {
                if (scene.spatial_chunk_count >= limits.maximum_spatial_chunks)
                {
                    return std::unexpected(
                        std::string{"cooked sandbox spatial chunk budget exceeded"});
                }
                if (IsRenderableSpatialMesh(*spatial_mesh))
                    has_renderable_spatial = true;
                scene.spatial.terrain_cells.push_back(std::move(*spatial_mesh));
                ++scene.spatial_chunk_count;
            }
            else if (auto* const audio_clip =
                         std::get_if<asset::MonoPcm16IR>(&chunk.payload))
            {
                if (scene.audio_chunk_count < limits.maximum_audio_clips &&
                    audio_clip->sample_rate_hz >= 4000U &&
                    audio_clip->sample_rate_hz <= 192000U &&
                    !audio_clip->samples.empty())
                {
                    scene.audio_clips.push_back(std::move(*audio_clip));
                    ++scene.audio_chunk_count;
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
} // namespace omega::runtime
