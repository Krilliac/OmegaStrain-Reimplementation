#include "omega/content/level_render_bridge.h"

#include "omega/vfs/virtual_file_system.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace omega::content
{
namespace
{
[[nodiscard]] bool IsFiniteFloat3(const asset::Float3IR& value) noexcept
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

[[nodiscard]] bool IsFiniteUv(const std::array<float, 2>& uv) noexcept
{
    return std::isfinite(uv[0]) && std::isfinite(uv[1]);
}

[[nodiscard]] bool CheckedAddU64(const std::uint64_t left,
                                 const std::uint64_t right,
                                 std::uint64_t& result) noexcept
{
    if (right > std::numeric_limits<std::uint64_t>::max() - left)
        return false;
    result = left + right;
    return true;
}

[[nodiscard]] bool CheckedMulU64(const std::uint64_t left,
                                 const std::uint64_t right,
                                 std::uint64_t& result) noexcept
{
    if (left != 0U && right > std::numeric_limits<std::uint64_t>::max() / left)
        return false;
    result = left * right;
    return true;
}

[[nodiscard]] std::string StripOneTerminalExtension(const std::string_view normalized)
{
    const std::size_t slash = normalized.rfind('/');
    const std::size_t leaf_start = slash == std::string_view::npos ? 0U : slash + 1U;
    const std::string_view leaf = normalized.substr(leaf_start);
    const std::size_t dot = leaf.rfind('.');
    if (dot == std::string_view::npos || dot == 0U || dot + 1U == leaf.size())
        return std::string(normalized);
    return std::string(normalized.substr(0U, leaf_start + dot));
}

[[nodiscard]] constexpr bool IsValidRgbOrder(const DiagnosticRgbOrder value) noexcept
{
    switch (value)
    {
    case DiagnosticRgbOrder::Rgb:
    case DiagnosticRgbOrder::Bgr:
        return true;
    case DiagnosticRgbOrder::Unassigned:
        return false;
    }
    return false;
}

[[nodiscard]] constexpr bool IsValidChannelOrder(const DiagnosticChannelOrder value) noexcept
{
    switch (value)
    {
    case DiagnosticChannelOrder::Rgba:
    case DiagnosticChannelOrder::Bgra:
        return true;
    case DiagnosticChannelOrder::Unassigned:
        return false;
    }
    return false;
}

[[nodiscard]] constexpr bool IsValidAlphaScale(const DiagnosticAlphaScale value) noexcept
{
    switch (value)
    {
    case DiagnosticAlphaScale::Verbatim8Bit:
    case DiagnosticAlphaScale::Ps2GsDoubleClamped:
    case DiagnosticAlphaScale::Opaque255:
        return true;
    case DiagnosticAlphaScale::Unassigned:
        return false;
    }
    return false;
}

[[nodiscard]] constexpr bool IsValidPaletteOrder(const DiagnosticPaletteOrder value) noexcept
{
    switch (value)
    {
    case DiagnosticPaletteOrder::Linear:
    case DiagnosticPaletteOrder::Ps2Csm1BlockSwap:
        return true;
    case DiagnosticPaletteOrder::Unassigned:
        return false;
    }
    return false;
}

[[nodiscard]] constexpr bool IsValidNibbleOrder(const DiagnosticNibbleOrder value) noexcept
{
    switch (value)
    {
    case DiagnosticNibbleOrder::LowNibbleFirst:
    case DiagnosticNibbleOrder::HighNibbleFirst:
        return true;
    case DiagnosticNibbleOrder::Unassigned:
        return false;
    }
    return false;
}

[[nodiscard]] constexpr bool IsValidLookupPolicy(
    const LevelTextureNameCandidatePolicy value) noexcept
{
    switch (value)
    {
    case LevelTextureNameCandidatePolicy::NormalizedExactTerminalMember:
    case LevelTextureNameCandidatePolicy::NormalizedExactThenOneTerminalExtensionElision:
        return true;
    }
    return false;
}

[[nodiscard]] std::expected<std::optional<std::size_t>, LevelRenderBridgeError>
ResolveTextureStoreIndex(const LevelTextureStore& store,
                         const std::string_view candidate_name,
                         const LevelTextureNameCandidatePolicy policy)
{
    if (!IsValidLookupPolicy(policy))
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::InvalidPolicy,
            .message = "unsupported texture store lookup policy",
        });
    }
    if (candidate_name.empty())
        return std::optional<std::size_t>{std::nullopt};

    // Delegate uniqueness/ambiguity enforcement to LevelTextureStore first.
    const auto handle = store.FindHandleByNameCandidate(candidate_name, policy);
    if (!handle.has_value())
    {
        if (handle.error().code == LevelTextureStoreErrorCode::InvalidConfiguration)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::InvalidPolicy,
                .message = "texture store rejected lookup policy configuration",
            });
        }
        return std::optional<std::size_t>{std::nullopt};
    }

    const auto normalized_query = vfs::NormalizeGamePath(candidate_name);
    if (!normalized_query.has_value())
        return std::optional<std::size_t>{std::nullopt};

    const std::size_t count = store.size();
    for (std::size_t index = 0U; index < count; ++index)
    {
        const auto member_name = store.TerminalMemberNameAt(index);
        if (member_name.has_value() && *member_name == *normalized_query)
            return std::optional<std::size_t>{index};
    }

    if (policy == LevelTextureNameCandidatePolicy::NormalizedExactThenOneTerminalExtensionElision)
    {
        const std::string query_stem = StripOneTerminalExtension(*normalized_query);
        for (std::size_t index = 0U; index < count; ++index)
        {
            const auto member_name = store.TerminalMemberNameAt(index);
            if (member_name.has_value() && StripOneTerminalExtension(*member_name) == query_stem)
                return std::optional<std::size_t>{index};
        }
    }

    return std::optional<std::size_t>{std::nullopt};
}

