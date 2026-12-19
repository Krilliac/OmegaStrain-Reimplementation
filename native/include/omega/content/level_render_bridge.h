#pragma once

#include "omega/asset/geometry_ir.h"
#include "omega/asset/material_catalog_ir.h"
#include "omega/asset/texture_storage_ir.h"
#include "omega/content/level_texture_store.h"
#include "omega/retail/vum_visual_geometry_decoder.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace omega::content
{
// PROVISIONAL DIAGNOSTIC BRIDGE (M3).
// Bridges provisional omega::retail::VumVisualGeometryIR, optional
// MaterialCatalogIR/LevelTextureStore lexical lookups, and canonical
// TextureStorageIR storage into owned, bounds-checked, NaN-free render-ready
// buffers for project diagnostics and viewers.
//
// This bridge makes ZERO retail parity claims: material-to-mesh pairing,
// lexical texture candidate matching, channel order, alpha scaling, nibble
// order, palette permutation, and GS swizzle order remain explicit
// caller-chosen diagnostic policies until independently proven.

struct LevelRenderBridgeLimits final
{
    std::uint64_t max_meshes = 4096U;
    std::uint64_t max_vertices = 262'144U;
    std::uint64_t max_indices = 786'432U;
    std::uint64_t max_texture_pixels = 1024ULL * 1024ULL;
    std::uint64_t max_output_bytes = 64ULL * 1024ULL * 1024ULL;

    [[nodiscard]] constexpr bool operator==(const LevelRenderBridgeLimits&) const noexcept = default;
};

inline constexpr LevelRenderBridgeLimits kLevelRenderBridgeHardLimits{
    .max_meshes = 16'384U,
    .max_vertices = 1'048'576U,
    .max_indices = 3'145'728U,
    .max_texture_pixels = 2048ULL * 2048ULL,
    .max_output_bytes = 256ULL * 1024ULL * 1024ULL,
};

enum class LevelRenderBridgeErrorCode : std::uint8_t
{
    InvalidConfiguration = 0U,
    InvalidPolicy,
    InvalidGeometry,
    NonFiniteCoordinate,
    IndexOutOfRange,
    MalformedStorage,
    UnsupportedEncoding,
    LimitExceeded,
};

[[nodiscard]] constexpr std::string_view LevelRenderBridgeErrorCodeName(
    const LevelRenderBridgeErrorCode code) noexcept
{
    switch (code)
    {
    case LevelRenderBridgeErrorCode::InvalidConfiguration:
        return "invalid_configuration";
    case LevelRenderBridgeErrorCode::InvalidPolicy:
        return "invalid_policy";
    case LevelRenderBridgeErrorCode::InvalidGeometry:
        return "invalid_geometry";
    case LevelRenderBridgeErrorCode::NonFiniteCoordinate:
        return "non_finite_coordinate";
    case LevelRenderBridgeErrorCode::IndexOutOfRange:
        return "index_out_of_range";
    case LevelRenderBridgeErrorCode::MalformedStorage:
        return "malformed_storage";
    case LevelRenderBridgeErrorCode::UnsupportedEncoding:
        return "unsupported_encoding";
    case LevelRenderBridgeErrorCode::LimitExceeded:
        return "limit_exceeded";
    }
    return "invalid_configuration";
}

struct LevelRenderBridgeError final
{
    LevelRenderBridgeErrorCode code = LevelRenderBridgeErrorCode::InvalidConfiguration;
    std::string_view message;
};

// [any thread; pure] Validates caller limits remain non-zero and at or below
// kLevelRenderBridgeHardLimits.
[[nodiscard]] std::expected<void, LevelRenderBridgeError> ValidateLevelRenderBridgeLimits(
    const LevelRenderBridgeLimits& limits) noexcept;

// Fully owned, bounds-checked, NaN-free mesh ready for diagnostic rendering.
// Retains no retail spans, offsets, or pointers.
struct OwnedTexturedMeshGeometry final
{
    static constexpr bool kProvisionalDiagnosticBridge = true;

    std::vector<asset::Float3IR> positions;
    std::vector<std::array<float, 2>> uvs;
    std::vector<std::uint32_t> indices;
    asset::Float3IR bounds_min;
    asset::Float3IR bounds_max;
    // Optional lexical candidate name only; carries no proven retail binding.
    std::string material_name;
    // Optional matched index into the supplied LevelTextureStore under explicit
    // caller policy; std::nullopt when unmatched, ambiguous, or no store supplied.
    std::optional<std::size_t> texture_index;
    // Optional per-vertex RGB lighting/tint color, index-parallel with positions
    // (empty when source carried no vertex colors).
    std::vector<asset::Float3IR> colors{};
    // Provisional PS2 GS blend hint propagated from retail::VumVisualMeshIR.
    retail::VumBlendHint blend_hint = retail::VumBlendHint::OpaqueCutout;
    // Provisional PS2 GS fog-enable bit propagated from retail::VumVisualMeshIR.
    bool gs_fog_enabled = false;
    // Provisional Pass-0 PS2 GS ALPHA_1 (0x42) FIX byte (0..128) when Pass-0 low byte is 0x64U.
    std::optional<std::uint8_t> gs_fixed_alpha{};
    // Provisional Pass-1+ PS2 GS ALPHA_1 (0x42) 0x68U additive reflection metadata.
    bool has_additive_reflection_pass = false;
    std::uint8_t reflection_fix_alpha = 0U;
    // Optional resolved LevelTextureStore index for catalog->materials[idx].name_indices[1] when
    // has_additive_reflection_pass is true; std::nullopt when unmatched or unavailable.
    std::optional<std::size_t> reflection_texture_index{};
    // Provisional 3-layer [2,12,14] (+0x68/-0x62) micro-detail metadata resolved only when
    // src.has_micro_detail_pass is true and catalog->materials[idx].name_count == 3U.
    bool has_micro_detail_pass = false;
    std::string micro_detail_add_texture_name{};
    std::optional<std::uint8_t> micro_detail_add_fix_alpha{};
    std::optional<std::size_t> micro_detail_add_texture_index{};
    std::string micro_detail_sub_texture_name{};
    std::optional<std::uint8_t> micro_detail_sub_fix_alpha{};
    std::optional<std::size_t> micro_detail_sub_texture_index{};

    [[nodiscard]] bool operator==(const OwnedTexturedMeshGeometry&) const = default;
};

// [any thread; reentrant] Validates and converts provisional VUM visual
// geometry into owned, NaN-free render-ready meshes within limits. Zero partial
// publication on failure. When optional_material_catalog is supplied, meshes
// carrying a provisional material_index resolve catalog->materials[idx].name_indices[0]
// (failing soft to unmatched if out of range), while meshes without material_index
// fall back to positional catalog->names[mesh_index] (zero proven retail binding
// semantics). If optional_texture_store is non-null, lookup_policy must be
// explicitly provided (fails closed with InvalidPolicy otherwise).
[[nodiscard]] std::expected<std::vector<OwnedTexturedMeshGeometry>, LevelRenderBridgeError>
BuildLevelRenderMeshes(
    const retail::VumVisualGeometryIR& visual_geometry,
    const asset::MaterialCatalogIR* optional_material_catalog = nullptr,
    const LevelTextureStore* optional_texture_store = nullptr,
    std::optional<LevelTextureNameCandidatePolicy> lookup_policy = std::nullopt,
    LevelRenderBridgeLimits limits = {});

// Identity-free aggregate accounting for a multi-cell diagnostic preview batch.
struct LevelVisualPreviewBatchAccounting final
{
    std::uint64_t cells_processed = 0U;
    std::uint64_t meshes_emitted = 0U;
    std::uint64_t matched_texture_meshes = 0U;
    std::uint64_t untextured_meshes = 0U;
    std::uint64_t skipped_empty_cells = 0U;

    [[nodiscard]] constexpr bool operator==(
        const LevelVisualPreviewBatchAccounting&) const noexcept = default;
};

struct LevelVisualPreviewBatch final
{
    static constexpr bool kProvisionalDiagnosticBridge = true;

    std::vector<OwnedTexturedMeshGeometry> meshes;
    LevelVisualPreviewBatchAccounting accounting{};

    [[nodiscard]] bool operator==(const LevelVisualPreviewBatch&) const = default;
};

// [any thread; reentrant] Aggregates multiple provisional VUM cells and optional
// parallel MaterialCatalogIR entries (empty or matching cell_geometries.size())
// under one cumulative mesh/vertex/index/output-byte budget. Zero partial
// publication on failure. Empty cells are skipped and counted in
// `skipped_empty_cells`. Per-mesh lexical candidate resolution follows the same
// provisional material_index-then-positional policy as BuildLevelRenderMeshes
// (zero proven retail binding semantics). If optional_texture_store is non-null,
// lookup_policy must be explicitly provided and valid.
[[nodiscard]] std::expected<LevelVisualPreviewBatch, LevelRenderBridgeError>
BuildLevelVisualPreviewBatch(
    std::span<const retail::VumVisualGeometryIR> cell_geometries,
    std::span<const asset::MaterialCatalogIR> cell_material_catalogs = {},
    const LevelTextureStore* optional_texture_store = nullptr,
    std::optional<LevelTextureNameCandidatePolicy> lookup_policy = std::nullopt,
    const LevelRenderBridgeLimits& limits = {});

// ============================================================================
// EXPLICIT DIAGNOSTIC TEXTURE PROJECTION POLICY
// Provisional diagnostic bridge making ZERO retail parity claims. Every
// unresolved format axis defaults to Unassigned and MUST be explicitly named
// by the caller for the selected TextureStorageIR encoding.
// ============================================================================
enum class DiagnosticRgbOrder : std::uint8_t
{
    Unassigned = 0U,
    Rgb,
    Bgr,
};

enum class DiagnosticChannelOrder : std::uint8_t
{
    Unassigned = 0U,
    Rgba,
    Bgra,
};

enum class DiagnosticAlphaScale : std::uint8_t
{
    Unassigned = 0U,
    Verbatim8Bit,
    Ps2GsDoubleClamped,
    Opaque255,
};

enum class DiagnosticNibbleOrder : std::uint8_t
{
    Unassigned = 0U,
    LowNibbleFirst,
    HighNibbleFirst,
};

enum class DiagnosticPaletteOrder : std::uint8_t
{
    Unassigned = 0U,
    Linear,
    Ps2Csm1BlockSwap,
};

enum class DiagnosticSwizzleOrder : std::uint8_t
{
    Unassigned = 0U,
    // Reserved; currently rejected (InvalidPolicy) for Indexed*+Packed32 transfer rectangles.
    Linear,
    Ps2GsPsmct32,
};

struct DiagnosticProjectionPolicy final
{
    std::size_t block_index = 0U;
    std::size_t plane_index = 0U;
    // Required for Packed24:
    DiagnosticRgbOrder packed24_rgb_order = DiagnosticRgbOrder::Unassigned;
    // Required for Indexed8 (Packed8 or Packed32 + 256-CLUT) and
    // Indexed4 (Packed4 or Packed32 + 16-CLUT):
    DiagnosticChannelOrder indexed_channel_order = DiagnosticChannelOrder::Unassigned;
    DiagnosticAlphaScale indexed_alpha_scale = DiagnosticAlphaScale::Unassigned;
    // Required for Indexed8 (Packed8 or Packed32 + 256-CLUT):
    DiagnosticPaletteOrder indexed8_palette_order = DiagnosticPaletteOrder::Unassigned;
    // Required for Indexed4 (Packed4 + 16-CLUT):
    DiagnosticNibbleOrder indexed4_nibble_order = DiagnosticNibbleOrder::Unassigned;
    // Required for Packed32 (direct 32-bit storage):
    DiagnosticChannelOrder packed32_channel_order = DiagnosticChannelOrder::Unassigned;
    DiagnosticAlphaScale packed32_alpha_scale = DiagnosticAlphaScale::Unassigned;
    // Required for Indexed8+Packed32 and Indexed4+Packed32 (PS2 GS swizzled upload):
    DiagnosticSwizzleOrder indexed_packed32_swizzle = DiagnosticSwizzleOrder::Unassigned;
};

struct OwnedRgba8Texture final
{
    static constexpr bool kProvisionalDiagnosticBridge = true;

    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    // Tightly packed row-major RGBA8 (4 bytes per pixel).
    std::vector<std::uint8_t> rgba8_pixels;

    [[nodiscard]] bool operator==(const OwnedRgba8Texture&) const = default;
};

// [any thread; reentrant] Expands a canonical TextureStorageIR entry
// (Packed24/Packed24, Packed32/Packed32, Indexed8/Packed8 or Packed32 +
// 256-CLUT, or Indexed4/Packed4 or Packed32 + 16-CLUT) into owned RGBA8 pixels
// strictly under the caller's explicit DiagnosticProjectionPolicy. Makes zero
// retail parity claims; every applicable axis must be explicitly named by the
// caller.
[[nodiscard]] std::expected<OwnedRgba8Texture, LevelRenderBridgeError>
ExpandTextureStorageToRgba8(const asset::TextureStorageIR& storage,
                            const DiagnosticProjectionPolicy& policy,
                            LevelRenderBridgeLimits limits = {});
// [any thread; reentrant] Mounted diagnostic projection only: interpret the
// contiguous exact half-size planes after plane zero in the selected block as
// candidate lower mip levels. No retail mip semantics are claimed. The caller
// supplies the already-expanded base; inputs are borrowed const and unchanged.
// Returns owned lower levels in source order (excluding base), moving decoded
// buffers into the result. Limits count cumulative base + lower RGBA8 bytes and
// texels, not source bytes. Dimensions are in texels after projection. Stops at
// the first invalid/non-halving plane, odd or sub-two dimension, exhausted
// budget, or allocation/expansion failure, preserving the validated prefix.
// Allocates per-level pixels and a dimension-bounded result vector; no shared
// state, thread affinity, SIMD assumptions, or borrowed output pointers.
[[nodiscard]] std::vector<OwnedRgba8Texture> ExpandDiagnosticMipLevels(
    const asset::TextureStorageIR& storage,
    const DiagnosticProjectionPolicy& policy,
    const OwnedRgba8Texture& base,
    LevelRenderBridgeLimits limits = {});

// [any thread; pure] Returns true when `texture` carries valid non-empty RGBA8
// pixels and every texel alpha is either binary transparent (<= 5) or opaque
// (>= 250), with no partial translucency (5 < alpha < 250).
[[nodiscard]] bool IsOpaqueOrBinaryCutoutRgba8Texture(
    const OwnedRgba8Texture& texture) noexcept;

// [any thread; pure] Resolves the effective VumBlendHint for a bridged mesh
// given its optional expanded RGBA8 texture: preserves AlphaBlend when
// gs_fixed_alpha < 128U (translucent 0x64 fixed-alpha glass/lanterns), otherwise
// promotes VumBlendHint::AlphaBlend to VumBlendHint::OpaqueCutout when the
// matched texture has no semi-transparent pixels so hardware depth writes
// remain enabled. Leaves genuinely translucent AlphaBlend, Additive, and
// Subtractive hints unchanged.
[[nodiscard]] retail::VumBlendHint ResolveEffectiveVumBlendHint(
    retail::VumBlendHint blend_hint,
    const OwnedRgba8Texture* optional_texture,
    std::optional<std::uint8_t> gs_fixed_alpha = std::nullopt) noexcept;
} // namespace omega::content
