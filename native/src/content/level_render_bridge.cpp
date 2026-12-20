#include "omega/content/level_render_bridge.h"

#include "omega/retail/frontend_tdx_decoder.h"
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
#include <unordered_map>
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

[[nodiscard]] std::string_view StripOneTerminalExtension(
    const std::string_view normalized) noexcept
{
    const std::size_t slash = normalized.rfind('/');
    const std::size_t leaf_start = slash == std::string_view::npos ? 0U : slash + 1U;
    const std::string_view leaf = normalized.substr(leaf_start);
    const std::size_t dot = leaf.rfind('.');
    if (dot == std::string_view::npos || dot == 0U || dot + 1U == leaf.size())
        return normalized;
    return normalized.substr(0U, leaf_start + dot);
}

[[nodiscard]] std::string_view ResolveCatalogCandidateName(
    const asset::MaterialCatalogIR* const catalog,
    const retail::VumVisualMeshIR& src,
    const std::size_t mesh_index) noexcept
{
    if (catalog == nullptr)
        return {};
    if (src.material_index.has_value())
    {
        if (*src.material_index < catalog->materials.size())
        {
            const asset::MaterialCatalogEntryIR& mat = catalog->materials[*src.material_index];
            if (mat.name_count > 0U && mat.name_indices[0] < catalog->names.size())
                return catalog->names[mat.name_indices[0]];
        }
        return {};
    }
    if (mesh_index < catalog->names.size())
        return catalog->names[mesh_index];
    return {};
}

[[nodiscard]] std::string_view ResolveCatalogReflectionCandidateName(
    const asset::MaterialCatalogIR* const catalog,
    const retail::VumVisualMeshIR& src) noexcept
{
    if (catalog == nullptr || !src.has_additive_reflection_pass ||
        !src.material_index.has_value())
    {
        return {};
    }
    if (*src.material_index < catalog->materials.size())
    {
        const asset::MaterialCatalogEntryIR& mat = catalog->materials[*src.material_index];
        if (mat.name_count == 2U && mat.name_indices[1] < catalog->names.size())
            return catalog->names[mat.name_indices[1]];
    }
    return {};
}

struct MicroDetailCandidateNames final
{
    std::string_view add_name{};
    std::string_view sub_name{};
};

[[nodiscard]] MicroDetailCandidateNames ResolveCatalogMicroDetailCandidateNames(
    const asset::MaterialCatalogIR* const catalog,
    const retail::VumVisualMeshIR& src) noexcept
{
    if (catalog == nullptr || !src.has_micro_detail_pass ||
        !src.material_index.has_value())
    {
        return {};
    }
    if (*src.material_index < catalog->materials.size())
    {
        const asset::MaterialCatalogEntryIR& mat = catalog->materials[*src.material_index];
        if (mat.name_count == 3U)
        {
            MicroDetailCandidateNames out{};
            if (mat.name_indices[1] < catalog->names.size())
                out.add_name = catalog->names[mat.name_indices[1]];
            if (mat.name_indices[2] < catalog->names.size())
                out.sub_name = catalog->names[mat.name_indices[2]];
            return out;
        }
    }
    return {};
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

// Per-call lookup helper for LevelTextureStore index resolution. Keeps
// LevelTextureStore::FindHandleByNameCandidate as the sole authority for
// uniqueness, ambiguity, normalization limits, and policy errors while caching
// resolved candidate names and indexing store terminal names once per bridge call.
class TextureStoreLookupIndex final
{
public:
    TextureStoreLookupIndex(const LevelTextureStore& store,
                            const LevelTextureNameCandidatePolicy policy)
        : store_(store), policy_(policy)
    {
        const std::size_t count = store_.size();
        exact_index_.reserve(count);
        const bool build_elided =
            policy_ ==
            LevelTextureNameCandidatePolicy::NormalizedExactThenOneTerminalExtensionElision;
        if (build_elided)
            elided_index_.reserve(count);

        for (std::size_t index = 0U; index < count; ++index)
        {
            const auto member_name = store_.TerminalMemberNameAt(index);
            if (!member_name.has_value())
                continue;
            // Store terminal member views stay valid for the lifetime of this synchronous call.
            exact_index_.emplace(*member_name, index);
            if (build_elided)
                elided_index_.emplace(StripOneTerminalExtension(*member_name), index);
        }
    }

    [[nodiscard]] std::expected<std::optional<std::size_t>, LevelRenderBridgeError> Resolve(
        const std::string& candidate_name)
    {
        if (!IsValidLookupPolicy(policy_))
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::InvalidPolicy,
                .message = "unsupported texture store lookup policy",
            });
        }
        if (candidate_name.empty())
            return std::optional<std::size_t>{std::nullopt};

        if (const auto cached = cache_.find(candidate_name); cached != cache_.end())
            return cached->second;

        // Delegate uniqueness/ambiguity/policy enforcement to LevelTextureStore first.
        const auto handle = store_.FindHandleByNameCandidate(candidate_name, policy_);
        if (!handle.has_value())
        {
            if (handle.error().code == LevelTextureStoreErrorCode::InvalidConfiguration)
            {
                return std::unexpected(LevelRenderBridgeError{
                    .code = LevelRenderBridgeErrorCode::InvalidPolicy,
                    .message = "texture store rejected lookup policy configuration",
                });
            }
            cache_.emplace(candidate_name, std::nullopt);
            return std::optional<std::size_t>{std::nullopt};
        }

        const auto normalized_query = vfs::NormalizeGamePath(candidate_name);
        if (!normalized_query.has_value())
        {
            cache_.emplace(candidate_name, std::nullopt);
            return std::optional<std::size_t>{std::nullopt};
        }

        std::optional<std::size_t> resolved;
        if (const auto exact_it = exact_index_.find(*normalized_query);
            exact_it != exact_index_.end())
        {
            resolved = exact_it->second;
        }
        else if (policy_ ==
                 LevelTextureNameCandidatePolicy::NormalizedExactThenOneTerminalExtensionElision)
        {
            const std::string_view query_stem = StripOneTerminalExtension(*normalized_query);
            if (const auto elided_it = elided_index_.find(query_stem);
                elided_it != elided_index_.end())
            {
                resolved = elided_it->second;
            }
        }

        cache_.emplace(candidate_name, resolved);
        return resolved;
    }