[[nodiscard]] std::uint8_t ScaleDiagnosticAlpha(const std::uint8_t raw_alpha,
                                                const DiagnosticAlphaScale policy) noexcept
{
    switch (policy)
    {
    case DiagnosticAlphaScale::Verbatim8Bit:
        return raw_alpha;
    case DiagnosticAlphaScale::Ps2GsDoubleClamped: {
        const unsigned doubled = static_cast<unsigned>(raw_alpha) * 2U;
        return doubled >= 255U ? static_cast<std::uint8_t>(255U)
                               : static_cast<std::uint8_t>(doubled);
    }
    case DiagnosticAlphaScale::Opaque255:
        return 255U;
    case DiagnosticAlphaScale::Unassigned:
        return 0U;
    }
    return 0U;
}

[[nodiscard]] std::size_t RemapPaletteIndex8(const std::uint8_t index,
                                             const DiagnosticPaletteOrder order) noexcept
{
    if (order == DiagnosticPaletteOrder::Ps2Csm1BlockSwap)
    {
        // PS2 CSM1 256-entry CLUT swaps blocks 1 and 2 inside every 32-entry group.
        const unsigned u = static_cast<unsigned>(index);
        return static_cast<std::size_t>((u & 0xE7U) | ((u & 0x08U) << 1U) | ((u & 0x10U) >> 1U));
    }
    return static_cast<std::size_t>(index);
}

void WritePaletteTexelRgba8(const std::array<std::byte, 4>& entry,
                            const DiagnosticChannelOrder channel_order,
                            const DiagnosticAlphaScale alpha_scale,
                            std::uint8_t* const out_pixel) noexcept
{
    const auto c0 = std::to_integer<std::uint8_t>(entry[0]);
    const auto c1 = std::to_integer<std::uint8_t>(entry[1]);
    const auto c2 = std::to_integer<std::uint8_t>(entry[2]);
    const auto c3 = std::to_integer<std::uint8_t>(entry[3]);

    if (channel_order == DiagnosticChannelOrder::Bgra)
    {
        out_pixel[0] = c2;
        out_pixel[1] = c1;
        out_pixel[2] = c0;
    }
    else
    {
        out_pixel[0] = c0;
        out_pixel[1] = c1;
        out_pixel[2] = c2;
    }
    out_pixel[3] = ScaleDiagnosticAlpha(c3, alpha_scale);
}
} // namespace

std::expected<void, LevelRenderBridgeError> ValidateLevelRenderBridgeLimits(
    const LevelRenderBridgeLimits& limits) noexcept
{
    if (limits.max_meshes == 0U || limits.max_meshes > kLevelRenderBridgeHardLimits.max_meshes)
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::InvalidConfiguration,
            .message = "max_meshes is outside hard limits",
        });
    }
    if (limits.max_vertices == 0U ||
        limits.max_vertices > kLevelRenderBridgeHardLimits.max_vertices)
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::InvalidConfiguration,
            .message = "max_vertices is outside hard limits",
        });
    }
    if (limits.max_indices == 0U || limits.max_indices > kLevelRenderBridgeHardLimits.max_indices)
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::InvalidConfiguration,
            .message = "max_indices is outside hard limits",
        });
    }
    if (limits.max_texture_pixels == 0U ||
        limits.max_texture_pixels > kLevelRenderBridgeHardLimits.max_texture_pixels)
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::InvalidConfiguration,
            .message = "max_texture_pixels is outside hard limits",
        });
    }
    if (limits.max_output_bytes == 0U ||
        limits.max_output_bytes > kLevelRenderBridgeHardLimits.max_output_bytes)
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::InvalidConfiguration,
            .message = "max_output_bytes is outside hard limits",
        });
    }
    return {};
}