private:
    const LevelTextureStore& store_;
    LevelTextureNameCandidatePolicy policy_;
    std::unordered_map<std::string_view, std::size_t> exact_index_;
    std::unordered_map<std::string_view, std::size_t> elided_index_;
    std::unordered_map<std::string, std::optional<std::size_t>> cache_;
};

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

constexpr std::uint64_t kGsPageBytes = 8192ULL;
constexpr std::uint64_t kGsLocalMemoryBytes = 4ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kGsLocalMemoryWords = kGsLocalMemoryBytes / 4ULL;
constexpr std::uint64_t kGsLocalMemoryNibbles = kGsLocalMemoryBytes * 2ULL;
constexpr std::uint64_t kGsMaxEvenTexBufferWidth = 0x3EULL;

struct Ps2GsUploadScratch final
{
    std::uint16_t tex_bw = 0U;
    std::vector<std::byte> gs_mem;
};

[[nodiscard]] std::expected<Ps2GsUploadScratch, LevelRenderBridgeError>
ReplayPsmct32PlaneToGsScratch(const asset::TextureStoragePlaneIR& plane,
                              const std::uint32_t out_width,
                              const std::uint32_t out_height,
                              const std::uint32_t tex_page_height,
                              const LevelRenderBridgeLimits& limits)
{
    std::uint64_t tex_bw_u64 = (static_cast<std::uint64_t>(out_width) + 63ULL) / 64ULL;
    if (tex_bw_u64 < 2ULL)
        tex_bw_u64 = 2ULL;
    if ((tex_bw_u64 & 1ULL) != 0ULL)
        ++tex_bw_u64;
    if (tex_bw_u64 > kGsMaxEvenTexBufferWidth)
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::LimitExceeded,
            .message = "PS2 GS texture buffer width exceeds hardware limit",
        });
    }
    const auto tex_bw = static_cast<std::uint16_t>(tex_bw_u64);
    const auto upload_bw = static_cast<std::uint16_t>(tex_bw / 2U);

    const std::uint64_t upload_page_row = (static_cast<std::uint64_t>(plane.height) - 1ULL) / 32ULL;
    const std::uint64_t upload_page_col = (static_cast<std::uint64_t>(plane.width) - 1ULL) / 64ULL;
    std::uint64_t upload_pages = 0U;
    if (!CheckedMulU64(upload_page_row, upload_bw, upload_pages) ||
        !CheckedAddU64(upload_pages, upload_page_col, upload_pages) ||
        !CheckedAddU64(upload_pages, 1ULL, upload_pages))
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::LimitExceeded,
            .message = "PS2 GS upload page calculation overflow",
        });
    }

    const std::uint64_t tex_page_row = (static_cast<std::uint64_t>(out_height) - 1ULL) /
                                       static_cast<std::uint64_t>(tex_page_height);
    const std::uint64_t tex_page_col = (static_cast<std::uint64_t>(out_width) - 1ULL) / 128ULL;
    std::uint64_t tex_pages = 0U;
    if (!CheckedMulU64(tex_page_row, upload_bw, tex_pages) ||
        !CheckedAddU64(tex_pages, tex_page_col, tex_pages) ||
        !CheckedAddU64(tex_pages, 1ULL, tex_pages))
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::LimitExceeded,
            .message = "PS2 GS texture page calculation overflow",
        });
    }

    const std::uint64_t required_pages = std::max(upload_pages, tex_pages);
    std::uint64_t gs_bytes = 0U;
    if (!CheckedMulU64(required_pages, kGsPageBytes, gs_bytes) ||
        gs_bytes > kGsLocalMemoryBytes ||
        gs_bytes > limits.max_output_bytes ||
        gs_bytes > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()))
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::LimitExceeded,
            .message = "PS2 GS scratch buffer exceeds local memory or bridge output limit",
        });
    }

    try
    {
        Ps2GsUploadScratch scratch{
            .tex_bw = tex_bw,
            .gs_mem = std::vector<std::byte>(static_cast<std::size_t>(gs_bytes), std::byte{0}),
        };

        std::size_t src_offset = 0U;
        for (std::uint32_t uy = 0U; uy < plane.height; ++uy)
        {
            for (std::uint32_t ux = 0U; ux < plane.width; ++ux)
            {
                const auto word_addr = retail::GsPsmct32WordAddress(0U, upload_bw, ux, uy);
                if (!word_addr.has_value() || *word_addr >= kGsLocalMemoryWords)
                {
                    return std::unexpected(LevelRenderBridgeError{
                        .code = LevelRenderBridgeErrorCode::MalformedStorage,
                        .message = "PS2 GS PSMCT32 upload address is invalid",
                    });
                }
                const std::size_t dst_offset = static_cast<std::size_t>(*word_addr) * 4U;
                if (dst_offset > scratch.gs_mem.size() ||
                    4U > scratch.gs_mem.size() - dst_offset)
                {
                    return std::unexpected(LevelRenderBridgeError{
                        .code = LevelRenderBridgeErrorCode::MalformedStorage,
                        .message = "PS2 GS PSMCT32 upload address exceeds scratch buffer",
                    });
                }
                scratch.gs_mem[dst_offset + 0U] = plane.bytes[src_offset + 0U];
                scratch.gs_mem[dst_offset + 1U] = plane.bytes[src_offset + 1U];
                scratch.gs_mem[dst_offset + 2U] = plane.bytes[src_offset + 2U];
                scratch.gs_mem[dst_offset + 3U] = plane.bytes[src_offset + 3U];
                src_offset += 4U;
            }
        }
        return scratch;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(LevelRenderBridgeError{
            .code = LevelRenderBridgeErrorCode::LimitExceeded,
            .message = "allocation failed while constructing PS2 GS scratch buffer",
        });
    }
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
        if (!src.colors.empty() && src.colors.size() != src.positions.size())
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::InvalidGeometry,
                .message = "mesh positions and vertex colors count mismatch",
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

        const auto color_count = static_cast<std::uint64_t>(src.colors.size());
        std::uint64_t pos_bytes = 0U;
        std::uint64_t uv_bytes = 0U;
        std::uint64_t color_bytes = 0U;
        std::uint64_t idx_bytes = 0U;
        if (!CheckedMulU64(v_count, sizeof(asset::Float3IR), pos_bytes) ||
            !CheckedMulU64(v_count, sizeof(std::array<float, 2>), uv_bytes) ||
            !CheckedMulU64(color_count, sizeof(asset::Float3IR), color_bytes) ||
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
            !CheckedAddU64(mesh_bytes, color_bytes, mesh_bytes) ||
            !CheckedAddU64(mesh_bytes, idx_bytes, mesh_bytes))
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "mesh byte accounting overflow",
            });
        }
        const std::string_view candidate_name =
            ResolveCatalogCandidateName(optional_material_catalog, src, mesh_index);
        if (!candidate_name.empty())
        {
            if (!CheckedAddU64(mesh_bytes,
                               static_cast<std::uint64_t>(candidate_name.size()),
                               mesh_bytes))
            {
                return std::unexpected(LevelRenderBridgeError{
                    .code = LevelRenderBridgeErrorCode::LimitExceeded,
                    .message = "mesh material name byte overflow",
                });
            }
        }
        const MicroDetailCandidateNames micro_names =
            ResolveCatalogMicroDetailCandidateNames(optional_material_catalog, src);
        if (!micro_names.add_name.empty() &&
            !CheckedAddU64(mesh_bytes,
                           static_cast<std::uint64_t>(micro_names.add_name.size()),
                           mesh_bytes))
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "mesh micro-detail additive name byte overflow",
            });
        }
        if (!micro_names.sub_name.empty() &&
            !CheckedAddU64(mesh_bytes,
                           static_cast<std::uint64_t>(micro_names.sub_name.size()),
                           mesh_bytes))
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "mesh micro-detail subtractive name byte overflow",
            });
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
        for (const asset::Float3IR& color : src.colors)
        {
            if (!IsFiniteFloat3(color))
            {
                return std::unexpected(LevelRenderBridgeError{
                    .code = LevelRenderBridgeErrorCode::NonFiniteCoordinate,
                    .message = "mesh contains non-finite vertex color",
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
        std::optional<TextureStoreLookupIndex> texture_lookup;
        if (optional_texture_store != nullptr && lookup_policy.has_value() &&
            !visual_geometry.meshes.empty())
        {
            texture_lookup.emplace(*optional_texture_store, *lookup_policy);
        }

        std::vector<OwnedTexturedMeshGeometry> result;
        result.reserve(visual_geometry.meshes.size());

        for (std::size_t mesh_index = 0U; mesh_index < visual_geometry.meshes.size(); ++mesh_index)
        {
            const retail::VumVisualMeshIR& src = visual_geometry.meshes[mesh_index];
            OwnedTexturedMeshGeometry mesh;
            mesh.positions = src.positions;
            mesh.uvs = src.uvs;
            mesh.indices = src.triangle_indices;
            if (!src.colors.empty())
                mesh.colors = src.colors;
            mesh.blend_hint = src.blend_hint;
            mesh.gs_fog_enabled = src.gs_fog_enabled;
            mesh.gs_fixed_alpha = src.gs_fixed_alpha;
            mesh.has_additive_reflection_pass = src.has_additive_reflection_pass;
            mesh.reflection_fix_alpha = src.reflection_fix_alpha;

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

            const std::string_view candidate_name =
                ResolveCatalogCandidateName(optional_material_catalog, src, mesh_index);
            if (!candidate_name.empty())
            {
                mesh.material_name.assign(candidate_name);
                if (texture_lookup.has_value())
                {
                    const auto resolved = texture_lookup->Resolve(mesh.material_name);
                    if (!resolved.has_value())
                        return std::unexpected(resolved.error());
                    mesh.texture_index = *resolved;
                }
            }
            const std::string_view reflection_name =
                ResolveCatalogReflectionCandidateName(optional_material_catalog, src);
            if (!reflection_name.empty() && texture_lookup.has_value())
            {
                const auto resolved_refl = texture_lookup->Resolve(std::string(reflection_name));
                if (!resolved_refl.has_value())
                    return std::unexpected(resolved_refl.error());
                mesh.reflection_texture_index = *resolved_refl;
            }
            const MicroDetailCandidateNames micro_names =
                ResolveCatalogMicroDetailCandidateNames(optional_material_catalog, src);
            if (!micro_names.add_name.empty())
            {
                mesh.has_micro_detail_pass = true;
                mesh.micro_detail_add_texture_name.assign(micro_names.add_name);
                mesh.micro_detail_add_fix_alpha = src.micro_detail_add_fix_alpha;
                if (texture_lookup.has_value())
                {
                    const auto resolved_add =
                        texture_lookup->Resolve(mesh.micro_detail_add_texture_name);
                    if (!resolved_add.has_value())
                        return std::unexpected(resolved_add.error());
                    mesh.micro_detail_add_texture_index = *resolved_add;
                }
            }
            if (!micro_names.sub_name.empty())
            {
                mesh.has_micro_detail_pass = true;
                mesh.micro_detail_sub_texture_name.assign(micro_names.sub_name);
                mesh.micro_detail_sub_fix_alpha = src.micro_detail_sub_fix_alpha;
                if (texture_lookup.has_value())
                {
                    const auto resolved_sub =
                        texture_lookup->Resolve(mesh.micro_detail_sub_texture_name);
                    if (!resolved_sub.has_value())
                        return std::unexpected(resolved_sub.error());
                    mesh.micro_detail_sub_texture_index = *resolved_sub;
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
            if (!src.colors.empty() && src.colors.size() != src.positions.size())
            {
                return std::unexpected(LevelRenderBridgeError{
                    .code = LevelRenderBridgeErrorCode::InvalidGeometry,
                    .message = "mesh positions and vertex colors count mismatch",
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

            const auto color_count = static_cast<std::uint64_t>(src.colors.size());
            std::uint64_t pos_bytes = 0U;
            std::uint64_t uv_bytes = 0U;
            std::uint64_t color_bytes = 0U;
            std::uint64_t idx_bytes = 0U;
            std::uint64_t mesh_bytes = sizeof(OwnedTexturedMeshGeometry);
            if (!CheckedMulU64(v_count, sizeof(asset::Float3IR), pos_bytes) ||
                !CheckedMulU64(v_count, sizeof(std::array<float, 2>), uv_bytes) ||
                !CheckedMulU64(color_count, sizeof(asset::Float3IR), color_bytes) ||
                !CheckedMulU64(i_count, sizeof(std::uint32_t), idx_bytes) ||
                !CheckedAddU64(mesh_bytes, pos_bytes, mesh_bytes) ||
                !CheckedAddU64(mesh_bytes, uv_bytes, mesh_bytes) ||
                !CheckedAddU64(mesh_bytes, color_bytes, mesh_bytes) ||
                !CheckedAddU64(mesh_bytes, idx_bytes, mesh_bytes))
            {
                return std::unexpected(LevelRenderBridgeError{
                    .code = LevelRenderBridgeErrorCode::LimitExceeded,
                    .message = "cumulative mesh byte calculation overflow",
                });
            }
            const std::string_view candidate_name =
                ResolveCatalogCandidateName(catalog, src, mesh_index);
            if (!candidate_name.empty())
            {
                if (!CheckedAddU64(
                        mesh_bytes, static_cast<std::uint64_t>(candidate_name.size()), mesh_bytes))
                {
                    return std::unexpected(LevelRenderBridgeError{
                        .code = LevelRenderBridgeErrorCode::LimitExceeded,
                        .message = "cumulative material name byte overflow",
                    });
                }
            }
            const MicroDetailCandidateNames micro_names =
                ResolveCatalogMicroDetailCandidateNames(catalog, src);
            if (!micro_names.add_name.empty() &&
                !CheckedAddU64(mesh_bytes,
                               static_cast<std::uint64_t>(micro_names.add_name.size()),
                               mesh_bytes))
            {
                return std::unexpected(LevelRenderBridgeError{
                    .code = LevelRenderBridgeErrorCode::LimitExceeded,
                    .message = "cumulative micro-detail additive name byte overflow",
                });
            }
            if (!micro_names.sub_name.empty() &&
                !CheckedAddU64(mesh_bytes,
                               static_cast<std::uint64_t>(micro_names.sub_name.size()),
                               mesh_bytes))
            {
                return std::unexpected(LevelRenderBridgeError{
                    .code = LevelRenderBridgeErrorCode::LimitExceeded,
                    .message = "cumulative micro-detail subtractive name byte overflow",
                });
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
            for (const asset::Float3IR& color : src.colors)
            {
                if (!IsFiniteFloat3(color))
                {
                    return std::unexpected(LevelRenderBridgeError{
                        .code = LevelRenderBridgeErrorCode::NonFiniteCoordinate,
                        .message = "mesh contains non-finite vertex color",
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
        std::optional<TextureStoreLookupIndex> texture_lookup;
        if (optional_texture_store != nullptr && lookup_policy.has_value() && total_meshes > 0U)
        {
            texture_lookup.emplace(*optional_texture_store, *lookup_policy);
        }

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
                if (!src.colors.empty())
                    mesh.colors = src.colors;
                mesh.blend_hint = src.blend_hint;
                mesh.gs_fog_enabled = src.gs_fog_enabled;
                mesh.gs_fixed_alpha = src.gs_fixed_alpha;
                mesh.has_additive_reflection_pass = src.has_additive_reflection_pass;
                mesh.reflection_fix_alpha = src.reflection_fix_alpha;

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

                const std::string_view candidate_name =
                    ResolveCatalogCandidateName(catalog, src, mesh_index);
                if (!candidate_name.empty())
                {
                    mesh.material_name.assign(candidate_name);
                    if (texture_lookup.has_value())
                    {
                        const auto resolved = texture_lookup->Resolve(mesh.material_name);
                        if (!resolved.has_value())
                            return std::unexpected(resolved.error());
                        mesh.texture_index = *resolved;
                    }
                }
                const std::string_view reflection_name =
                    ResolveCatalogReflectionCandidateName(catalog, src);
                if (!reflection_name.empty() && texture_lookup.has_value())
                {
                    const auto resolved_refl =
                        texture_lookup->Resolve(std::string(reflection_name));
                    if (!resolved_refl.has_value())
                        return std::unexpected(resolved_refl.error());
                    mesh.reflection_texture_index = *resolved_refl;
                }
                const MicroDetailCandidateNames micro_names =
                    ResolveCatalogMicroDetailCandidateNames(catalog, src);
                if (!micro_names.add_name.empty())
                {
                    mesh.has_micro_detail_pass = true;
                    mesh.micro_detail_add_texture_name.assign(micro_names.add_name);
                    mesh.micro_detail_add_fix_alpha = src.micro_detail_add_fix_alpha;
                    if (texture_lookup.has_value())
                    {
                        const auto resolved_add =
                            texture_lookup->Resolve(mesh.micro_detail_add_texture_name);
                        if (!resolved_add.has_value())
                            return std::unexpected(resolved_add.error());
                        mesh.micro_detail_add_texture_index = *resolved_add;
                    }
                }
                if (!micro_names.sub_name.empty())
                {
                    mesh.has_micro_detail_pass = true;
                    mesh.micro_detail_sub_texture_name.assign(micro_names.sub_name);
                    mesh.micro_detail_sub_fix_alpha = src.micro_detail_sub_fix_alpha;
                    if (texture_lookup.has_value())
                    {
                        const auto resolved_sub =
                            texture_lookup->Resolve(mesh.micro_detail_sub_texture_name);
                        if (!resolved_sub.has_value())
                            return std::unexpected(resolved_sub.error());
                        mesh.micro_detail_sub_texture_index = *resolved_sub;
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

    if (storage.sample_encoding == asset::TextureSampleEncoding::Packed32 &&
        plane.element_encoding == asset::TextureTransferElementEncoding::Packed32)
    {
        if (!IsValidChannelOrder(policy.packed32_channel_order) ||
            !IsValidAlphaScale(policy.packed32_alpha_scale))
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::InvalidPolicy,
                .message = "Packed32 expansion requires valid explicit channel and alpha policies",
            });
        }
        std::uint64_t expected_source_bytes = 0U;
        if (!CheckedMulU64(pixel_count, 4U, expected_source_bytes) ||
            plane.bytes.size() != expected_source_bytes)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::MalformedStorage,
                .message = "Packed32 plane byte size does not match width * height * 4",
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
            for (std::size_t pixel = 0U; pixel < static_cast<std::size_t>(pixel_count); ++pixel)
            {
                const std::size_t off = pixel * 4U;
                const std::array<std::byte, 4> texel{
                    plane.bytes[off + 0U],
                    plane.bytes[off + 1U],
                    plane.bytes[off + 2U],
                    plane.bytes[off + 3U],
                };
                WritePaletteTexelRgba8(texel, policy.packed32_channel_order,
                                       policy.packed32_alpha_scale, &texture.rgba8_pixels[off]);
            }
            return texture;
        }
        catch (const std::bad_alloc&)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "allocation failed while expanding Packed32 texture",
            });
        }
    }

    if (storage.sample_encoding == asset::TextureSampleEncoding::Indexed8 &&
        plane.element_encoding == asset::TextureTransferElementEncoding::Packed32)
    {
        if (!IsValidChannelOrder(policy.indexed_channel_order) ||
            !IsValidAlphaScale(policy.indexed_alpha_scale) ||
            !IsValidPaletteOrder(policy.indexed8_palette_order) ||
            policy.indexed_packed32_swizzle != DiagnosticSwizzleOrder::Ps2GsPsmct32)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::InvalidPolicy,
                .message = "Indexed8+Packed32 expansion requires valid explicit channel, alpha, "
                           "palette, and Ps2GsPsmct32 swizzle policies",
            });
        }
        if (!block.palette.has_value() || block.palette->entries.size() != 256U)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::MalformedStorage,
                .message = "Indexed8+Packed32 block must carry an exact 256-entry CLUT",
            });
        }
        std::uint64_t expected_source_bytes = 0U;
        if (!CheckedMulU64(pixel_count, 4U, expected_source_bytes) ||
            plane.bytes.size() != expected_source_bytes)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::MalformedStorage,
                .message = "Indexed8+Packed32 plane byte size does not match upload width * height * 4",
            });
        }

        std::uint64_t out_w_u64 = 0U;
        std::uint64_t out_h_u64 = 0U;
        if (!CheckedMulU64(plane.width, 2U, out_w_u64) ||
            !CheckedMulU64(plane.height, 2U, out_h_u64) ||
            out_w_u64 > std::numeric_limits<std::uint32_t>::max() ||
            out_h_u64 > std::numeric_limits<std::uint32_t>::max())
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "Indexed8+Packed32 expanded dimensions overflow",
            });
        }
        if (policy.plane_index == 0U && (storage.width != 0U || storage.height != 0U) &&
            (out_w_u64 != storage.width || out_h_u64 != storage.height))
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::MalformedStorage,
                .message = "Indexed8+Packed32 primary plane dimensions contradict storage header",
            });
        }

        std::uint64_t out_pixel_count = 0U;
        if (!CheckedMulU64(out_w_u64, out_h_u64, out_pixel_count) ||
            out_pixel_count > limits.max_texture_pixels)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "Indexed8+Packed32 expanded pixel count exceeds bridge limit",
            });
        }
        std::uint64_t out_output_bytes = 0U;
        if (!CheckedMulU64(out_pixel_count, 4U, out_output_bytes) ||
            out_output_bytes > limits.max_output_bytes ||
            out_output_bytes > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()))
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "Indexed8+Packed32 RGBA8 output bytes exceed bridge limit",
            });
        }

        const auto out_w = static_cast<std::uint32_t>(out_w_u64);
        const auto out_h = static_cast<std::uint32_t>(out_h_u64);
        auto scratch = ReplayPsmct32PlaneToGsScratch(plane, out_w, out_h, 64U, limits);
        if (!scratch.has_value())
            return std::unexpected(scratch.error());

        try
        {
            OwnedRgba8Texture texture{
                .width = out_w,
                .height = out_h,
                .rgba8_pixels =
                    std::vector<std::uint8_t>(static_cast<std::size_t>(out_output_bytes)),
            };
            const auto& palette_entries = block.palette->entries;
            std::size_t dst_pixel = 0U;
            for (std::uint32_t y = 0U; y < out_h; ++y)
            {
                for (std::uint32_t x = 0U; x < out_w; ++x)
                {
                    const auto byte_addr = retail::GsPsmt8ByteAddress(0U, scratch->tex_bw, x, y);
                    if (!byte_addr.has_value() || *byte_addr >= scratch->gs_mem.size())
                    {
                        return std::unexpected(LevelRenderBridgeError{
                            .code = LevelRenderBridgeErrorCode::MalformedStorage,
                            .message = "PS2 GS PSMT8 sample address exceeds scratch buffer",
                        });
                    }
                    const auto raw_idx =
                        std::to_integer<std::uint8_t>(scratch->gs_mem[*byte_addr]);
                    const std::size_t palette_idx =
                        RemapPaletteIndex8(raw_idx, policy.indexed8_palette_order);
                    WritePaletteTexelRgba8(palette_entries[palette_idx],
                                           policy.indexed_channel_order,
                                           policy.indexed_alpha_scale,
                                           &texture.rgba8_pixels[dst_pixel * 4U]);
                    ++dst_pixel;
                }
            }
            return texture;
        }
        catch (const std::bad_alloc&)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "allocation failed while expanding Indexed8+Packed32 texture",
            });
        }
    }

    if (storage.sample_encoding == asset::TextureSampleEncoding::Indexed4 &&
        plane.element_encoding == asset::TextureTransferElementEncoding::Packed32)
    {
        if (!IsValidChannelOrder(policy.indexed_channel_order) ||
            !IsValidAlphaScale(policy.indexed_alpha_scale) ||
            policy.indexed_packed32_swizzle != DiagnosticSwizzleOrder::Ps2GsPsmct32)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::InvalidPolicy,
                .message = "Indexed4+Packed32 expansion requires valid explicit channel, alpha, "
                           "and Ps2GsPsmct32 swizzle policies",
            });
        }
        if (!block.palette.has_value() || block.palette->entries.size() != 16U)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::MalformedStorage,
                .message = "Indexed4+Packed32 block must carry an exact 16-entry CLUT",
            });
        }
        std::uint64_t expected_source_bytes = 0U;
        if (!CheckedMulU64(pixel_count, 4U, expected_source_bytes) ||
            plane.bytes.size() != expected_source_bytes)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::MalformedStorage,
                .message = "Indexed4+Packed32 plane byte size does not match upload width * height * 4",
            });
        }

        std::uint64_t out_w_u64 = 0U;
        std::uint64_t out_h_u64 = 0U;
        if (!CheckedMulU64(plane.width, 2U, out_w_u64) ||
            !CheckedMulU64(plane.height, 4U, out_h_u64) ||
            out_w_u64 > std::numeric_limits<std::uint32_t>::max() ||
            out_h_u64 > std::numeric_limits<std::uint32_t>::max())
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "Indexed4+Packed32 expanded dimensions overflow",
            });
        }
        if (policy.plane_index == 0U && (storage.width != 0U || storage.height != 0U) &&
            (out_w_u64 != storage.width || out_h_u64 != storage.height))
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::MalformedStorage,
                .message = "Indexed4+Packed32 primary plane dimensions contradict storage header",
            });
        }

        std::uint64_t out_pixel_count = 0U;
        if (!CheckedMulU64(out_w_u64, out_h_u64, out_pixel_count) ||
            out_pixel_count > limits.max_texture_pixels)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "Indexed4+Packed32 expanded pixel count exceeds bridge limit",
            });
        }
        std::uint64_t out_output_bytes = 0U;
        if (!CheckedMulU64(out_pixel_count, 4U, out_output_bytes) ||
            out_output_bytes > limits.max_output_bytes ||
            out_output_bytes > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()))
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "Indexed4+Packed32 RGBA8 output bytes exceed bridge limit",
            });
        }

        const auto out_w = static_cast<std::uint32_t>(out_w_u64);
        const auto out_h = static_cast<std::uint32_t>(out_h_u64);
        auto scratch = ReplayPsmct32PlaneToGsScratch(plane, out_w, out_h, 128U, limits);
        if (!scratch.has_value())
            return std::unexpected(scratch.error());

        try
        {
            OwnedRgba8Texture texture{
                .width = out_w,
                .height = out_h,
                .rgba8_pixels =
                    std::vector<std::uint8_t>(static_cast<std::size_t>(out_output_bytes)),
            };
            const auto& palette_entries = block.palette->entries;
            std::size_t dst_pixel = 0U;
            for (std::uint32_t y = 0U; y < out_h; ++y)
            {
                for (std::uint32_t x = 0U; x < out_w; ++x)
                {
                    const auto nibble_addr =
                        retail::GsPsmt4NibbleAddress(0U, scratch->tex_bw, x, y);
                    if (!nibble_addr.has_value() || *nibble_addr >= kGsLocalMemoryNibbles)
                    {
                        return std::unexpected(LevelRenderBridgeError{
                            .code = LevelRenderBridgeErrorCode::MalformedStorage,
                            .message = "PS2 GS PSMT4 sample address is invalid",
                        });
                    }
                    const std::size_t byte_addr = static_cast<std::size_t>(*nibble_addr >> 1U);
                    if (byte_addr >= scratch->gs_mem.size())
                    {
                        return std::unexpected(LevelRenderBridgeError{
                            .code = LevelRenderBridgeErrorCode::MalformedStorage,
                            .message = "PS2 GS PSMT4 sample address exceeds scratch buffer",
                        });
                    }
                    const auto packed = std::to_integer<std::uint8_t>(scratch->gs_mem[byte_addr]);
                    const std::size_t palette_idx = static_cast<std::size_t>(
                        ((*nibble_addr & 1U) == 0U ? packed : (packed >> 4U)) & 0x0FU);
                    WritePaletteTexelRgba8(palette_entries[palette_idx],
                                           policy.indexed_channel_order,
                                           policy.indexed_alpha_scale,
                                           &texture.rgba8_pixels[dst_pixel * 4U]);
                    ++dst_pixel;
                }
            }
            return texture;
        }
        catch (const std::bad_alloc&)
        {
            return std::unexpected(LevelRenderBridgeError{
                .code = LevelRenderBridgeErrorCode::LimitExceeded,
                .message = "allocation failed while expanding Indexed4+Packed32 texture",
            });
        }
    }

    return std::unexpected(LevelRenderBridgeError{
        .code = LevelRenderBridgeErrorCode::UnsupportedEncoding,
        .message = "texture sample/transfer encoding pair is unsupported by diagnostic projection",
    });
}
std::vector<OwnedRgba8Texture> ExpandDiagnosticMipLevels(
    const asset::TextureStorageIR& storage,
    const DiagnosticProjectionPolicy& policy,
    const OwnedRgba8Texture& base,
    const LevelRenderBridgeLimits limits)
{
    std::vector<OwnedRgba8Texture> levels;
    try
    {
        if (!ValidateLevelRenderBridgeLimits(limits) || policy.plane_index != 0U ||
            policy.block_index >= storage.blocks.size() || base.width == 0U ||
            base.height == 0U)
            return levels;

        const auto& planes = storage.blocks[policy.block_index].planes;
        if (planes.empty() || planes.front().width == 0U || planes.front().height == 0U)
            return levels;

        std::uint64_t used_pixels = 0U;
        std::uint64_t used_bytes = 0U;
        if (!CheckedMulU64(base.width, base.height, used_pixels) ||
            !CheckedMulU64(used_pixels, 4U, used_bytes) ||
            used_pixels > limits.max_texture_pixels || used_bytes > limits.max_output_bytes ||
            used_bytes != base.rgba8_pixels.size())
            return levels;

        // Packed32 indexed planes are transfer rectangles, not texel rectangles.
        const auto matches_extent = [&](const asset::TextureStoragePlaneIR& plane,
                                        std::uint32_t w, std::uint32_t h) noexcept {
            const bool packed = plane.element_encoding ==
                asset::TextureTransferElementEncoding::Packed32;
            const bool indexed4 = storage.sample_encoding == asset::TextureSampleEncoding::Indexed4;
            const bool scaled = packed && (indexed4 ||
                storage.sample_encoding == asset::TextureSampleEncoding::Indexed8);
            return static_cast<std::uint64_t>(plane.width) * (scaled ? 2U : 1U) == w &&
                static_cast<std::uint64_t>(plane.height) *
                    (scaled ? (indexed4 ? 4U : 2U) : 1U) == h;
        };
        if (!matches_extent(planes.front(), base.width, base.height))
            return levels;

        std::uint32_t width = base.width;
        std::uint32_t height = base.height;
        auto lower_policy = policy;
        // Each accepted plane halves both dimensions, bounding iterations by
        // the bit width of the dimensions even for an arbitrarily long source.
        for (std::size_t index = 1U; index < planes.size(); ++index)
        {
            const auto& plane = planes[index];
            if (width < 2U || height < 2U || width % 2U != 0U || height % 2U != 0U)
                break;
            if (!matches_extent(plane, width / 2U, height / 2U))
                break;

            const std::uint64_t pixels = static_cast<std::uint64_t>(width / 2U) * (height / 2U);
            const std::uint64_t bytes = pixels * 4U;
            if (pixels > limits.max_texture_pixels - used_pixels ||
                bytes > limits.max_output_bytes - used_bytes)
                break;

            lower_policy.plane_index = index;
            auto expanded = ExpandTextureStorageToRgba8(storage, lower_policy, limits);
            if (!expanded || expanded->width != width / 2U || expanded->height != height / 2U ||
                expanded->rgba8_pixels.size() != bytes)
                break;

            levels.push_back(std::move(*expanded));
            used_pixels += pixels;
            used_bytes += bytes;
            width /= 2U;
            height /= 2U;
        }
    }
    catch (const std::bad_alloc&)
    {
        // Optional lower levels must not discard a valid base or earlier levels.
    }
    return levels;
}