std::expected<std::vector<OwnedTexturedMeshGeometry>, LevelRenderBridgeError>
BuildLevelRenderMeshes(
    const retail::VumVisualGeometryIR& visual_geometry,
    const asset::MaterialCatalogIR* const optional_material_catalog,
    const LevelTextureStore* const optional_texture_store,
    const std::optional<LevelTextureNameCandidatePolicy> lookup_policy,
    const LevelRenderBridgeLimits limits)
{
    const auto valid_limits = ValidateLevelRenderBridgeLimits(limits);
    if (!valid_limits.has_value())
        return std::unexpected(valid_limits.error());

    if (optional_texture_store != nullptr &&
        (!lookup_policy.has_value() || !IsValidLookupPolicy(*lookup_policy)))
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::InvalidPolicy,
            .message = "texture store lookup requires a valid explicit LevelTextureNameCandidatePolicy",
        });
    }

    if (visual_geometry.meshes.size() > limits.max_meshes)
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::LimitExceeded,
            .message = "mesh count exceeds bridge limit",
        });
    }

    // Preflight all counts, coordinates, indices, and byte budgets before
    // constructing any output vector (zero partial publication on failure).
    std::uint64_t total_vertices = 0U;
    std::uint64_t total_indices = 0U;
    std::uint64_t total_output_bytes = 0U;

    for (std::size_t mesh_index = 0U; mesh_index < visual_geometry.meshes.size(); ++mesh_index)
    {
        const retail::VumVisualMeshIR& src = visual_geometry.meshes[mesh_index];
        if (src.positions.empty() || src.triangle_indices.empty())
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::InvalidGeometry,
                .message = "mesh must contain at least one vertex and one triangle",
            });
        }
        if (src.positions.size() != src.uvs.size())
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::InvalidGeometry,
                .message = "mesh positions and UVs count mismatch",
            });
        }
        if ((src.triangle_indices.size() % 3U) != 0U)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::InvalidGeometry,
                .message = "mesh triangle index count must be a multiple of three",
            });
        }

        const auto v_count = static_cast<std::uint64_t>(src.positions.size());
        const auto i_count = static_cast<std::uint64_t>(src.triangle_indices.size());
        if (!CheckedAddU64(total_vertices, v_count, total_vertices) ||
            total_vertices > limits.max_vertices)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "vertex count exceeds bridge limit",
            });
        }
        if (!CheckedAddU64(total_indices, i_count, total_indices) ||
            total_indices > limits.max_indices)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "index count exceeds bridge limit",
            });
        }

        std::uint64_t pos_bytes = 0U;
        std::uint64_t uv_bytes = 0U;
        std::uint64_t idx_bytes = 0U;
        if (!CheckedMulU64(v_count, sizeof(asset::Float3IR), pos_bytes) ||
            !CheckedMulU64(v_count, sizeof(std::array<float, 2>), uv_bytes) ||
            !CheckedMulU64(i_count, sizeof(std::uint32_t), idx_bytes))
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "mesh byte calculation overflow",
            });
        }

        std::uint64_t mesh_bytes = sizeof(OwnedTexturedMeshGeometry);
        if (!CheckedAddU64(mesh_bytes, pos_bytes, mesh_bytes) ||
            !CheckedAddU64(mesh_bytes, uv_bytes, mesh_bytes) ||
            !CheckedAddU64(mesh_bytes, idx_bytes, mesh_bytes))
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "mesh byte accounting overflow",
            });
        }
        if (optional_material_catalog != nullptr &&
            mesh_index < optional_material_catalog->names.size())
        {
            if (!CheckedAddU64(mesh_bytes,
                               static_cast<std::uint64_t>(
                                   optional_material_catalog->names[mesh_index].size()),
                               mesh_bytes))
            {
                return std::unexpected(LevelRenderBridgeError{
                    .code = LevelRenderBridgeErrorCode::LimitExceeded,
                    .message = "mesh material name byte overflow",
                });
            }
        }
        if (!CheckedAddU64(total_output_bytes, mesh_bytes, total_output_bytes) ||
            total_output_bytes > limits.max_output_bytes)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "mesh output bytes exceed bridge limit",
            });
        }

        for (const asset::Float3IR& position : src.positions)
        {
            if (!IsFiniteFloat3(position))
            {
                return std::unexpected(LevelRenderBridgeError{
                    .code = LevelRenderBridgeErrorCode::NonFiniteCoordinate,
                    .message = "mesh contains non-finite vertex position",
                });
            }
        }
        for (const std::array<float, 2>& uv : src.uvs)
        {
            if (!IsFiniteUv(uv))
            {
                return std::unexpected(LevelRenderBridgeError{
                    .code = LevelRenderBridgeErrorCode::NonFiniteCoordinate,
                    .message = "mesh contains non-finite texture coordinate",
                });
            }
        }
        for (const std::uint32_t index : src.triangle_indices)
        {
            if (static_cast<std::size_t>(index) >= src.positions.size())
            {
                return std::unexpected(LevelRenderBridgeError{
                    .code = LevelRenderBridgeErrorCode::IndexOutOfRange,
                    .message = "mesh triangle index exceeds vertex count",
                });
            }
        }
    }

    try
    {
        std::vector<OwnedTexturedMeshGeometry> result;
        result.reserve(visual_geometry.meshes.size());

        for (std::size_t mesh_index = 0U; mesh_index < visual_geometry.meshes.size(); ++mesh_index)
        {
            const retail::VumVisualMeshIR& src = visual_geometry.meshes[mesh_index];
            OwnedTexturedMeshGeometry mesh;
            mesh.positions = src.positions;
            mesh.uvs = src.uvs;
            mesh.indices = src.triangle_indices;

            asset::Float3IR bmin = src.positions.front();
            asset::Float3IR bmax = src.positions.front();
            for (const asset::Float3IR& pt : src.positions)
            {
                bmin.x = std::min(bmin.x, pt.x);
                bmin.y = std::min(bmin.y, pt.y);
                bmin.z = std::min(bmin.z, pt.z);
                bmax.x = std::max(bmax.x, pt.x);
                bmax.y = std::max(bmax.y, pt.y);
                bmax.z = std::max(bmax.z, pt.z);
            }
            mesh.bounds_min = bmin;
            mesh.bounds_max = bmax;

            if (optional_material_catalog != nullptr &&
                mesh_index < optional_material_catalog->names.size())
            {
                mesh.material_name = optional_material_catalog->names[mesh_index];
                if (optional_texture_store != nullptr && lookup_policy.has_value())
                {
                    const auto resolved = ResolveTextureStoreIndex(
                        *optional_texture_store, mesh.material_name, *lookup_policy);
                    if (!resolved.has_value())
                        return std::unexpected(resolved.error());
                    mesh.texture_index = *resolved;
                }
            }

            result.push_back(std::move(mesh));
        }

        return result;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::LimitExceeded,
            .message = "allocation failed while constructing owned level render meshes",
        });
    }
}

std::expected<LevelVisualPreviewBatch, LevelRenderBridgeError> BuildLevelVisualPreviewBatch(
    const std::span<const retail::VumVisualGeometryIR> cell_geometries,
    const std::span<const asset::MaterialCatalogIR> cell_material_catalogs,
    const LevelTextureStore* const optional_texture_store,
    const std::optional<LevelTextureNameCandidatePolicy> lookup_policy,
    const LevelRenderBridgeLimits& limits)
{
    const auto valid_limits = ValidateLevelRenderBridgeLimits(limits);
    if (!valid_limits.has_value())
        return std::unexpected(valid_limits.error());

    if (!cell_material_catalogs.empty() &&
        cell_material_catalogs.size() != cell_geometries.size())
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::InvalidConfiguration,
            .message = "cell_material_catalogs must be empty or match cell_geometries count",
        });
    }

    if (optional_texture_store != nullptr &&
        (!lookup_policy.has_value() || !IsValidLookupPolicy(*lookup_policy)))
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::InvalidPolicy,
            .message = "texture store lookup requires a valid explicit LevelTextureNameCandidatePolicy",
        });
    }

    // Cumulative preflight across all cells before allocating output (zero partial publication).
    std::uint64_t total_meshes = 0U;
    std::uint64_t total_vertices = 0U;
    std::uint64_t total_indices = 0U;
    std::uint64_t total_output_bytes = 0U;
    std::uint64_t skipped_empty = 0U;

    for (std::size_t cell_idx = 0U; cell_idx < cell_geometries.size(); ++cell_idx)
    {
        const retail::VumVisualGeometryIR& cell = cell_geometries[cell_idx];
        if (cell.meshes.empty())
        {
            ++skipped_empty;
            continue;
        }
        const asset::MaterialCatalogIR* const catalog =
            cell_material_catalogs.empty() ? nullptr : &cell_material_catalogs[cell_idx];

        if (!CheckedAddU64(
                total_meshes, static_cast<std::uint64_t>(cell.meshes.size()), total_meshes) ||
            total_meshes > limits.max_meshes)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "cumulative mesh count exceeds bridge limit",
            });
        }

        for (std::size_t mesh_index = 0U; mesh_index < cell.meshes.size(); ++mesh_index)
        {
            const retail::VumVisualMeshIR& src = cell.meshes[mesh_index];
            if (src.positions.empty() || src.triangle_indices.empty())
            {
                return std::unexpected(LevelRenderBridgeError{
                    .code = LevelRenderBridgeErrorCode::InvalidGeometry,
                    .message = "mesh must contain at least one vertex and one triangle",
                });
            }
            if (src.positions.size() != src.uvs.size())
            {
                return std::unexpected(LevelRenderBridgeError{
                    .code = LevelRenderBridgeErrorCode::InvalidGeometry,
                    .message = "mesh positions and UVs count mismatch",
                });
            }
            if ((src.triangle_indices.size() % 3U) != 0U)
            {
                return std::unexpected(LevelRenderBridgeError{
                    .code = LevelRenderBridgeErrorCode::InvalidGeometry,
                    .message = "mesh triangle index count must be a multiple of three",
                });
            }

            const auto v_count = static_cast<std::uint64_t>(src.positions.size());
            const auto i_count = static_cast<std::uint64_t>(src.triangle_indices.size());
            if (!CheckedAddU64(total_vertices, v_count, total_vertices) ||
                total_vertices > limits.max_vertices)
            {
                return std::unexpected(LevelRenderBridgeError{
                    .code = LevelRenderBridgeErrorCode::LimitExceeded,
                    .message = "cumulative vertex count exceeds bridge limit",
                });
            }
            if (!CheckedAddU64(total_indices, i_count, total_indices) ||
                total_indices > limits.max_indices)
            {
                return std::unexpected(LevelRenderBridgeError{
                    .code = LevelRenderBridgeErrorCode::LimitExceeded,
                    .message = "cumulative index count exceeds bridge limit",
                });
            }

            std::uint64_t pos_bytes = 0U;
            std::uint64_t uv_bytes = 0U;
            std::uint64_t idx_bytes = 0U;
            std::uint64_t mesh_bytes = sizeof(OwnedTexturedMeshGeometry);
            if (!CheckedMulU64(v_count, sizeof(asset::Float3IR), pos_bytes) ||
                !CheckedMulU64(v_count, sizeof(std::array<float, 2>), uv_bytes) ||
                !CheckedMulU64(i_count, sizeof(std::uint32_t), idx_bytes) ||
                !CheckedAddU64(mesh_bytes, pos_bytes, mesh_bytes) ||
                !CheckedAddU64(mesh_bytes, uv_bytes, mesh_bytes) ||
                !CheckedAddU64(mesh_bytes, idx_bytes, mesh_bytes))
            {
                return std::unexpected(LevelRenderBridgeError{
                    .code = LevelRenderBridgeErrorCode::LimitExceeded,
                    .message = "cumulative mesh byte calculation overflow",
                });
            }
            if (catalog != nullptr && mesh_index < catalog->names.size())
            {
                if (!CheckedAddU64(mesh_bytes,
                        static_cast<std::uint64_t>(catalog->names[mesh_index].size()), mesh_bytes))
                {
                    return std::unexpected(LevelRenderBridgeError{
                        .code = LevelRenderBridgeErrorCode::LimitExceeded,
                        .message = "cumulative material name byte overflow",
                    });
                }
            }
            if (!CheckedAddU64(total_output_bytes, mesh_bytes, total_output_bytes) ||
                total_output_bytes > limits.max_output_bytes)
            {
                return std::unexpected(LevelRenderBridgeError{
                    .code = LevelRenderBridgeErrorCode::LimitExceeded,
                    .message = "cumulative output bytes exceed bridge limit",
                });
            }

            for (const asset::Float3IR& pt : src.positions)
            {
                if (!IsFiniteFloat3(pt))
                {
                    return std::unexpected(LevelRenderBridgeError{
                        .code = LevelRenderBridgeErrorCode::NonFiniteCoordinate,
                        .message = "mesh contains non-finite vertex position",
                    });
                }
            }
            for (const std::array<float, 2>& uv : src.uvs)
            {
                if (!IsFiniteUv(uv))
                {
                    return std::unexpected(LevelRenderBridgeError{
                        .code = LevelRenderBridgeErrorCode::NonFiniteCoordinate,
                        .message = "mesh contains non-finite texture coordinate",
                    });
                }
            }
            for (const std::uint32_t idx : src.triangle_indices)
            {
                if (static_cast<std::size_t>(idx) >= src.positions.size())
                {
                    return std::unexpected(LevelRenderBridgeError{
                        .code = LevelRenderBridgeErrorCode::IndexOutOfRange,
                        .message = "mesh triangle index exceeds vertex count",
                    });
                }
            }
        }
    }

    try
    {
        LevelVisualPreviewBatch batch;
        batch.meshes.reserve(static_cast<std::size_t>(total_meshes));
        batch.accounting.cells_processed = static_cast<std::uint64_t>(cell_geometries.size());
        batch.accounting.skipped_empty_cells = skipped_empty;

        for (std::size_t cell_idx = 0U; cell_idx < cell_geometries.size(); ++cell_idx)
        {
            const retail::VumVisualGeometryIR& cell = cell_geometries[cell_idx];
            if (cell.meshes.empty())
                continue;
            const asset::MaterialCatalogIR* const catalog =
                cell_material_catalogs.empty() ? nullptr : &cell_material_catalogs[cell_idx];

            for (std::size_t mesh_index = 0U; mesh_index < cell.meshes.size(); ++mesh_index)
            {
                const retail::VumVisualMeshIR& src = cell.meshes[mesh_index];
                OwnedTexturedMeshGeometry mesh;
                mesh.positions = src.positions;
                mesh.uvs = src.uvs;
                mesh.indices = src.triangle_indices;

                asset::Float3IR bmin = src.positions.front();
                asset::Float3IR bmax = src.positions.front();
                for (const asset::Float3IR& pt : src.positions)
                {
                    bmin.x = std::min(bmin.x, pt.x);
                    bmin.y = std::min(bmin.y, pt.y);
                    bmin.z = std::min(bmin.z, pt.z);
                    bmax.x = std::max(bmax.x, pt.x);
                    bmax.y = std::max(bmax.y, pt.y);
                    bmax.z = std::max(bmax.z, pt.z);
                }
                mesh.bounds_min = bmin;
                mesh.bounds_max = bmax;

                if (catalog != nullptr && mesh_index < catalog->names.size())
                {
                    mesh.material_name = catalog->names[mesh_index];
                    if (optional_texture_store != nullptr && lookup_policy.has_value())
                    {
                        const auto resolved = ResolveTextureStoreIndex(
                            *optional_texture_store, mesh.material_name, *lookup_policy);
                        if (!resolved.has_value())
                            return std::unexpected(resolved.error());
                        mesh.texture_index = *resolved;
                    }
                }

                if (mesh.texture_index.has_value())
                    ++batch.accounting.matched_texture_meshes;
                else
                    ++batch.accounting.untextured_meshes;
                ++batch.accounting.meshes_emitted;
                batch.meshes.push_back(std::move(mesh));
            }
        }
        return batch;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::LimitExceeded,
            .message = "allocation failed while constructing level visual preview batch",
        });
    }
}