bool IsOpaqueOrBinaryCutoutRgba8Texture(const OwnedRgba8Texture& texture) noexcept
{
    if (texture.rgba8_pixels.empty() || (texture.rgba8_pixels.size() % 4U) != 0U)
        return false;
    for (std::size_t i = 3U; i < texture.rgba8_pixels.size(); i += 4U)
    {
        const std::uint8_t alpha = texture.rgba8_pixels[i];
        if (alpha > 5U && alpha < 250U)
            return false;
    }
    return true;
}

retail::VumBlendHint ResolveEffectiveVumBlendHint(
    const retail::VumBlendHint blend_hint,
    const OwnedRgba8Texture* const optional_texture,
    const std::optional<std::uint8_t> gs_fixed_alpha) noexcept
{
    if (blend_hint == retail::VumBlendHint::AlphaBlend && gs_fixed_alpha.has_value() &&
        *gs_fixed_alpha < 128U)
    {
        return retail::VumBlendHint::AlphaBlend;
    }
    if (blend_hint == retail::VumBlendHint::AlphaBlend && optional_texture != nullptr &&
        IsOpaqueOrBinaryCutoutRgba8Texture(*optional_texture))
    {
        return retail::VumBlendHint::OpaqueCutout;
    }
    return blend_hint;
}
} // namespace omega::content