std::expected<OwnedRgba8Texture, LevelRenderBridgeError> ExpandTextureStorageToRgba8(
    const asset::TextureStorageIR& storage,
    const DiagnosticProjectionPolicy& policy,
    const LevelRenderBridgeLimits limits)
{
    const auto valid_limits = ValidateLevelRenderBridgeLimits(limits);
    if (!valid_limits.has_value())
        return std::unexpected(valid_limits.error());

    if (policy.block_index >= storage.blocks.size())
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::MalformedStorage,
            .message = "requested texture block index is out of range",
        });
    }
    const asset::TextureStorageBlockIR& block = storage.blocks[policy.block_index];
    if (policy.plane_index >= block.planes.size())
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::MalformedStorage,
            .message = "requested texture plane index is out of range",
        });
    }
    const asset::TextureStoragePlaneIR& plane = block.planes[policy.plane_index];
    if (plane.width == 0U || plane.height == 0U)
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::MalformedStorage,
            .message = "texture plane dimensions must be non-zero",
        });
    }

    std::uint64_t pixel_count = 0U;
    if (!CheckedMulU64(plane.width, plane.height, pixel_count) ||
        pixel_count > limits.max_texture_pixels)
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::LimitExceeded,
            .message = "texture pixel count exceeds bridge limit",
        });
    }

    std::uint64_t output_bytes = 0U;
    if (!CheckedMulU64(pixel_count, 4U, output_bytes) || output_bytes > limits.max_output_bytes ||
        output_bytes > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()))
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::LimitExceeded,
            .message = "RGBA8 output bytes exceed bridge limit",
        });
    }

    if (storage.sample_encoding == asset::TextureSampleEncoding::Packed24 &&
        plane.element_encoding == asset::TextureTransferElementEncoding::Packed24)
    {
        if (!IsValidRgbOrder(policy.packed24_rgb_order))
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::InvalidPolicy,
                .message = "Packed24 expansion requires a valid explicit packed24_rgb_order",
            });
        }
        std::uint64_t expected_source_bytes = 0U;
        if (!CheckedMulU64(pixel_count, 3U, expected_source_bytes) ||
            plane.bytes.size() != expected_source_bytes)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::MalformedStorage,
                .message = "Packed24 plane byte size does not match width * height * 3",
            });
        }

        try
        {
            OwnedRgba8Texture texture{
                .width = plane.width,
                .height = plane.height,
                .rgba8_pixels =
                    std::vector<std::uint8_t>(static_cast<std::size_t>(output_bytes)),
            };
            const bool is_bgr = policy.packed24_rgb_order == DiagnosticRgbOrder::Bgr;
            for (std::size_t pixel = 0U; pixel < static_cast<std::size_t>(pixel_count); ++pixel)
            {
                const std::size_t src_off = pixel * 3U;
                const std::size_t dst_off = pixel * 4U;
                const auto c0 = std::to_integer<std::uint8_t>(plane.bytes[src_off]);
                const auto c1 = std::to_integer<std::uint8_t>(plane.bytes[src_off + 1U]);
                const auto c2 = std::to_integer<std::uint8_t>(plane.bytes[src_off + 2U]);
                texture.rgba8_pixels[dst_off + 0U] = is_bgr ? c2 : c0;
                texture.rgba8_pixels[dst_off + 1U] = c1;
                texture.rgba8_pixels[dst_off + 2U] = is_bgr ? c0 : c2;
                texture.rgba8_pixels[dst_off + 3U] = 255U;
            }
            return texture;
        }
        catch (const std::bad_alloc&)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "allocation failed while expanding Packed24 texture",
            });
        }
    }

    if (storage.sample_encoding == asset::TextureSampleEncoding::Indexed8 &&
        plane.element_encoding == asset::TextureTransferElementEncoding::Packed8)
    {
        if (!IsValidChannelOrder(policy.indexed_channel_order) ||
            !IsValidAlphaScale(policy.indexed_alpha_scale) ||
            !IsValidPaletteOrder(policy.indexed8_palette_order))
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::InvalidPolicy,
                .message = "Indexed8 expansion requires valid explicit channel, alpha, and palette policies",
            });
        }
        if (!block.palette.has_value() || block.palette->entries.size() != 256U)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::MalformedStorage,
                .message = "Indexed8 block must carry an exact 256-entry CLUT",
            });
        }
        if (plane.bytes.size() != pixel_count)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::MalformedStorage,
                .message = "Packed8 plane byte size does not match width * height",
            });
        }

        try
        {
            OwnedRgba8Texture texture{
                .width = plane.width,
                .height = plane.height,
                .rgba8_pixels =
                    std::vector<std::uint8_t>(static_cast<std::size_t>(output_bytes)),
            };
            const auto& palette_entries = block.palette->entries;
            for (std::size_t pixel = 0U; pixel < static_cast<std::size_t>(pixel_count); ++pixel)
            {
                const auto raw_idx = std::to_integer<std::uint8_t>(plane.bytes[pixel]);
                const std::size_t palette_idx =
                    RemapPaletteIndex8(raw_idx, policy.indexed8_palette_order);
                WritePaletteTexelRgba8(palette_entries[palette_idx], policy.indexed_channel_order,
                                       policy.indexed_alpha_scale,
                                       &texture.rgba8_pixels[pixel * 4U]);
            }
            return texture;
        }
        catch (const std::bad_alloc&)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "allocation failed while expanding Indexed8 texture",
            });
        }
    }

    if (storage.sample_encoding == asset::TextureSampleEncoding::Indexed4 &&
        plane.element_encoding == asset::TextureTransferElementEncoding::Packed4)
    {
        if (!IsValidChannelOrder(policy.indexed_channel_order) ||
            !IsValidAlphaScale(policy.indexed_alpha_scale) ||
            !IsValidNibbleOrder(policy.indexed4_nibble_order))
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::InvalidPolicy,
                .message = "Indexed4 expansion requires valid explicit channel, alpha, and nibble policies",
            });
        }
        if (!block.palette.has_value() || block.palette->entries.size() != 16U)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::MalformedStorage,
                .message = "Indexed4 block must carry an exact 16-entry CLUT",
            });
        }
        if ((pixel_count % 2U) != 0U || plane.bytes.size() != (pixel_count / 2U))
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::MalformedStorage,
                .message = "Packed4 plane requires an even pixel count and exact width*height/2 bytes",
            });
        }

        try
        {
            OwnedRgba8Texture texture{
                .width = plane.width,
                .height = plane.height,
                .rgba8_pixels =
                    std::vector<std::uint8_t>(static_cast<std::size_t>(output_bytes)),
            };
            const auto& palette_entries = block.palette->entries;
            const bool high_first =
                policy.indexed4_nibble_order == DiagnosticNibbleOrder::HighNibbleFirst;
            const std::size_t packed_count = static_cast<std::size_t>(pixel_count / 2U);
            for (std::size_t byte_idx = 0U; byte_idx < packed_count; ++byte_idx)
            {
                const auto packed = std::to_integer<std::uint8_t>(plane.bytes[byte_idx]);
                const std::size_t idx_first = static_cast<std::size_t>(
                    high_first ? ((packed >> 4U) & 0x0FU) : (packed & 0x0FU));
                const std::size_t idx_second = static_cast<std::size_t>(
                    high_first ? (packed & 0x0FU) : ((packed >> 4U) & 0x0FU));
                WritePaletteTexelRgba8(palette_entries[idx_first], policy.indexed_channel_order,
                                       policy.indexed_alpha_scale,
                                       &texture.rgba8_pixels[(byte_idx * 2U) * 4U]);
                WritePaletteTexelRgba8(palette_entries[idx_second], policy.indexed_channel_order,
                                       policy.indexed_alpha_scale,
                                       &texture.rgba8_pixels[(byte_idx * 2U + 1U) * 4U]);
            }
            return texture;
        }
        catch (const std::bad_alloc&)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "allocation failed while expanding Indexed4 texture",
            });
        }
    }

    return std::unexpected(LevelRenderBridgeError{
        .code = LevelRenderBridgeErrorCode::UnsupportedEncoding,
        .message = "texture sample/transfer encoding pair is unsupported by diagnostic projection",
    });
}
} // namespace omega::content
