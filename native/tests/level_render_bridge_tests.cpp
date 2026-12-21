#include "omega/content/game_data_service.h"
#include "omega/content/level_render_bridge.h"
#include "omega/retail/frontend_tdx_decoder.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
using namespace omega::content;
using namespace omega::asset;
using namespace omega::retail;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

VumVisualMeshIR MakeValidTriangleMesh(const float offset_x = 0.0F)
{
    VumVisualMeshIR mesh;
    mesh.positions = {
        Float3IR{offset_x + -1.0F, 0.0F, -2.0F},
        Float3IR{offset_x + 3.0F, 2.0F, 0.0F},
        Float3IR{offset_x + 1.0F, -1.0F, 4.0F},
    };
    mesh.uvs = {
        std::array<float, 2>{0.0F, 0.0F},
        std::array<float, 2>{1.0F, 0.0F},
        std::array<float, 2>{0.5F, 1.0F},
    };
    mesh.colors = {
        Float3IR{1.0F, 1.0F, 1.0F},
        Float3IR{1.0F, 1.0F, 1.0F},
        Float3IR{1.0F, 1.0F, 1.0F},
    };
    mesh.triangle_indices = {0U, 1U, 2U};
    return mesh;
}

void TestLimitsValidation()
{
    {
        LevelRenderBridgeLimits bad{};
        bad.max_meshes = 0U;
        Check(!ValidateLevelRenderBridgeLimits(bad), "zero max_meshes rejected");
        bad.max_meshes = kLevelRenderBridgeHardLimits.max_meshes + 1U;
        Check(!ValidateLevelRenderBridgeLimits(bad), "widened max_meshes rejected");
    }
    {
        LevelRenderBridgeLimits bad{};
        bad.max_vertices = kLevelRenderBridgeHardLimits.max_vertices + 1U;
        Check(!ValidateLevelRenderBridgeLimits(bad), "widened max_vertices rejected");
    }
    {
        LevelRenderBridgeLimits bad{};
        bad.max_indices = kLevelRenderBridgeHardLimits.max_indices + 1U;
        Check(!ValidateLevelRenderBridgeLimits(bad), "widened max_indices rejected");
    }
    {
        LevelRenderBridgeLimits bad{};
        bad.max_texture_pixels = kLevelRenderBridgeHardLimits.max_texture_pixels + 1U;
        Check(!ValidateLevelRenderBridgeLimits(bad), "widened max_texture_pixels rejected");
    }
    {
        LevelRenderBridgeLimits bad{};
        bad.max_output_bytes = kLevelRenderBridgeHardLimits.max_output_bytes + 1U;
        Check(!ValidateLevelRenderBridgeLimits(bad), "widened max_output_bytes rejected");
    }
}

void TestBuildLevelRenderMeshes()
{
    static_assert(OwnedTexturedMeshGeometry::kProvisionalDiagnosticBridge);
    static_assert(OwnedRgba8Texture::kProvisionalDiagnosticBridge);

    VumVisualGeometryIR geom;
    geom.meshes.push_back(MakeValidTriangleMesh(0.0F));
    geom.meshes.push_back(MakeValidTriangleMesh(10.0F));

    MaterialCatalogIR catalog;
    catalog.names = {"MAT_ALPHA.TDX", "MAT_BETA.TDX"};

    const auto built = BuildLevelRenderMeshes(geom, &catalog);
    Check(built.has_value() && built->size() == 2U, "builds 2 valid owned textured meshes");
    if (built && built->size() == 2U)
    {
        const auto& m0 = (*built)[0];
        Check(m0.positions.size() == 3U && m0.uvs.size() == 3U && m0.indices.size() == 3U &&
                  m0.colors.size() == 3U,
              "mesh 0 preserves vertex, UV, index, and vertex-color counts");
        Check(m0.bounds_min.x == -1.0F && m0.bounds_min.y == -1.0F && m0.bounds_min.z == -2.0F,
              "mesh 0 exact bounds_min");
        Check(m0.bounds_max.x == 3.0F && m0.bounds_max.y == 2.0F && m0.bounds_max.z == 4.0F,
              "mesh 0 exact bounds_max");
        Check(m0.material_name == "MAT_ALPHA.TDX" && !m0.texture_index.has_value(),
              "material name retained without store lookup");
        Check((*built)[1].material_name == "MAT_BETA.TDX", "second mesh material name retained");
    }

    // Fail-closed geometry & budget rejections:
    {
        VumVisualGeometryIR bad;
        auto m = MakeValidTriangleMesh();
        m.positions[1].y = std::numeric_limits<float>::quiet_NaN();
        bad.meshes.push_back(std::move(m));
        const auto res = BuildLevelRenderMeshes(bad);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::NonFiniteCoordinate,
              "rejects NaN position");
    }
    {
        VumVisualGeometryIR bad;
        auto m = MakeValidTriangleMesh();
        m.uvs[0][1] = std::numeric_limits<float>::infinity();
        bad.meshes.push_back(std::move(m));
        const auto res = BuildLevelRenderMeshes(bad);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::NonFiniteCoordinate,
              "rejects Inf UV");
    }
    {
        VumVisualGeometryIR bad;
        auto m = MakeValidTriangleMesh();
        m.triangle_indices[2] = 99U;
        bad.meshes.push_back(std::move(m));
        const auto res = BuildLevelRenderMeshes(bad);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::IndexOutOfRange,
              "rejects out-of-range triangle index");
    }
    {
        VumVisualGeometryIR bad;
        auto m = MakeValidTriangleMesh();
        m.uvs.pop_back();
        bad.meshes.push_back(std::move(m));
        const auto res = BuildLevelRenderMeshes(bad);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::InvalidGeometry,
              "rejects position/UV count mismatch");
    }
    {
        VumVisualGeometryIR bad;
        auto m = MakeValidTriangleMesh();
        m.triangle_indices.push_back(0U);
        bad.meshes.push_back(std::move(m));
        const auto res = BuildLevelRenderMeshes(bad);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::InvalidGeometry,
              "rejects non-multiple-of-3 index count");
    }
    {
        LevelRenderBridgeLimits tight{};
        tight.max_meshes = 1U;
        const auto res = BuildLevelRenderMeshes(geom, nullptr, nullptr, std::nullopt, tight);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::LimitExceeded,
              "enforces max_meshes");
    }
    {
        LevelRenderBridgeLimits tight{};
        tight.max_vertices = 5U;
        const auto res = BuildLevelRenderMeshes(geom, nullptr, nullptr, std::nullopt, tight);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::LimitExceeded,
              "enforces max_vertices");
    }
    {
        LevelRenderBridgeLimits tight{};
        tight.max_indices = 3U;
        const auto res = BuildLevelRenderMeshes(geom, nullptr, nullptr, std::nullopt, tight);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::LimitExceeded,
              "enforces max_indices");
    }
    {
        LevelRenderBridgeLimits tight{};
        tight.max_output_bytes = 64U;
        const auto res = BuildLevelRenderMeshes(geom, nullptr, nullptr, std::nullopt, tight);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::LimitExceeded,
              "enforces max_output_bytes");
    }
}

void TestExpandPacked24()
{
    TextureStorageIR storage;
    storage.width = 2U;
    storage.height = 1U;
    storage.sample_encoding = TextureSampleEncoding::Packed24;
    TextureStorageBlockIR block;
    TextureStoragePlaneIR plane;
    plane.width = 2U;
    plane.height = 1U;
    plane.element_encoding = TextureTransferElementEncoding::Packed24;
    plane.bytes = {
        std::byte{10}, std::byte{20}, std::byte{30},
        std::byte{40}, std::byte{50}, std::byte{60},
    };
    block.planes.push_back(std::move(plane));
    storage.blocks.push_back(std::move(block));

    // Unassigned policy must fail closed.
    DiagnosticProjectionPolicy missing{};
    const auto bad_pol = ExpandTextureStorageToRgba8(storage, missing);
    Check(!bad_pol && bad_pol.error().code == LevelRenderBridgeErrorCode::InvalidPolicy,
          "Packed24 rejects unassigned RGB order");

    DiagnosticProjectionPolicy rgb_pol{};
    rgb_pol.packed24_rgb_order = DiagnosticRgbOrder::Rgb;
    const auto rgb = ExpandTextureStorageToRgba8(storage, rgb_pol);
    Check(rgb.has_value() && rgb->width == 2U && rgb->height == 1U &&
              rgb->rgba8_pixels == std::vector<std::uint8_t>({10, 20, 30, 255, 40, 50, 60, 255}),
          "Packed24 RGB expands accurately");

    DiagnosticProjectionPolicy bgr_pol{};
    bgr_pol.packed24_rgb_order = DiagnosticRgbOrder::Bgr;
    const auto bgr = ExpandTextureStorageToRgba8(storage, bgr_pol);
    Check(bgr.has_value() &&
              bgr->rgba8_pixels == std::vector<std::uint8_t>({30, 20, 10, 255, 60, 50, 40, 255}),
          "Packed24 BGR swaps R and B accurately");
}

void TestDiagnosticMipLevels()
{
    // Local fixture owns its source bytes; dimensions are texels, color is RGB.
    const auto make_plane = [](const std::uint32_t width, const std::uint32_t height,
                               const std::byte color) {
        TextureStoragePlaneIR plane;
        plane.width = width;
        plane.height = height;
        plane.element_encoding = TextureTransferElementEncoding::Packed24;
        plane.bytes.assign(static_cast<std::size_t>(width) * height * 3U, color);
        return plane;
    };
    TextureStorageIR storage;
    storage.sample_encoding = TextureSampleEncoding::Packed24;
    storage.blocks.resize(1U);
    storage.blocks[0].planes = {make_plane(8U, 8U, std::byte{10}),
                                make_plane(4U, 4U, std::byte{20}),
                                make_plane(2U, 2U, std::byte{30}),
                                make_plane(1U, 1U, std::byte{40})};
    DiagnosticProjectionPolicy policy;
    policy.packed24_rgb_order = DiagnosticRgbOrder::Rgb;
    const auto expanded = ExpandTextureStorageToRgba8(storage, policy);
    Check(expanded.has_value(), "mip fixture base expands");
    if (!expanded)
        return;
    const auto& base = *expanded;
    const auto levels = ExpandDiagnosticMipLevels(storage, policy, base);
    Check(levels.size() == 3U, "mip chain excludes base and reaches one texel");
    if (levels.size() == 3U)
    {
        for (std::size_t index = 0U; index < levels.size(); ++index)
        {
            const auto& level = levels[index];
            Check(level.width == (4U >> index) && level.height == (4U >> index),
                  "mip dimensions halve in source order");
            bool colors_match = true;
            for (std::size_t pixel = 0U; pixel < level.rgba8_pixels.size(); pixel += 4U)
                colors_match = colors_match &&
                    level.rgba8_pixels[pixel] == 20U + index * 10U &&
                    level.rgba8_pixels[pixel + 1U] == 20U + index * 10U &&
                    level.rgba8_pixels[pixel + 2U] == 20U + index * 10U &&
                    level.rgba8_pixels[pixel + 3U] == 255U;
            Check(colors_match, "mip ordered colors are decoded with unchanged policy");
        }
    }
    LevelRenderBridgeLimits limits;
    limits.max_output_bytes = 340U;
    limits.max_texture_pixels = 85U;
    Check(ExpandDiagnosticMipLevels(storage, policy, base, limits).size() == 3U,
          "mip cumulative byte and pixel budgets accept exact full chain");
    limits.max_output_bytes = 320U;
    Check(ExpandDiagnosticMipLevels(storage, policy, base, limits).size() == 1U,
          "mip exact byte budget retains one lower level");
    limits.max_output_bytes = 319U;
    Check(ExpandDiagnosticMipLevels(storage, policy, base, limits).empty(),
          "mip byte budget includes base");
    limits = {};
    limits.max_texture_pixels = 84U;
    Check(ExpandDiagnosticMipLevels(storage, policy, base, limits).size() == 2U,
          "mip cumulative pixel budget retains valid prefix");
    limits.max_texture_pixels = 79U;
    Check(ExpandDiagnosticMipLevels(storage, policy, base, limits).empty(),
          "mip pixel budget includes base");
    limits.max_texture_pixels = 63U;
    Check(ExpandDiagnosticMipLevels(storage, policy, base, limits).empty(),
          "mip over-budget base rejected");
    limits = {};
    limits.max_output_bytes = 0U;
    Check(ExpandDiagnosticMipLevels(storage, policy, base, limits).empty(),
          "mip invalid limits rejected");

    auto bad_base = base;
    bad_base.rgba8_pixels.pop_back();
    Check(ExpandDiagnosticMipLevels(storage, policy, bad_base).empty(),
          "mip non-tight base rejected");
    bad_base = base;
    bad_base.width = 0U;
    Check(ExpandDiagnosticMipLevels(storage, policy, bad_base).empty(),
          "mip zero base dimension rejected");
    bad_base = base;
    bad_base.width = 4U;
    bad_base.height = 16U;
    Check(ExpandDiagnosticMipLevels(storage, policy, bad_base).empty(),
          "mip base shape must match selected primary plane");
    auto bad_policy = policy;
    bad_policy.plane_index = 1U;
    Check(ExpandDiagnosticMipLevels(storage, bad_policy, base).empty(),
          "mip only accepts a primary-plane base");
    bad_policy = policy;
    bad_policy.block_index = 1U;
    Check(ExpandDiagnosticMipLevels(storage, bad_policy, base).empty(),
          "mip missing selected block rejected");
    bad_policy = {};
    Check(ExpandDiagnosticMipLevels(storage, bad_policy, base).empty(),
          "mip lower expansion policy failure stops chain");

    auto partial = storage;
    partial.blocks[0].planes.resize(2U);
    partial.blocks.push_back(storage.blocks[0]);
    Check(ExpandDiagnosticMipLevels(partial, policy, base).size() == 1U,
          "mip missing tail preserves prefix without reading secondary block");
    partial.blocks[0].planes.resize(1U);
    Check(ExpandDiagnosticMipLevels(partial, policy, base).empty(),
          "mip secondary block never supplies missing lower planes");
    bad_policy = policy;
    bad_policy.block_index = 1U;
    Check(ExpandDiagnosticMipLevels(partial, bad_policy, base).size() == 3U,
          "mip honors explicitly chosen secondary block");
    partial.blocks[0].planes.clear();
    Check(ExpandDiagnosticMipLevels(partial, policy, base).empty(),
          "mip missing primary plane rejected");
    partial.blocks.clear();
    Check(ExpandDiagnosticMipLevels(partial, policy, base).empty(),
          "mip missing storage blocks rejected");

    partial = storage;
    partial.blocks[0].planes[2].bytes.pop_back();
    Check(ExpandDiagnosticMipLevels(partial, policy, base).size() == 1U,
          "mip malformed lower plane preserves validated prefix");
    partial = storage;
    partial.blocks[0].planes[1].bytes.clear();
    Check(ExpandDiagnosticMipLevels(partial, policy, base).empty(),
          "mip malformed first lower plane prevents skipping to later planes");
    partial = storage;
    partial.blocks[0].planes[2] = make_plane(1U, 1U, std::byte{50});
    Check(ExpandDiagnosticMipLevels(partial, policy, base).size() == 1U,
          "mip dimension gap stops at first mismatch");
    partial = storage;
    partial.blocks[0].planes[2] = make_plane(4U, 4U, std::byte{50});
    Check(ExpandDiagnosticMipLevels(partial, policy, base).size() == 1U,
          "mip repeated dimensions stop chain");
    partial = storage;
    partial.blocks[0].planes[2].height = 0U;
    Check(ExpandDiagnosticMipLevels(partial, policy, base).size() == 1U,
          "mip zero lower dimension stops chain");
    partial = storage;
    partial.blocks[0].planes[2].element_encoding = TextureTransferElementEncoding::Packed8;
    Check(ExpandDiagnosticMipLevels(partial, policy, base).size() == 1U,
          "mip unsupported lower encoding preserves prefix");
    partial = storage;
    partial.blocks[0].planes = {make_plane(6U, 4U, std::byte{10}),
                                make_plane(3U, 2U, std::byte{20}),
                                make_plane(1U, 1U, std::byte{30})};
    const auto odd_base = ExpandTextureStorageToRgba8(partial, policy);
    Check(odd_base && ExpandDiagnosticMipLevels(partial, policy, *odd_base).size() == 1U,
          "mip odd dimensions stop after valid partial chain");
    partial.blocks[0].planes = {make_plane(8U, 1U, std::byte{10}),
                                make_plane(4U, 1U, std::byte{20})};
    const auto flat_base = ExpandTextureStorageToRgba8(partial, policy);
    Check(flat_base && ExpandDiagnosticMipLevels(partial, policy, *flat_base).empty(),
          "mip dimension below two stops chain");

    for (const bool indexed4 : {false, true})
    {
        TextureStorageIR indexed;
        indexed.width = 8U;
        indexed.height = 8U;
        indexed.sample_encoding = indexed4 ? TextureSampleEncoding::Indexed4
                                           : TextureSampleEncoding::Indexed8;
        indexed.blocks.resize(1U);
        auto& block = indexed.blocks[0];
        block.planes = {make_plane(8U, 8U, std::byte{0}),
                        make_plane(2U, indexed4 ? 1U : 2U, std::byte{0}),
                        make_plane(2U, 2U, std::byte{0}),
                        make_plane(1U, 1U, std::byte{0})};
        for (auto& plane : block.planes)
        {
            plane.element_encoding = indexed4 ? TextureTransferElementEncoding::Packed4
                                               : TextureTransferElementEncoding::Packed8;
            const std::size_t pixels = static_cast<std::size_t>(plane.width) * plane.height;
            plane.bytes.assign(indexed4 ? (pixels + 1U) / 2U : pixels, std::byte{0});
        }
        block.planes[1].element_encoding = TextureTransferElementEncoding::Packed32;
        block.planes[1].bytes.assign(indexed4 ? 8U : 16U, std::byte{0});
        TexturePaletteStorageIR palette;
        palette.width = indexed4 ? 4U : 16U;
        palette.height = indexed4 ? 4U : 16U;
        palette.entries.assign(indexed4 ? 16U : 256U,
                               {std::byte{9}, std::byte{8}, std::byte{7}, std::byte{6}});
        block.palette = std::move(palette);
        DiagnosticProjectionPolicy indexed_policy;
        indexed_policy.indexed_channel_order = DiagnosticChannelOrder::Rgba;
        indexed_policy.indexed_alpha_scale = DiagnosticAlphaScale::Opaque255;
        indexed_policy.indexed8_palette_order = DiagnosticPaletteOrder::Linear;
        indexed_policy.indexed4_nibble_order = DiagnosticNibbleOrder::LowNibbleFirst;
        indexed_policy.indexed_packed32_swizzle = DiagnosticSwizzleOrder::Ps2GsPsmct32;
        const auto indexed_base = ExpandTextureStorageToRgba8(indexed, indexed_policy);
        Check(indexed_base.has_value(), "mip indexed transition fixture base expands");
        if (!indexed_base)
            continue;
        const auto indexed_levels = ExpandDiagnosticMipLevels(indexed, indexed_policy, *indexed_base);
        // Packed4 requires an even texel count. A final 1x1 Packed4 plane
        // is intentionally malformed and must preserve the 4x4, 2x2 prefix.
        const std::size_t expected_levels = indexed4 ? 2U : 3U;
        Check(indexed_levels.size() == expected_levels,
              "mip decoded halves survive direct/upload/direct transfer encoding changes");
        if (indexed_levels.size() == expected_levels)
        {
            auto last_policy = indexed_policy;
            last_policy.plane_index = 3U;
            const auto last = ExpandTextureStorageToRgba8(indexed, last_policy);
            Check(indexed4 ? (!last && last.error().code ==
                                          LevelRenderBridgeErrorCode::MalformedStorage)
                           : (last && *last == indexed_levels.back()),
                  "1x1 terminal plane follows the selected transfer encoding contract");
            const std::vector<std::uint8_t> pixel{9, 8, 7, 255};
            Check(indexed_levels[0].width == 4U && indexed_levels[0].height == 4U &&
                      indexed_levels[1].width == 2U && indexed_levels[1].height == 2U &&
                      indexed_levels.back().rgba8_pixels.size() == (indexed4 ? 16U : 4U) &&
                      std::equal(pixel.begin(), pixel.end(), indexed_levels.back().rgba8_pixels.begin()),
                  "mip transfer transitions preserve projected shape and palette policy");
        }
    }
}

void TestExpandIndexed8()
{
    TextureStorageIR storage;
    storage.width = 2U;
    storage.height = 1U;
    storage.sample_encoding = TextureSampleEncoding::Indexed8;

    TextureStorageBlockIR block;
    TextureStoragePlaneIR plane;
    plane.width = 2U;
    plane.height = 1U;
    plane.element_encoding = TextureTransferElementEncoding::Packed8;
    // Indices 8 and 16 test CSM1 block-1 <-> block-2 swap!
    plane.bytes = {std::byte{8}, std::byte{16}};
    block.planes.push_back(std::move(plane));

    TexturePaletteStorageIR pal;
    pal.width = 16U;
    pal.height = 16U;
    pal.entries.assign(256U, {std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}});
    pal.entries[8U] = {std::byte{11}, std::byte{22}, std::byte{33}, std::byte{0x40}};
    pal.entries[16U] = {std::byte{44}, std::byte{55}, std::byte{66}, std::byte{0x80}};
    block.palette = std::move(pal);
    storage.blocks.push_back(std::move(block));

    // Missing any axis fails closed.
    DiagnosticProjectionPolicy pol{};
    pol.indexed_channel_order = DiagnosticChannelOrder::Rgba;
    pol.indexed_alpha_scale = DiagnosticAlphaScale::Ps2GsDoubleClamped;
    Check(!ExpandTextureStorageToRgba8(storage, pol),
          "Indexed8 rejects unassigned palette_order");

    // Linear + RGBA + Ps2GsDoubleClamped (0x40 -> 0x80, 0x80 -> 0xFF)
    pol.indexed8_palette_order = DiagnosticPaletteOrder::Linear;
    const auto lin = ExpandTextureStorageToRgba8(storage, pol);
    Check(lin.has_value() &&
              lin->rgba8_pixels == std::vector<std::uint8_t>({11, 22, 33, 128, 44, 55, 66, 255}),
          "Indexed8 Linear RGBA Ps2GsDoubleClamped expands accurately");

    // Ps2Csm1BlockSwap swaps 8 <-> 16, BGRA swaps R <-> B, Opaque255 sets alpha=255
    pol.indexed8_palette_order = DiagnosticPaletteOrder::Ps2Csm1BlockSwap;
    pol.indexed_channel_order = DiagnosticChannelOrder::Bgra;
    pol.indexed_alpha_scale = DiagnosticAlphaScale::Opaque255;
    const auto csm = ExpandTextureStorageToRgba8(storage, pol);
    Check(csm.has_value() &&
              csm->rgba8_pixels == std::vector<std::uint8_t>({66, 55, 44, 255, 33, 22, 11, 255}),
          "Indexed8 CSM1 swap + BGRA + Opaque255 expands accurately");

    // Wrong CLUT size rejected.
    storage.blocks[0].palette->entries.pop_back();
    const auto bad_clut = ExpandTextureStorageToRgba8(storage, pol);
    Check(!bad_clut && bad_clut.error().code == LevelRenderBridgeErrorCode::MalformedStorage,
          "Indexed8 rejects non-256 CLUT");
}

void TestExpandIndexed4AndLimits()
{
    TextureStorageIR storage;
    storage.width = 2U;
    storage.height = 1U;
    storage.sample_encoding = TextureSampleEncoding::Indexed4;

    TextureStorageBlockIR block;
    TextureStoragePlaneIR plane;
    plane.width = 2U;
    plane.height = 1U;
    plane.element_encoding = TextureTransferElementEncoding::Packed4;
    // Low nibble = 1, High nibble = 2
    plane.bytes = {std::byte{0x21}};
    block.planes.push_back(std::move(plane));

    TexturePaletteStorageIR pal;
    pal.width = 16U;
    pal.height = 1U;
    pal.entries.assign(16U, {std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}});
    pal.entries[1U] = {std::byte{100}, std::byte{110}, std::byte{120}, std::byte{90}};
    pal.entries[2U] = {std::byte{200}, std::byte{210}, std::byte{220}, std::byte{180}};
    block.palette = std::move(pal);
    storage.blocks.push_back(std::move(block));

    DiagnosticProjectionPolicy pol{};
    pol.indexed_channel_order = DiagnosticChannelOrder::Rgba;
    pol.indexed_alpha_scale = DiagnosticAlphaScale::Verbatim8Bit;
    Check(!ExpandTextureStorageToRgba8(storage, pol),
          "Indexed4 rejects unassigned nibble_order");

    pol.indexed4_nibble_order = DiagnosticNibbleOrder::LowNibbleFirst;
    const auto low = ExpandTextureStorageToRgba8(storage, pol);
    Check(low.has_value() &&
              low->rgba8_pixels ==
                  std::vector<std::uint8_t>({100, 110, 120, 90, 200, 210, 220, 180}),
          "Indexed4 LowNibbleFirst expands accurately");

    pol.indexed4_nibble_order = DiagnosticNibbleOrder::HighNibbleFirst;
    const auto high = ExpandTextureStorageToRgba8(storage, pol);
    Check(high.has_value() &&
              high->rgba8_pixels ==
                  std::vector<std::uint8_t>({200, 210, 220, 180, 100, 110, 120, 90}),
          "Indexed4 HighNibbleFirst expands accurately");

    // Pixel and byte limits enforced.
    LevelRenderBridgeLimits tight_px{};
    tight_px.max_texture_pixels = 1U;
    const auto px_lim = ExpandTextureStorageToRgba8(storage, pol, tight_px);
    Check(!px_lim && px_lim.error().code == LevelRenderBridgeErrorCode::LimitExceeded,
          "enforces max_texture_pixels");

    LevelRenderBridgeLimits tight_bytes{};
    tight_bytes.max_output_bytes = 4U;
    const auto byte_lim = ExpandTextureStorageToRgba8(storage, pol, tight_bytes);
    Check(!byte_lim && byte_lim.error().code == LevelRenderBridgeErrorCode::LimitExceeded,
          "enforces max_output_bytes on texture expansion");

    // Unsupported encoding fails closed.
    storage.sample_encoding = TextureSampleEncoding::Packed32;
    const auto unsup = ExpandTextureStorageToRgba8(storage, pol);
    Check(!unsup && unsup.error().code == LevelRenderBridgeErrorCode::UnsupportedEncoding,
          "rejects unsupported encoding combination");
}

void AppendLe32(std::vector<std::byte>& out, const std::uint32_t value)
{
    for (unsigned shift = 0U; shift < 32U; shift += 8U)
        out.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
}

std::vector<std::byte> MakeSyntheticHog(
    const std::vector<std::pair<std::string, std::vector<std::byte>>>& members)
{
    const auto count = static_cast<std::uint32_t>(members.size());
    constexpr std::uint32_t kOffsetsOffset = 0x14U;
    const std::uint32_t names_offset = kOffsetsOffset + (count + 1U) * 4U;

    std::vector<std::byte> name_table;
    for (const auto& [name, payload] : members)
    {
        (void)payload;
        for (const char ch : name)
            name_table.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
        name_table.push_back(std::byte{0});
    }
    while ((names_offset + name_table.size()) % 16U != 0U)
        name_table.push_back(std::byte{0});

    const auto data_offset = static_cast<std::uint32_t>(names_offset + name_table.size());
    std::vector<std::byte> out;
    AppendLe32(out, 0x4052673DU);
    AppendLe32(out, count);
    AppendLe32(out, kOffsetsOffset);
    AppendLe32(out, names_offset);
    AppendLe32(out, data_offset);
    std::uint32_t cursor = 0U;
    AppendLe32(out, cursor);
    for (const auto& [name, payload] : members)
    {
        (void)name;
        cursor += static_cast<std::uint32_t>(payload.size());
        AppendLe32(out, cursor);
    }
    out.insert(out.end(), name_table.begin(), name_table.end());
    for (const auto& [name, payload] : members)
    {
        (void)name;
        out.insert(out.end(), payload.begin(), payload.end());
    }
    return out;
}

void TestOutOfRangeEnumsAndTextureStoreLookup()
{
    // 1. Out-of-range enum values rejected for Packed24, Indexed8, Indexed4.
    {
        TextureStorageIR p24;
        p24.width = 1U;
        p24.height = 1U;
        p24.sample_encoding = TextureSampleEncoding::Packed24;
        TextureStorageBlockIR blk;
        TextureStoragePlaneIR pl;
        pl.width = 1U;
        pl.height = 1U;
        pl.element_encoding = TextureTransferElementEncoding::Packed24;
        pl.bytes = {std::byte{1}, std::byte{2}, std::byte{3}};
        blk.planes.push_back(std::move(pl));
        p24.blocks.push_back(std::move(blk));

        DiagnosticProjectionPolicy bad{};
        bad.packed24_rgb_order = static_cast<DiagnosticRgbOrder>(99U);
        const auto res = ExpandTextureStorageToRgba8(p24, bad);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::InvalidPolicy,
              "Packed24 rejects out-of-range rgb_order enum");
    }

    {
        TextureStorageIR idx8;
        idx8.width = 1U;
        idx8.height = 1U;
        idx8.sample_encoding = TextureSampleEncoding::Indexed8;
        TextureStorageBlockIR blk;
        TextureStoragePlaneIR pl;
        pl.width = 1U;
        pl.height = 1U;
        pl.element_encoding = TextureTransferElementEncoding::Packed8;
        pl.bytes = {std::byte{0}};
        blk.planes.push_back(std::move(pl));
        TexturePaletteStorageIR pal;
        pal.width = 16U;
        pal.height = 16U;
        pal.entries.assign(256U, {std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}});
        blk.palette = std::move(pal);
        idx8.blocks.push_back(std::move(blk));

        DiagnosticProjectionPolicy bad_ch{};
        bad_ch.indexed_channel_order = static_cast<DiagnosticChannelOrder>(99U);
        bad_ch.indexed_alpha_scale = DiagnosticAlphaScale::Verbatim8Bit;
        bad_ch.indexed8_palette_order = DiagnosticPaletteOrder::Linear;
        Check(!ExpandTextureStorageToRgba8(idx8, bad_ch) &&
                  ExpandTextureStorageToRgba8(idx8, bad_ch).error().code ==
                      LevelRenderBridgeErrorCode::InvalidPolicy,
              "Indexed8 rejects out-of-range channel_order enum");

        DiagnosticProjectionPolicy bad_a{};
        bad_a.indexed_channel_order = DiagnosticChannelOrder::Rgba;
        bad_a.indexed_alpha_scale = static_cast<DiagnosticAlphaScale>(99U);
        bad_a.indexed8_palette_order = DiagnosticPaletteOrder::Linear;
        Check(!ExpandTextureStorageToRgba8(idx8, bad_a) &&
                  ExpandTextureStorageToRgba8(idx8, bad_a).error().code ==
                      LevelRenderBridgeErrorCode::InvalidPolicy,
              "Indexed8 rejects out-of-range alpha_scale enum");

        DiagnosticProjectionPolicy bad_p{};
        bad_p.indexed_channel_order = DiagnosticChannelOrder::Rgba;
        bad_p.indexed_alpha_scale = DiagnosticAlphaScale::Verbatim8Bit;
        bad_p.indexed8_palette_order = static_cast<DiagnosticPaletteOrder>(99U);
        Check(!ExpandTextureStorageToRgba8(idx8, bad_p) &&
                  ExpandTextureStorageToRgba8(idx8, bad_p).error().code ==
                      LevelRenderBridgeErrorCode::InvalidPolicy,
              "Indexed8 rejects out-of-range palette_order enum");
    }

    {
        TextureStorageIR idx4;
        idx4.width = 2U;
        idx4.height = 1U;
        idx4.sample_encoding = TextureSampleEncoding::Indexed4;
        TextureStorageBlockIR blk;
        TextureStoragePlaneIR pl;
        pl.width = 2U;
        pl.height = 1U;
        pl.element_encoding = TextureTransferElementEncoding::Packed4;
        pl.bytes = {std::byte{0x10}};
        blk.planes.push_back(std::move(pl));
        TexturePaletteStorageIR pal;
        pal.width = 16U;
        pal.height = 1U;
        pal.entries.assign(16U, {std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}});
        blk.palette = std::move(pal);
        idx4.blocks.push_back(std::move(blk));

        DiagnosticProjectionPolicy bad_nib{};
        bad_nib.indexed_channel_order = DiagnosticChannelOrder::Rgba;
        bad_nib.indexed_alpha_scale = DiagnosticAlphaScale::Verbatim8Bit;
        bad_nib.indexed4_nibble_order = static_cast<DiagnosticNibbleOrder>(99U);
        Check(!ExpandTextureStorageToRgba8(idx4, bad_nib) &&
                  ExpandTextureStorageToRgba8(idx4, bad_nib).error().code ==
                      LevelRenderBridgeErrorCode::InvalidPolicy,
              "Indexed4 rejects out-of-range nibble_order enum");
    }

    // 2. Real non-null LevelTextureStore lookup (valid matches + missing/invalid policy).
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() /
        ("omega-level-render-bridge-store-" + std::to_string(stamp));
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / "GAMEDATA" / "SYNTH", ec);
    Check(!ec, "created synthetic store root");
    if (ec)
        return;

    auto write_text = [](const std::filesystem::path& p, const std::string_view s) {
        std::ofstream f(p, std::ios::binary);
        f.write(s.data(), static_cast<std::streamsize>(s.size()));
        return f.good();
    };
    auto write_bytes = [](const std::filesystem::path& p, const std::vector<std::byte>& b) {
        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
        return f.good();
    };

    const bool wrote_root =
        write_text(root / "SYSTEM.CNF",
                   "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n") &&
        write_text(root / "SCUS_972.64", "synthetic") &&
        write_bytes(root / "GAMEDATA" / "SYNTH" / "TEX.HOG",
                    MakeSyntheticHog({
                        {"ALPHA.TDX", {std::byte{1}}},
                        {"BETA.TDX", {std::byte{2}}},
                    }));
    Check(wrote_root, "wrote synthetic GameDataService root");

    const auto service = GameDataService::Open({.root = root});
    Check(service.has_value(), "opened synthetic GameDataService");
    if (service)
    {
        LevelManifestIR manifest;
        manifest.texture_sources.push_back(
            SourceLocator{.game_path = "gamedata/synth/tex.hog", .hog_entries = {}});
        const auto store = LevelTextureStore::Open(*service, manifest);
        Check(store.has_value() && store->size() == 2U, "opened synthetic LevelTextureStore");
        if (store)
        {
            VumVisualGeometryIR geom;
            geom.meshes.push_back(MakeValidTriangleMesh(0.0F));
            geom.meshes.push_back(MakeValidTriangleMesh(5.0F));
            MaterialCatalogIR catalog;
            catalog.names = {"ALPHA.TDX", "BETA"};

            // Missing policy fails closed.
            const auto missing_pol =
                BuildLevelRenderMeshes(geom, &catalog, &*store, std::nullopt);
            Check(!missing_pol &&
                      missing_pol.error().code == LevelRenderBridgeErrorCode::InvalidPolicy,
                  "non-null LevelTextureStore rejects missing lookup_policy");

            // Corrupted enum fails closed.
            const auto invalid_pol = BuildLevelRenderMeshes(
                geom, &catalog, &*store, static_cast<LevelTextureNameCandidatePolicy>(99U));
            Check(!invalid_pol &&
                      invalid_pol.error().code == LevelRenderBridgeErrorCode::InvalidPolicy,
                  "non-null LevelTextureStore rejects out-of-range lookup_policy enum");

            // Exact policy matches ALPHA.TDX (index 0) and leaves stem-only BETA unmatched.
            const auto exact = BuildLevelRenderMeshes(
                geom, &catalog, &*store,
                LevelTextureNameCandidatePolicy::NormalizedExactTerminalMember);
            Check(exact.has_value() && exact->size() == 2U, "exact store lookup succeeds");
            if (exact && exact->size() == 2U)
            {
                Check((*exact)[0].texture_index == std::optional<std::size_t>{0U},
                      "exact policy matches ALPHA.TDX to index 0");
                Check(!(*exact)[1].texture_index.has_value(),
                      "exact policy does not match extensionless BETA");
            }

            // Extension-elision policy matches BOTH ALPHA.TDX (0) and BETA (1).
            const auto elided = BuildLevelRenderMeshes(
                geom, &catalog, &*store,
                LevelTextureNameCandidatePolicy::NormalizedExactThenOneTerminalExtensionElision);
            Check(elided.has_value() && elided->size() == 2U, "elided store lookup succeeds");
            if (elided && elided->size() == 2U)
            {
                Check((*elided)[0].texture_index == std::optional<std::size_t>{0U} &&
                          (*elided)[1].texture_index == std::optional<std::size_t>{1U},
                      "extension-elision policy matches both ALPHA.TDX and BETA");
            }

            // Multi-cell BuildLevelVisualPreviewBatch: 3 cells (2 non-empty + 1 empty),
            // cumulative budgets, exact identity-free accounting, and fail-closed guards.
            {
                VumVisualGeometryIR cell0;
                cell0.meshes.push_back(MakeValidTriangleMesh(0.0F));
                cell0.meshes.push_back(MakeValidTriangleMesh(1.0F));
                VumVisualGeometryIR cell1_empty;
                VumVisualGeometryIR cell2;
                cell2.meshes.push_back(MakeValidTriangleMesh(2.0F));

                MaterialCatalogIR cat0;
                cat0.names = {"ALPHA.TDX", "MISSING.TDX"};
                MaterialCatalogIR cat1_empty;
                MaterialCatalogIR cat2;
                cat2.names = {"BETA"};

                const std::array<VumVisualGeometryIR, 3U> cells{cell0, cell1_empty, cell2};
                const std::array<MaterialCatalogIR, 3U> cats{cat0, cat1_empty, cat2};

                const auto batch = omega::content::BuildLevelVisualPreviewBatch(cells, cats,
                    &*store,
                    LevelTextureNameCandidatePolicy::NormalizedExactThenOneTerminalExtensionElision);
                Check(batch.has_value(), "BuildLevelVisualPreviewBatch succeeds across 3 cells");
                if (batch)
                {
                    Check(batch->meshes.size() == 3U &&
                              batch->accounting.cells_processed == 3U &&
                              batch->accounting.meshes_emitted == 3U &&
                              batch->accounting.matched_texture_meshes == 2U &&
                              batch->accounting.untextured_meshes == 1U &&
                              batch->accounting.skipped_empty_cells == 1U,
                        "multi-cell preview batch reports exact aggregate accounting");
                    Check(batch->meshes[0].texture_index == std::optional<std::size_t>{0U} &&
                              !batch->meshes[1].texture_index.has_value() &&
                              batch->meshes[2].texture_index == std::optional<std::size_t>{1U},
                        "multi-cell preview batch preserves per-cell material lookup indices");
                }

                // Cumulative mesh limit (2 < 3 across cells) rejects with LimitExceeded.
                LevelRenderBridgeLimits tight{};
                tight.max_meshes = 2U;
                const auto over_meshes = omega::content::BuildLevelVisualPreviewBatch(
                    cells, cats, &*store,
                    LevelTextureNameCandidatePolicy::NormalizedExactTerminalMember, tight);
                Check(!over_meshes &&
                          over_meshes.error().code == LevelRenderBridgeErrorCode::LimitExceeded,
                    "multi-cell preview batch enforces cumulative max_meshes across cells");

                // Mismatched catalog span count (non-empty and != cells.size()) fails closed.
                const std::array<MaterialCatalogIR, 2U> wrong_cats{cat0, cat1_empty};
                const auto bad_cats = omega::content::BuildLevelVisualPreviewBatch(
                    cells, wrong_cats, nullptr, std::nullopt);
                Check(!bad_cats &&
                          bad_cats.error().code == LevelRenderBridgeErrorCode::InvalidConfiguration,
                    "mismatched cell_material_catalogs count fails closed");

                // Empty catalog span succeeds with all meshes untextured.
                const auto no_cats = omega::content::BuildLevelVisualPreviewBatch(
                    cells, {}, nullptr, std::nullopt);
                Check(no_cats.has_value() && no_cats->accounting.meshes_emitted == 3U &&
                          no_cats->accounting.matched_texture_meshes == 0U &&
                          no_cats->accounting.untextured_meshes == 3U &&
                          no_cats->accounting.skipped_empty_cells == 1U,
                    "multi-cell preview batch with empty catalogs emits all untextured meshes");

                // Out-of-range lookup policy fails closed.
                const auto bad_pol = omega::content::BuildLevelVisualPreviewBatch(
                    cells, cats, &*store, static_cast<LevelTextureNameCandidatePolicy>(99U));
                Check(!bad_pol && bad_pol.error().code == LevelRenderBridgeErrorCode::InvalidPolicy,
                    "multi-cell preview batch rejects out-of-range lookup_policy enum");
            }
        }
    }

    std::filesystem::remove_all(root, ec);
}

void TestMaterialIndexResolutionAndCache()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() /
        ("omega-level-render-bridge-matidx-" + std::to_string(stamp));
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / "GAMEDATA" / "SYNTH", ec);
    Check(!ec, "created synthetic matidx store root");
    if (ec)
        return;

    auto write_text = [](const std::filesystem::path& p, const std::string_view s) {
        std::ofstream f(p, std::ios::binary);
        f.write(s.data(), static_cast<std::streamsize>(s.size()));
        return f.good();
    };
    auto write_bytes = [](const std::filesystem::path& p, const std::vector<std::byte>& b) {
        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
        return f.good();
    };

    const bool wrote_root =
        write_text(root / "SYSTEM.CNF",
                   "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n") &&
        write_text(root / "SCUS_972.64", "synthetic") &&
        write_bytes(root / "GAMEDATA" / "SYNTH" / "TEX.HOG",
                    MakeSyntheticHog({
                        {"ALPHA.TDX", {std::byte{1}}},
                        {"BETA.TDX", {std::byte{2}}},
                        {"DUP.TDX", {std::byte{3}}},
                    })) &&
        write_bytes(root / "GAMEDATA" / "SYNTH" / "MAPTEX.HOG",
                    MakeSyntheticHog({
                        {"DUP.TDX", {std::byte{4}}},
                    }));
    Check(wrote_root, "wrote synthetic matidx GameDataService root");

    const auto service = GameDataService::Open({.root = root});
    Check(service.has_value(), "opened synthetic matidx GameDataService");
    if (service)
    {
        LevelManifestIR manifest;
        manifest.texture_sources.push_back(
            SourceLocator{.game_path = "gamedata/synth/tex.hog", .hog_entries = {}});
        manifest.texture_sources.push_back(
            SourceLocator{.game_path = "gamedata/synth/maptex.hog", .hog_entries = {}});
        const auto store = LevelTextureStore::Open(*service, manifest);
        Check(store.has_value() && store->size() == 4U,
              "opened synthetic matidx LevelTextureStore with 4 locators");
        if (store)
        {
            // Determine exact store indices for ALPHA.TDX and BETA.TDX (sorted by SourceLocator).
            std::optional<std::size_t> alpha_idx;
            std::optional<std::size_t> beta_idx;
            for (std::size_t i = 0U; i < store->size(); ++i)
            {
                const auto name = store->TerminalMemberNameAt(i);
                if (name && *name == "ALPHA.TDX")
                    alpha_idx = i;
                if (name && *name == "BETA.TDX")
                    beta_idx = i;
            }
            Check(alpha_idx.has_value() && beta_idx.has_value(),
                  "located ALPHA.TDX and BETA.TDX store indices");

            // Catalog where positional names[mesh_index] intentionally disagrees with
            // materials[material_index].name_indices[0].
            MaterialCatalogIR catalog;
            catalog.names = {
                "UNRELATED_LONG_NAME_PLACEHOLDER.TDX",
                "BETA",
                "ALPHA.TDX",
                "DUP.TDX",
            };
            catalog.materials = {
                MaterialCatalogEntryIR{.name_indices = {2U, 0U, 0U}, .name_count = 1U}, // -> ALPHA.TDX
                MaterialCatalogEntryIR{.name_indices = {1U, 2U, 0U}, .name_count = 2U}, // -> BETA
                MaterialCatalogEntryIR{.name_indices = {0U, 0U, 0U}, .name_count = 0U}, // empty
                MaterialCatalogEntryIR{.name_indices = {99U, 0U, 0U}, .name_count = 1U}, // oob name
                MaterialCatalogEntryIR{.name_indices = {3U, 0U, 0U}, .name_count = 1U}, // ambiguous DUP
            };

            VumVisualGeometryIR geom;
            auto m0 = MakeValidTriangleMesh(0.0F);
            m0.material_index = 1U; // -> BETA (extension elision)
            auto m1 = MakeValidTriangleMesh(1.0F);
            m1.material_index = 0U; // -> ALPHA.TDX
            auto m2 = MakeValidTriangleMesh(2.0F);
            m2.material_index = 99U; // out-of-range: must NOT fall back to names[2] ("ALPHA.TDX")!
            auto m3 = MakeValidTriangleMesh(3.0F);
            m3.material_index = 2U; // name_count == 0 -> unmatched
            auto m4 = MakeValidTriangleMesh(4.0F);
            m4.material_index = 3U; // oob name_indices[0] -> unmatched
            auto m5 = MakeValidTriangleMesh(5.0F);
            m5.material_index = 1U; // repeat BETA -> cache hit
            auto m6 = MakeValidTriangleMesh(6.0F);
            m6.material_index = 4U; // ambiguous DUP.TDX -> unmatched
            auto m7 = MakeValidTriangleMesh(7.0F);
            m7.material_index = 4U; // repeat ambiguous DUP.TDX -> cached unmatched
            geom.meshes = {m0, m1, m2, m3, m4, m5, m6, m7};

            constexpr auto kPolicy =
                LevelTextureNameCandidatePolicy::NormalizedExactThenOneTerminalExtensionElision;
            const auto built = BuildLevelRenderMeshes(geom, &catalog, &*store, kPolicy);
            Check(built.has_value() && built->size() == 8U,
                  "BuildLevelRenderMeshes resolves material_index candidates cleanly");
            if (built && built->size() == 8U)
            {
                Check((*built)[0].material_name == "BETA" &&
                          (*built)[0].texture_index == beta_idx,
                      "mesh 0 material_index=1 resolves BETA via materials[1].name_indices[0]");
                Check((*built)[1].material_name == "ALPHA.TDX" &&
                          (*built)[1].texture_index == alpha_idx,
                      "mesh 1 material_index=0 resolves ALPHA.TDX via materials[0].name_indices[0]");
                Check((*built)[2].material_name.empty() &&
                          !(*built)[2].texture_index.has_value(),
                      "mesh 2 out-of-range material_index fails soft without misbinding names[2]");
                Check((*built)[3].material_name.empty() &&
                          !(*built)[3].texture_index.has_value(),
                      "mesh 3 zero name_count material fails soft to unmatched");
                Check((*built)[4].material_name.empty() &&
                          !(*built)[4].texture_index.has_value(),
                      "mesh 4 out-of-range name_indices[0] fails soft to unmatched");
                Check((*built)[5].material_name == "BETA" &&
                          (*built)[5].texture_index == beta_idx,
                      "mesh 5 repeated material_index hits cache with exact store index");
                Check((*built)[6].material_name == "DUP.TDX" &&
                          !(*built)[6].texture_index.has_value() &&
                          (*built)[7].material_name == "DUP.TDX" &&
                          !(*built)[7].texture_index.has_value(),
                      "ambiguous DUP.TDX across two HOG sources stays unmatched on miss and cache hit");
            }

            // BuildLevelVisualPreviewBatch with material_index + legacy nullopt cell.
            VumVisualGeometryIR legacy_cell;
            legacy_cell.meshes.push_back(MakeValidTriangleMesh(10.0F)); // material_index == nullopt
            MaterialCatalogIR legacy_cat;
            legacy_cat.names = {"ALPHA.TDX"};

            const std::array<VumVisualGeometryIR, 2U> cells{geom, legacy_cell};
            const std::array<MaterialCatalogIR, 2U> cats{catalog, legacy_cat};
            const auto preview =
                BuildLevelVisualPreviewBatch(cells, cats, &*store, kPolicy);
            Check(preview.has_value() && preview->meshes.size() == 9U,
                  "BuildLevelVisualPreviewBatch resolves material_index and legacy fallback cells");
            if (preview && preview->meshes.size() == 9U)
            {
                Check(preview->accounting.cells_processed == 2U &&
                          preview->accounting.meshes_emitted == 9U &&
                          preview->accounting.matched_texture_meshes == 4U &&
                          preview->accounting.untextured_meshes == 5U &&
                          preview->accounting.skipped_empty_cells == 0U,
                      "preview batch accounting matches 4 matched + 5 untextured meshes");
                Check(preview->meshes[0].texture_index == beta_idx &&
                          preview->meshes[1].texture_index == alpha_idx &&
                          preview->meshes[2].material_name.empty() &&
                          !preview->meshes[2].texture_index.has_value() &&
                          preview->meshes[5].texture_index == beta_idx &&
                          preview->meshes[8].material_name == "ALPHA.TDX" &&
                          preview->meshes[8].texture_index == alpha_idx,
                      "preview batch preserves material_index bindings and legacy positional fallback");
            }

            // Secondary reflection texture resolution (`mat.name_indices[1]`) when
            // `has_additive_reflection_pass` is true and `mat.name_count == 2U` (excluding 3-name
            // [2, 12, 14] detail/emboss materials).
            {
                MaterialCatalogIR refl_catalog = catalog;
                refl_catalog.materials.push_back(
                    MaterialCatalogEntryIR{.name_indices = {1U, 2U, 2U}, .name_count = 3U});

                VumVisualGeometryIR refl_geom;
                auto rm0 = MakeValidTriangleMesh(0.0F);
                rm0.material_index = 1U; // materials[1] = {1 ("BETA"), 2 ("ALPHA.TDX")} (count=2)
                rm0.blend_hint = VumBlendHint::AlphaBlend;
                rm0.gs_fixed_alpha = std::uint8_t{64U};
                rm0.has_additive_reflection_pass = true;
                rm0.reflection_fix_alpha = 32U;

                auto rm1 = MakeValidTriangleMesh(1.0F);
                rm1.material_index = 1U; // same 2-name material, but no reflection pass
                rm1.has_additive_reflection_pass = false;

                auto rm2 = MakeValidTriangleMesh(2.0F);
                rm2.material_index = 0U; // materials[0] has name_count == 1 -> no name_indices[1]
                rm2.has_additive_reflection_pass = true;
                rm2.reflection_fix_alpha = 48U;

                auto rm3 = MakeValidTriangleMesh(3.0F);
                rm3.material_index = 5U; // materials[5] has name_count == 3 -> excluded
                rm3.has_additive_reflection_pass = true;
                rm3.reflection_fix_alpha = 64U;

                refl_geom.meshes = {rm0, rm1, rm2, rm3};
                const auto refl_built =
                    BuildLevelRenderMeshes(refl_geom, &refl_catalog, &*store, kPolicy);
                Check(refl_built.has_value() && refl_built->size() == 4U,
                      "BuildLevelRenderMeshes resolves secondary reflection texture indices");
                if (refl_built && refl_built->size() == 4U)
                {
                    Check((*refl_built)[0].texture_index == beta_idx &&
                              (*refl_built)[0].reflection_texture_index == alpha_idx &&
                              (*refl_built)[0].gs_fixed_alpha ==
                                  std::optional<std::uint8_t>{std::uint8_t{64U}} &&
                              (*refl_built)[0].has_additive_reflection_pass &&
                              (*refl_built)[0].reflection_fix_alpha == 32U,
                          "2-layer reflection mesh resolves primary BETA and reflection ALPHA.TDX");
                    Check((*refl_built)[1].texture_index == beta_idx &&
                              !(*refl_built)[1].reflection_texture_index.has_value() &&
                              !(*refl_built)[1].has_additive_reflection_pass,
                          "non-reflection mesh leaves reflection_texture_index unset");
                    Check((*refl_built)[2].texture_index == alpha_idx &&
                              !(*refl_built)[2].reflection_texture_index.has_value() &&
                              (*refl_built)[2].has_additive_reflection_pass &&
                              (*refl_built)[2].reflection_fix_alpha == 48U,
                          "1-name material with reflection flag fails soft on reflection_texture_index");
                    Check((*refl_built)[3].texture_index == beta_idx &&
                              !(*refl_built)[3].reflection_texture_index.has_value() &&
                              (*refl_built)[3].has_additive_reflection_pass,
                          "3-name [2,12,14] detail material excludes reflection_texture_index");
                }

                const std::array<VumVisualGeometryIR, 1U> refl_cells{refl_geom};
                const std::array<MaterialCatalogIR, 1U> refl_cats{refl_catalog};
                const auto refl_batch =
                    BuildLevelVisualPreviewBatch(refl_cells, refl_cats, &*store, kPolicy);
                Check(refl_batch.has_value() && refl_batch->meshes.size() == 4U &&
                          refl_batch->meshes[0].texture_index == beta_idx &&
                          refl_batch->meshes[0].reflection_texture_index == alpha_idx &&
                          !refl_batch->meshes[0].has_micro_detail_pass &&
                          refl_batch->meshes[0].micro_detail_add_texture_name.empty() &&
                          !refl_batch->meshes[0].micro_detail_add_fix_alpha.has_value() &&
                          refl_batch->meshes[0].micro_detail_sub_texture_name.empty() &&
                          !refl_batch->meshes[0].micro_detail_sub_fix_alpha.has_value() &&
                          refl_batch->meshes[0].gs_fixed_alpha ==
                              std::optional<std::uint8_t>{std::uint8_t{64U}} &&
                          !refl_batch->meshes[1].reflection_texture_index.has_value() &&
                          !refl_batch->meshes[2].reflection_texture_index.has_value() &&
                          !refl_batch->meshes[3].reflection_texture_index.has_value(),
                      "BuildLevelVisualPreviewBatch propagates fixed-alpha and 2-name reflection_texture_index");

                // 3-layer [2, 12, 14] (+0x68 / -0x62) road micro-detail texture & FIX-alpha resolution
                // strictly when src.has_micro_detail_pass && mat.name_count == 3U.
                MaterialCatalogIR micro_catalog = catalog;
                // materials[5]: 3-layer {1 ("BETA"), 2 ("ALPHA.TDX"), 1 ("BETA")}
                micro_catalog.materials.push_back(
                    MaterialCatalogEntryIR{.name_indices = {1U, 2U, 1U}, .name_count = 3U});

                VumVisualGeometryIR micro_geom;
                auto mm0 = MakeValidTriangleMesh(0.0F);
                mm0.material_index = 5U; // name_count == 3U
                mm0.has_micro_detail_pass = true;
                mm0.micro_detail_add_fix_alpha = static_cast<std::uint8_t>(48U);
                mm0.micro_detail_sub_fix_alpha = static_cast<std::uint8_t>(72U);

                auto mm1 = MakeValidTriangleMesh(1.0F);
                mm1.material_index = 1U; // name_count == 2U -> must NOT resolve micro-detail
                mm1.has_micro_detail_pass = true;
                mm1.micro_detail_add_fix_alpha = static_cast<std::uint8_t>(48U);
                mm1.micro_detail_sub_fix_alpha = static_cast<std::uint8_t>(72U);

                auto mm2 = MakeValidTriangleMesh(2.0F);
                mm2.material_index = 5U; // name_count == 3U, but has_micro_detail_pass == false
                mm2.has_micro_detail_pass = false;

                micro_geom.meshes = {mm0, mm1, mm2};
                const auto micro_built =
                    BuildLevelRenderMeshes(micro_geom, &micro_catalog, &*store, kPolicy);
                Check(micro_built.has_value() && micro_built->size() == 3U,
                      "BuildLevelRenderMeshes builds 3-layer micro-detail and non-interfering meshes");
                if (micro_built && micro_built->size() == 3U)
                {
                    Check((*micro_built)[0].texture_index == beta_idx &&
                              !(*micro_built)[0].has_additive_reflection_pass &&
                              !(*micro_built)[0].reflection_texture_index.has_value() &&
                              (*micro_built)[0].has_micro_detail_pass &&
                              (*micro_built)[0].micro_detail_add_texture_name == "ALPHA.TDX" &&
                              (*micro_built)[0].micro_detail_add_fix_alpha ==
                                  std::optional<std::uint8_t>{static_cast<std::uint8_t>(48U)} &&
                              (*micro_built)[0].micro_detail_add_texture_index == alpha_idx &&
                              (*micro_built)[0].micro_detail_sub_texture_name == "BETA" &&
                              (*micro_built)[0].micro_detail_sub_fix_alpha ==
                                  std::optional<std::uint8_t>{static_cast<std::uint8_t>(72U)} &&
                              (*micro_built)[0].micro_detail_sub_texture_index == beta_idx,
                          "3-layer [2,12,14] mesh resolves +0x68/-0x62 names, store indices, and FIX alphas");
                    Check(!(*micro_built)[1].has_micro_detail_pass &&
                              (*micro_built)[1].micro_detail_add_texture_name.empty() &&
                              !(*micro_built)[1].micro_detail_add_fix_alpha.has_value() &&
                              !(*micro_built)[1].micro_detail_add_texture_index.has_value() &&
                              (*micro_built)[1].micro_detail_sub_texture_name.empty() &&
                              !(*micro_built)[1].micro_detail_sub_fix_alpha.has_value() &&
                              !(*micro_built)[1].micro_detail_sub_texture_index.has_value(),
                          "2-name material with micro-detail flag leaves micro-detail fields empty");
                    Check(!(*micro_built)[2].has_micro_detail_pass &&
                              (*micro_built)[2].micro_detail_add_texture_name.empty() &&
                              !(*micro_built)[2].micro_detail_add_fix_alpha.has_value() &&
                              (*micro_built)[2].micro_detail_sub_texture_name.empty() &&
                              !(*micro_built)[2].micro_detail_sub_fix_alpha.has_value(),
                          "3-name material without has_micro_detail_pass leaves micro-detail fields empty");
                }

                // Also verify catalog-only (no texture store) and BuildLevelVisualPreviewBatch + byte budget.
                const auto micro_no_store = BuildLevelRenderMeshes(micro_geom, &micro_catalog);
                Check(micro_no_store.has_value() && micro_no_store->size() == 3U &&
                          (*micro_no_store)[0].has_micro_detail_pass &&
                          (*micro_no_store)[0].micro_detail_add_texture_name == "ALPHA.TDX" &&
                          (*micro_no_store)[0].micro_detail_sub_texture_name == "BETA" &&
                          !(*micro_no_store)[0].micro_detail_add_texture_index.has_value() &&
                          !(*micro_no_store)[0].micro_detail_sub_texture_index.has_value(),
                      "catalog-only BuildLevelRenderMeshes retains micro-detail names and alphas without store");

                VumVisualGeometryIR one_micro_cell;
                one_micro_cell.meshes = {mm0};
                const std::uint64_t exact_micro_bytes =
                    sizeof(OwnedTexturedMeshGeometry) +
                    3U * sizeof(Float3IR) +
                    3U * sizeof(std::array<float, 2>) +
                    3U * sizeof(Float3IR) +
                    3U * sizeof(std::uint32_t) +
                    std::string_view("BETA").size() +
                    std::string_view("ALPHA.TDX").size() +
                    std::string_view("BETA").size();
                LevelRenderBridgeLimits micro_exact_limits{};
                micro_exact_limits.max_output_bytes = exact_micro_bytes;
                const std::array<VumVisualGeometryIR, 1U> micro_cells{one_micro_cell};
                const std::array<MaterialCatalogIR, 1U> micro_cats{micro_catalog};
                const auto micro_batch_ok = BuildLevelVisualPreviewBatch(
                    micro_cells, micro_cats, &*store, kPolicy, micro_exact_limits);
                Check(micro_batch_ok.has_value() && micro_batch_ok->meshes.size() == 1U &&
                          micro_batch_ok->meshes[0].micro_detail_add_texture_index == alpha_idx &&
                          micro_batch_ok->meshes[0].micro_detail_sub_texture_index == beta_idx,
                      "BuildLevelVisualPreviewBatch resolves micro-detail textures under exact byte budget");

                LevelRenderBridgeLimits micro_below = micro_exact_limits;
                micro_below.max_output_bytes = exact_micro_bytes - 1U;
                const auto micro_batch_fail = BuildLevelVisualPreviewBatch(
                    micro_cells, micro_cats, &*store, kPolicy, micro_below);
                Check(!micro_batch_fail &&
                          micro_batch_fail.error().code == LevelRenderBridgeErrorCode::LimitExceeded,
                      "BuildLevelVisualPreviewBatch preflight accounts micro-detail string bytes");
            }

            // Preflight max_output_bytes in BuildLevelVisualPreviewBatch accounts the resolved
            // material_index name length ("BETA" = 4B), NOT names[0] (35B), plus vertex colors.
            {
                VumVisualGeometryIR single_cell;
                single_cell.meshes.push_back(m0); // 3 verts, 3 colors, 3 indices, material_index=1 -> "BETA" (4B)
                const std::uint64_t exact_bytes =
                    sizeof(OwnedTexturedMeshGeometry) +
                    3U * sizeof(Float3IR) +
                    3U * sizeof(std::array<float, 2>) +
                    3U * sizeof(Float3IR) +
                    3U * sizeof(std::uint32_t) +
                    std::string_view("BETA").size();
                LevelRenderBridgeLimits exact_limits{};
                exact_limits.max_output_bytes = exact_bytes;
                const std::array<VumVisualGeometryIR, 1U> one_cell{single_cell};
                const std::array<MaterialCatalogIR, 1U> one_cat{catalog};
                const auto ok_exact = BuildLevelVisualPreviewBatch(
                    one_cell, one_cat, &*store, kPolicy, exact_limits);
                Check(ok_exact.has_value() && ok_exact->meshes.size() == 1U,
                      "preview batch preflight accounts resolved material_index name bytes exactly");

                LevelRenderBridgeLimits one_below = exact_limits;
                one_below.max_output_bytes = exact_bytes - 1U;
                const auto fail_below = BuildLevelVisualPreviewBatch(
                    one_cell, one_cat, &*store, kPolicy, one_below);
                Check(!fail_below &&
                          fail_below.error().code == LevelRenderBridgeErrorCode::LimitExceeded,
                      "preview batch preflight rejects one byte below resolved material_index name");
            }
        }
    }

    std::filesystem::remove_all(root, ec);
}

std::uint8_t ExpectedScaledAlpha(const std::uint8_t raw_alpha, const DiagnosticAlphaScale scale)
{
    switch (scale)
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

std::uint16_t ComputeEvenGsTexBufferWidth(const std::uint32_t out_width)
{
    std::uint32_t bw = (out_width + 63U) / 64U;
    if (bw < 2U)
        bw = 2U;
    if ((bw & 1U) != 0U)
        ++bw;
    return static_cast<std::uint16_t>(bw);
}

std::vector<std::array<std::byte, 4>> MakeDistinguishingPalette(const std::size_t entry_count)
{
    std::vector<std::array<std::byte, 4>> entries(entry_count);
    for (std::size_t i = 0U; i < entry_count; ++i)
    {
        const auto r = static_cast<std::uint8_t>((i * 11U + 5U) & 0xFFU);
        const auto g = static_cast<std::uint8_t>((i * 23U + 37U) & 0xFFU);
        const auto b = static_cast<std::uint8_t>((i * 41U + 91U) & 0xFFU);
        const auto a = static_cast<std::uint8_t>((i * 9U + 16U) & 0xFFU);
        entries[i] = {std::byte{r}, std::byte{g}, std::byte{b}, std::byte{a}};
    }
    return entries;
}

std::vector<std::uint8_t> BuildExpectedIndexedRgba8(
    const std::vector<std::uint8_t>& indices,
    const std::vector<std::array<std::byte, 4>>& palette,
    const DiagnosticChannelOrder channel_order,
    const DiagnosticAlphaScale alpha_scale,
    const DiagnosticPaletteOrder palette_order)
{
    std::vector<std::uint8_t> out(indices.size() * 4U);
    for (std::size_t i = 0U; i < indices.size(); ++i)
    {
        std::size_t idx = static_cast<std::size_t>(indices[i]);
        if (palette_order == DiagnosticPaletteOrder::Ps2Csm1BlockSwap)
        {
            const unsigned u = static_cast<unsigned>(indices[i]);
            idx = static_cast<std::size_t>((u & 0xE7U) | ((u & 0x08U) << 1U) |
                                           ((u & 0x10U) >> 1U));
        }
        const auto& e = palette[idx];
        const auto c0 = std::to_integer<std::uint8_t>(e[0]);
        const auto c1 = std::to_integer<std::uint8_t>(e[1]);
        const auto c2 = std::to_integer<std::uint8_t>(e[2]);
        const auto c3 = std::to_integer<std::uint8_t>(e[3]);
        const bool is_bgra = channel_order == DiagnosticChannelOrder::Bgra;
        out[i * 4U + 0U] = is_bgra ? c2 : c0;
        out[i * 4U + 1U] = c1;
        out[i * 4U + 2U] = is_bgra ? c0 : c2;
        out[i * 4U + 3U] = ExpectedScaledAlpha(c3, alpha_scale);
    }
    return out;
}

TextureStoragePlaneIR MakeSwizzledIndexed8Plane(const std::uint32_t width,
                                                const std::uint32_t height,
                                                const std::vector<std::uint8_t>& indices)
{
    const std::uint32_t upload_w = width / 2U;
    const std::uint32_t upload_h = height / 2U;
    const std::uint16_t tex_bw = ComputeEvenGsTexBufferWidth(width);
    const std::uint16_t upload_bw = static_cast<std::uint16_t>(tex_bw / 2U);
    const std::size_t pages =
        (static_cast<std::size_t>((height - 1U) / 64U) * upload_bw) +
        static_cast<std::size_t>((width - 1U) / 128U) + 1U;
    std::vector<std::byte> gs_mem(pages * 8192U, std::byte{0});

    for (std::uint32_t y = 0U; y < height; ++y)
    {
        for (std::uint32_t x = 0U; x < width; ++x)
        {
            const auto addr = GsPsmt8ByteAddress(0U, tex_bw, x, y);
            Check(addr.has_value() && *addr < gs_mem.size(),
                  "synthetic PSMT8 swizzle address in range");
            if (addr && *addr < gs_mem.size())
                gs_mem[*addr] = std::byte{indices[static_cast<std::size_t>(y) * width + x]};
        }
    }

    TextureStoragePlaneIR plane;
    plane.width = upload_w;
    plane.height = upload_h;
    plane.element_encoding = TextureTransferElementEncoding::Packed32;
    plane.bytes.resize(static_cast<std::size_t>(upload_w) * upload_h * 4U);
    std::size_t dst = 0U;
    for (std::uint32_t uy = 0U; uy < upload_h; ++uy)
    {
        for (std::uint32_t ux = 0U; ux < upload_w; ++ux)
        {
            const auto word_addr = GsPsmct32WordAddress(0U, upload_bw, ux, uy);
            Check(word_addr.has_value() &&
                      static_cast<std::size_t>(*word_addr) * 4U + 4U <= gs_mem.size(),
                  "synthetic PSMCT32 readback address in range (Indexed8)");
            if (word_addr && static_cast<std::size_t>(*word_addr) * 4U + 4U <= gs_mem.size())
            {
                const std::size_t src = static_cast<std::size_t>(*word_addr) * 4U;
                plane.bytes[dst + 0U] = gs_mem[src + 0U];
                plane.bytes[dst + 1U] = gs_mem[src + 1U];
                plane.bytes[dst + 2U] = gs_mem[src + 2U];
                plane.bytes[dst + 3U] = gs_mem[src + 3U];
            }
            dst += 4U;
        }
    }
    return plane;
}

TextureStoragePlaneIR MakeSwizzledIndexed4Plane(const std::uint32_t width,
                                                const std::uint32_t height,
                                                const std::vector<std::uint8_t>& indices)
{
    const std::uint32_t upload_w = width / 2U;
    const std::uint32_t upload_h = height / 4U;
    const std::uint16_t tex_bw = ComputeEvenGsTexBufferWidth(width);
    const std::uint16_t upload_bw = static_cast<std::uint16_t>(tex_bw / 2U);
    const std::size_t pages =
        (static_cast<std::size_t>((height - 1U) / 128U) * upload_bw) +
        static_cast<std::size_t>((width - 1U) / 128U) + 1U;
    std::vector<std::byte> gs_mem(pages * 8192U, std::byte{0});

    for (std::uint32_t y = 0U; y < height; ++y)
    {
        for (std::uint32_t x = 0U; x < width; ++x)
        {
            const auto nibble_addr = GsPsmt4NibbleAddress(0U, tex_bw, x, y);
            const std::size_t byte_addr =
                nibble_addr.has_value() ? static_cast<std::size_t>(*nibble_addr >> 1U) : gs_mem.size();
            Check(nibble_addr.has_value() && byte_addr < gs_mem.size(),
                  "synthetic PSMT4 swizzle address in range");
            if (nibble_addr && byte_addr < gs_mem.size())
            {
                const std::uint8_t nibble =
                    static_cast<std::uint8_t>(indices[static_cast<std::size_t>(y) * width + x] & 0x0FU);
                std::uint8_t current = std::to_integer<std::uint8_t>(gs_mem[byte_addr]);
                if ((*nibble_addr & 1U) == 0U)
                    current = static_cast<std::uint8_t>((current & 0xF0U) | nibble);
                else
                    current = static_cast<std::uint8_t>((current & 0x0FU) | (nibble << 4U));
                gs_mem[byte_addr] = std::byte{current};
            }
        }
    }

    TextureStoragePlaneIR plane;
    plane.width = upload_w;
    plane.height = upload_h;
    plane.element_encoding = TextureTransferElementEncoding::Packed32;
    plane.bytes.resize(static_cast<std::size_t>(upload_w) * upload_h * 4U);
    std::size_t dst = 0U;
    for (std::uint32_t uy = 0U; uy < upload_h; ++uy)
    {
        for (std::uint32_t ux = 0U; ux < upload_w; ++ux)
        {
            const auto word_addr = GsPsmct32WordAddress(0U, upload_bw, ux, uy);
            Check(word_addr.has_value() &&
                      static_cast<std::size_t>(*word_addr) * 4U + 4U <= gs_mem.size(),
                  "synthetic PSMCT32 readback address in range (Indexed4)");
            if (word_addr && static_cast<std::size_t>(*word_addr) * 4U + 4U <= gs_mem.size())
            {
                const std::size_t src = static_cast<std::size_t>(*word_addr) * 4U;
                plane.bytes[dst + 0U] = gs_mem[src + 0U];
                plane.bytes[dst + 1U] = gs_mem[src + 1U];
                plane.bytes[dst + 2U] = gs_mem[src + 2U];
                plane.bytes[dst + 3U] = gs_mem[src + 3U];
            }
            dst += 4U;
        }
    }
    return plane;
}

void TestExpandPacked32()
{
    TextureStorageIR storage;
    storage.width = 2U;
    storage.height = 2U;
    storage.sample_encoding = TextureSampleEncoding::Packed32;

    TextureStorageBlockIR block;
    TextureStoragePlaneIR plane;
    plane.width = 2U;
    plane.height = 2U;
    plane.element_encoding = TextureTransferElementEncoding::Packed32;
    plane.bytes = {
        std::byte{10},  std::byte{20},  std::byte{30},  std::byte{0x00},
        std::byte{40},  std::byte{50},  std::byte{60},  std::byte{0x40},
        std::byte{70},  std::byte{80},  std::byte{90},  std::byte{0x80},
        std::byte{100}, std::byte{110}, std::byte{120}, std::byte{0xC0},
    };
    block.planes.push_back(std::move(plane));
    storage.blocks.push_back(std::move(block));

    // Unassigned and out-of-range axes fail closed.
    {
        DiagnosticProjectionPolicy pol{};
        const auto res = ExpandTextureStorageToRgba8(storage, pol);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::InvalidPolicy,
              "Packed32 rejects unassigned channel and alpha policies");
    }
    {
        DiagnosticProjectionPolicy pol{};
        pol.packed32_channel_order = DiagnosticChannelOrder::Rgba;
        const auto res = ExpandTextureStorageToRgba8(storage, pol);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::InvalidPolicy,
              "Packed32 rejects unassigned alpha_scale");
    }
    {
        DiagnosticProjectionPolicy pol{};
        pol.packed32_channel_order = static_cast<DiagnosticChannelOrder>(99U);
        pol.packed32_alpha_scale = DiagnosticAlphaScale::Verbatim8Bit;
        const auto res = ExpandTextureStorageToRgba8(storage, pol);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::InvalidPolicy,
              "Packed32 rejects out-of-range channel_order enum");
    }
    {
        DiagnosticProjectionPolicy pol{};
        pol.packed32_channel_order = DiagnosticChannelOrder::Rgba;
        pol.packed32_alpha_scale = static_cast<DiagnosticAlphaScale>(99U);
        const auto res = ExpandTextureStorageToRgba8(storage, pol);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::InvalidPolicy,
              "Packed32 rejects out-of-range alpha_scale enum");
    }

    // RGBA + Verbatim8Bit
    {
        DiagnosticProjectionPolicy pol{};
        pol.packed32_channel_order = DiagnosticChannelOrder::Rgba;
        pol.packed32_alpha_scale = DiagnosticAlphaScale::Verbatim8Bit;
        const auto res = ExpandTextureStorageToRgba8(storage, pol);
        Check(res.has_value() && res->width == 2U && res->height == 2U &&
                  res->rgba8_pixels ==
                      std::vector<std::uint8_t>({
                          10,  20,  30,  0x00,
                          40,  50,  60,  0x40,
                          70,  80,  90,  0x80,
                          100, 110, 120, 0xC0,
                      }),
              "Packed32 RGBA + Verbatim8Bit expands accurately");
    }

    // BGRA + Ps2GsDoubleClamped
    {
        DiagnosticProjectionPolicy pol{};
        pol.packed32_channel_order = DiagnosticChannelOrder::Bgra;
        pol.packed32_alpha_scale = DiagnosticAlphaScale::Ps2GsDoubleClamped;
        const auto res = ExpandTextureStorageToRgba8(storage, pol);
        Check(res.has_value() &&
                  res->rgba8_pixels ==
                      std::vector<std::uint8_t>({
                          30,  20,  10,  0x00,
                          60,  50,  40,  0x80,
                          90,  80,  70,  0xFF,
                          120, 110, 100, 0xFF,
                      }),
              "Packed32 BGRA + Ps2GsDoubleClamped expands accurately");
    }

    // RGBA + Opaque255
    {
        DiagnosticProjectionPolicy pol{};
        pol.packed32_channel_order = DiagnosticChannelOrder::Rgba;
        pol.packed32_alpha_scale = DiagnosticAlphaScale::Opaque255;
        const auto res = ExpandTextureStorageToRgba8(storage, pol);
        Check(res.has_value() &&
                  res->rgba8_pixels ==
                      std::vector<std::uint8_t>({
                          10,  20,  30,  255,
                          40,  50,  60,  255,
                          70,  80,  90,  255,
                          100, 110, 120, 255,
                      }),
              "Packed32 RGBA + Opaque255 expands accurately");
    }

    // Wrong byte length fails closed.
    {
        TextureStorageIR bad = storage;
        bad.blocks[0].planes[0].bytes.pop_back();
        DiagnosticProjectionPolicy pol{};
        pol.packed32_channel_order = DiagnosticChannelOrder::Rgba;
        pol.packed32_alpha_scale = DiagnosticAlphaScale::Verbatim8Bit;
        const auto res = ExpandTextureStorageToRgba8(bad, pol);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::MalformedStorage,
              "Packed32 rejects truncated byte buffer");
    }
}

void TestExpandIndexed8Packed32RoundTrip()
{
    const auto palette_entries = MakeDistinguishingPalette(256U);

    auto run_case = [&](const std::uint32_t width,
                        const std::uint32_t height,
                        const DiagnosticChannelOrder channel_order,
                        const DiagnosticAlphaScale alpha_scale,
                        const DiagnosticPaletteOrder palette_order,
                        const std::string_view label) {
        std::vector<std::uint8_t> indices(static_cast<std::size_t>(width) * height);
        for (std::uint32_t y = 0U; y < height; ++y)
        {
            for (std::uint32_t x = 0U; x < width; ++x)
            {
                indices[static_cast<std::size_t>(y) * width + x] = static_cast<std::uint8_t>(
                    (x * 7U + y * 13U + (x / 16U) * 31U + (y / 16U) * 53U) & 0xFFU);
            }
        }

        TextureStorageIR storage;
        storage.width = width;
        storage.height = height;
        storage.sample_encoding = TextureSampleEncoding::Indexed8;
        TextureStorageBlockIR block;
        block.planes.push_back(MakeSwizzledIndexed8Plane(width, height, indices));
        TexturePaletteStorageIR pal;
        pal.width = 16U;
        pal.height = 16U;
        pal.entries = palette_entries;
        block.palette = std::move(pal);
        storage.blocks.push_back(std::move(block));

        DiagnosticProjectionPolicy pol{};
        pol.indexed_channel_order = channel_order;
        pol.indexed_alpha_scale = alpha_scale;
        pol.indexed8_palette_order = palette_order;
        pol.indexed_packed32_swizzle = DiagnosticSwizzleOrder::Ps2GsPsmct32;

        const auto expanded = ExpandTextureStorageToRgba8(storage, pol);
        const auto expected = BuildExpectedIndexedRgba8(
            indices, palette_entries, channel_order, alpha_scale, palette_order);
        Check(expanded.has_value() && expanded->width == width && expanded->height == height &&
                  expanded->rgba8_pixels == expected,
              label);
    };

    run_case(16U, 16U, DiagnosticChannelOrder::Rgba, DiagnosticAlphaScale::Verbatim8Bit,
             DiagnosticPaletteOrder::Linear,
             "Indexed8+Packed32 16x16 Linear RGBA Verbatim8Bit bit-exact round-trip");
    run_case(32U, 32U, DiagnosticChannelOrder::Rgba, DiagnosticAlphaScale::Verbatim8Bit,
             DiagnosticPaletteOrder::Linear,
             "Indexed8+Packed32 32x32 Linear RGBA Verbatim8Bit bit-exact round-trip");
    run_case(32U, 32U, DiagnosticChannelOrder::Bgra, DiagnosticAlphaScale::Ps2GsDoubleClamped,
             DiagnosticPaletteOrder::Ps2Csm1BlockSwap,
             "Indexed8+Packed32 32x32 CSM1 BGRA Ps2GsDoubleClamped bit-exact round-trip");
    run_case(128U, 128U, DiagnosticChannelOrder::Rgba, DiagnosticAlphaScale::Opaque255,
             DiagnosticPaletteOrder::Linear,
             "Indexed8+Packed32 128x128 Linear RGBA Opaque255 bit-exact round-trip");
    run_case(128U, 128U, DiagnosticChannelOrder::Rgba, DiagnosticAlphaScale::Ps2GsDoubleClamped,
             DiagnosticPaletteOrder::Ps2Csm1BlockSwap,
             "Indexed8+Packed32 128x128 CSM1 RGBA Ps2GsDoubleClamped bit-exact round-trip");
    run_case(192U, 128U, DiagnosticChannelOrder::Rgba, DiagnosticAlphaScale::Verbatim8Bit,
             DiagnosticPaletteOrder::Ps2Csm1BlockSwap,
             "Indexed8+Packed32 192x128 CSM1 RGBA Verbatim8Bit odd-bw rounding round-trip");
    run_case(256U, 128U, DiagnosticChannelOrder::Bgra, DiagnosticAlphaScale::Verbatim8Bit,
             DiagnosticPaletteOrder::Linear,
             "Indexed8+Packed32 256x128 Linear BGRA Verbatim8Bit bit-exact round-trip");
    run_case(256U, 128U, DiagnosticChannelOrder::Rgba, DiagnosticAlphaScale::Verbatim8Bit,
             DiagnosticPaletteOrder::Ps2Csm1BlockSwap,
             "Indexed8+Packed32 256x128 CSM1 RGBA Verbatim8Bit bit-exact round-trip");

    // Secondary plane (plane_index = 1U) smaller than storage.width x storage.height.
    {
        std::vector<std::uint8_t> idx_main(128U * 128U, 0U);
        std::vector<std::uint8_t> idx_mip(64U * 64U);
        for (std::size_t i = 0U; i < idx_mip.size(); ++i)
            idx_mip[i] = static_cast<std::uint8_t>((i * 19U + 7U) & 0xFFU);

        TextureStorageIR storage;
        storage.width = 128U;
        storage.height = 128U;
        storage.sample_encoding = TextureSampleEncoding::Indexed8;
        TextureStorageBlockIR block;
        block.planes.push_back(MakeSwizzledIndexed8Plane(128U, 128U, idx_main));
        block.planes.push_back(MakeSwizzledIndexed8Plane(64U, 64U, idx_mip));
        TexturePaletteStorageIR pal;
        pal.width = 16U;
        pal.height = 16U;
        pal.entries = palette_entries;
        block.palette = std::move(pal);
        storage.blocks.push_back(std::move(block));

        DiagnosticProjectionPolicy pol{};
        pol.plane_index = 1U;
        pol.indexed_channel_order = DiagnosticChannelOrder::Rgba;
        pol.indexed_alpha_scale = DiagnosticAlphaScale::Verbatim8Bit;
        pol.indexed8_palette_order = DiagnosticPaletteOrder::Ps2Csm1BlockSwap;
        pol.indexed_packed32_swizzle = DiagnosticSwizzleOrder::Ps2GsPsmct32;

        const auto expanded = ExpandTextureStorageToRgba8(storage, pol);
        const auto expected = BuildExpectedIndexedRgba8(
            idx_mip, palette_entries, DiagnosticChannelOrder::Rgba,
            DiagnosticAlphaScale::Verbatim8Bit, DiagnosticPaletteOrder::Ps2Csm1BlockSwap);
        Check(expanded.has_value() && expanded->width == 64U && expanded->height == 64U &&
                  expanded->rgba8_pixels == expected,
              "Indexed8+Packed32 secondary plane (plane_index=1) expands bit-exact");
    }
}

void TestExpandIndexed4Packed32RoundTrip()
{
    const auto palette_entries = MakeDistinguishingPalette(16U);

    auto run_case = [&](const std::uint32_t width,
                        const std::uint32_t height,
                        const DiagnosticChannelOrder channel_order,
                        const DiagnosticAlphaScale alpha_scale,
                        const std::string_view label) {
        std::vector<std::uint8_t> indices(static_cast<std::size_t>(width) * height);
        for (std::uint32_t y = 0U; y < height; ++y)
        {
            for (std::uint32_t x = 0U; x < width; ++x)
            {
                indices[static_cast<std::size_t>(y) * width + x] = static_cast<std::uint8_t>(
                    (x * 3U + y * 5U + (x / 16U) * 7U + (y / 16U) * 11U) & 0x0FU);
            }
        }

        TextureStorageIR storage;
        storage.width = width;
        storage.height = height;
        storage.sample_encoding = TextureSampleEncoding::Indexed4;
        TextureStorageBlockIR block;
        block.planes.push_back(MakeSwizzledIndexed4Plane(width, height, indices));
        TexturePaletteStorageIR pal;
        pal.width = 8U;
        pal.height = 2U;
        pal.entries = palette_entries;
        block.palette = std::move(pal);
        storage.blocks.push_back(std::move(block));

        DiagnosticProjectionPolicy pol{};
        pol.indexed_channel_order = channel_order;
        pol.indexed_alpha_scale = alpha_scale;
        pol.indexed_packed32_swizzle = DiagnosticSwizzleOrder::Ps2GsPsmct32;
        // Leave indexed4_nibble_order Unassigned to verify it is not required for PSMT4+PSMCT32.

        const auto expanded = ExpandTextureStorageToRgba8(storage, pol);
        const auto expected = BuildExpectedIndexedRgba8(
            indices, palette_entries, channel_order, alpha_scale, DiagnosticPaletteOrder::Linear);
        Check(expanded.has_value() && expanded->width == width && expanded->height == height &&
                  expanded->rgba8_pixels == expected,
              label);
    };

    run_case(32U, 32U, DiagnosticChannelOrder::Rgba, DiagnosticAlphaScale::Verbatim8Bit,
             "Indexed4+Packed32 32x32 RGBA Verbatim8Bit bit-exact round-trip");
    run_case(32U, 32U, DiagnosticChannelOrder::Bgra, DiagnosticAlphaScale::Ps2GsDoubleClamped,
             "Indexed4+Packed32 32x32 BGRA Ps2GsDoubleClamped bit-exact round-trip");
    run_case(64U, 64U, DiagnosticChannelOrder::Rgba, DiagnosticAlphaScale::Ps2GsDoubleClamped,
             "Indexed4+Packed32 64x64 RGBA Ps2GsDoubleClamped bit-exact round-trip");
    run_case(64U, 64U, DiagnosticChannelOrder::Bgra, DiagnosticAlphaScale::Opaque255,
             "Indexed4+Packed32 64x64 BGRA Opaque255 bit-exact round-trip");
    run_case(128U, 128U, DiagnosticChannelOrder::Rgba, DiagnosticAlphaScale::Verbatim8Bit,
             "Indexed4+Packed32 128x128 RGBA Verbatim8Bit bit-exact round-trip");
}

void TestExpandPacked32SwizzleFailClosed()
{
    // Indexed8 + Packed32 fixture (32x32 -> upload 16x16 = 256 words = 1024 bytes).
    TextureStorageIR idx8;
    idx8.width = 32U;
    idx8.height = 32U;
    idx8.sample_encoding = TextureSampleEncoding::Indexed8;
    {
        TextureStorageBlockIR block;
        TextureStoragePlaneIR plane;
        plane.width = 16U;
        plane.height = 16U;
        plane.element_encoding = TextureTransferElementEncoding::Packed32;
        plane.bytes.assign(16U * 16U * 4U, std::byte{0});
        block.planes.push_back(std::move(plane));
        TexturePaletteStorageIR pal;
        pal.width = 16U;
        pal.height = 16U;
        pal.entries = MakeDistinguishingPalette(256U);
        block.palette = std::move(pal);
        idx8.blocks.push_back(std::move(block));
    }

    DiagnosticProjectionPolicy valid_idx8{};
    valid_idx8.indexed_channel_order = DiagnosticChannelOrder::Rgba;
    valid_idx8.indexed_alpha_scale = DiagnosticAlphaScale::Verbatim8Bit;
    valid_idx8.indexed8_palette_order = DiagnosticPaletteOrder::Linear;
    valid_idx8.indexed_packed32_swizzle = DiagnosticSwizzleOrder::Ps2GsPsmct32;

    // Swizzle policy rejections for Indexed8+Packed32.
    {
        auto pol = valid_idx8;
        pol.indexed_packed32_swizzle = DiagnosticSwizzleOrder::Unassigned;
        const auto res = ExpandTextureStorageToRgba8(idx8, pol);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::InvalidPolicy,
              "Indexed8+Packed32 rejects Unassigned swizzle");
    }
    {
        auto pol = valid_idx8;
        pol.indexed_packed32_swizzle = DiagnosticSwizzleOrder::Linear;
        const auto res = ExpandTextureStorageToRgba8(idx8, pol);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::InvalidPolicy,
              "Indexed8+Packed32 rejects Linear swizzle");
    }
    {
        auto pol = valid_idx8;
        pol.indexed_packed32_swizzle = static_cast<DiagnosticSwizzleOrder>(99U);
        const auto res = ExpandTextureStorageToRgba8(idx8, pol);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::InvalidPolicy,
              "Indexed8+Packed32 rejects out-of-range swizzle enum");
    }

    // Missing / wrong-size CLUT for Indexed8+Packed32.
    {
        auto bad = idx8;
        bad.blocks[0].palette.reset();
        const auto res = ExpandTextureStorageToRgba8(bad, valid_idx8);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::MalformedStorage,
              "Indexed8+Packed32 rejects missing CLUT");
    }
    {
        auto bad = idx8;
        bad.blocks[0].palette->entries.pop_back();
        const auto res = ExpandTextureStorageToRgba8(bad, valid_idx8);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::MalformedStorage,
              "Indexed8+Packed32 rejects non-256 CLUT");
    }

    // Mismatched plane byte length & header dimensions for Indexed8+Packed32.
    {
        auto bad = idx8;
        bad.blocks[0].planes[0].bytes.pop_back();
        const auto res = ExpandTextureStorageToRgba8(bad, valid_idx8);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::MalformedStorage,
              "Indexed8+Packed32 rejects truncated plane bytes");
    }
    {
        auto bad = idx8;
        bad.width = 64U;
        const auto res = ExpandTextureStorageToRgba8(bad, valid_idx8);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::MalformedStorage,
              "Indexed8+Packed32 rejects primary plane/storage dimension mismatch");
    }

    // Expanded output pixel limit enforced even when upload plane fits.
    {
        LevelRenderBridgeLimits tight{};
        tight.max_texture_pixels = 512U; // upload 16*16=256 fits, expanded 32*32=1024 exceeds!
        const auto res = ExpandTextureStorageToRgba8(idx8, valid_idx8, tight);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::LimitExceeded,
              "Indexed8+Packed32 enforces max_texture_pixels on expanded output");
    }
    {
        LevelRenderBridgeLimits tight{};
        tight.max_output_bytes = 2048U; // upload 1024 fits, expanded 4096 exceeds!
        const auto res = ExpandTextureStorageToRgba8(idx8, valid_idx8, tight);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::LimitExceeded,
              "Indexed8+Packed32 enforces max_output_bytes on expanded output");
    }

    // Indexed4 + Packed32 fixture (32x32 -> upload 16x8 = 128 words = 512 bytes).
    TextureStorageIR idx4;
    idx4.width = 32U;
    idx4.height = 32U;
    idx4.sample_encoding = TextureSampleEncoding::Indexed4;
    {
        TextureStorageBlockIR block;
        TextureStoragePlaneIR plane;
        plane.width = 16U;
        plane.height = 8U;
        plane.element_encoding = TextureTransferElementEncoding::Packed32;
        plane.bytes.assign(16U * 8U * 4U, std::byte{0});
        block.planes.push_back(std::move(plane));
        TexturePaletteStorageIR pal;
        pal.width = 8U;
        pal.height = 2U;
        pal.entries = MakeDistinguishingPalette(16U);
        block.palette = std::move(pal);
        idx4.blocks.push_back(std::move(block));
    }

    DiagnosticProjectionPolicy valid_idx4{};
    valid_idx4.indexed_channel_order = DiagnosticChannelOrder::Rgba;
    valid_idx4.indexed_alpha_scale = DiagnosticAlphaScale::Verbatim8Bit;
    valid_idx4.indexed_packed32_swizzle = DiagnosticSwizzleOrder::Ps2GsPsmct32;

    // Swizzle policy rejections for Indexed4+Packed32.
    {
        auto pol = valid_idx4;
        pol.indexed_packed32_swizzle = DiagnosticSwizzleOrder::Unassigned;
        const auto res = ExpandTextureStorageToRgba8(idx4, pol);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::InvalidPolicy,
              "Indexed4+Packed32 rejects Unassigned swizzle");
    }
    {
        auto pol = valid_idx4;
        pol.indexed_packed32_swizzle = DiagnosticSwizzleOrder::Linear;
        const auto res = ExpandTextureStorageToRgba8(idx4, pol);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::InvalidPolicy,
              "Indexed4+Packed32 rejects Linear swizzle");
    }
    {
        auto pol = valid_idx4;
        pol.indexed_packed32_swizzle = static_cast<DiagnosticSwizzleOrder>(99U);
        const auto res = ExpandTextureStorageToRgba8(idx4, pol);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::InvalidPolicy,
              "Indexed4+Packed32 rejects out-of-range swizzle enum");
    }

    // Missing / wrong-size CLUT for Indexed4+Packed32.
    {
        auto bad = idx4;
        bad.blocks[0].palette.reset();
        const auto res = ExpandTextureStorageToRgba8(bad, valid_idx4);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::MalformedStorage,
              "Indexed4+Packed32 rejects missing CLUT");
    }
    {
        auto bad = idx4;
        bad.blocks[0].palette->entries.pop_back();
        const auto res = ExpandTextureStorageToRgba8(bad, valid_idx4);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::MalformedStorage,
              "Indexed4+Packed32 rejects non-16 CLUT");
    }

    // Mismatched plane byte length & header dimensions for Indexed4+Packed32.
    {
        auto bad = idx4;
        bad.blocks[0].planes[0].bytes.push_back(std::byte{0});
        const auto res = ExpandTextureStorageToRgba8(bad, valid_idx4);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::MalformedStorage,
              "Indexed4+Packed32 rejects oversized plane bytes");
    }
    {
        auto bad = idx4;
        bad.height = 64U;
        const auto res = ExpandTextureStorageToRgba8(bad, valid_idx4);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::MalformedStorage,
              "Indexed4+Packed32 rejects primary plane/storage dimension mismatch");
    }

    // Expanded output pixel & byte limits enforced even when upload plane fits.
    {
        LevelRenderBridgeLimits tight{};
        tight.max_texture_pixels = 512U; // upload 16*8=128 fits, expanded 32*32=1024 exceeds!
        const auto res = ExpandTextureStorageToRgba8(idx4, valid_idx4, tight);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::LimitExceeded,
              "Indexed4+Packed32 enforces max_texture_pixels on expanded output");
    }
    {
        LevelRenderBridgeLimits tight{};
        tight.max_output_bytes = 2048U; // upload 512 fits, expanded 4096 exceeds!
        const auto res = ExpandTextureStorageToRgba8(idx4, valid_idx4, tight);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::LimitExceeded,
              "Indexed4+Packed32 enforces max_output_bytes on expanded output");
    }

    // Half-zero storage headers (e.g. 64x0 or 0x32) fail closed with MalformedStorage,
    // while completely unspecified 0x0 headers remain accepted.
    {
        auto bad = idx8;
        bad.width = 64U;
        bad.height = 0U;
        const auto res = ExpandTextureStorageToRgba8(bad, valid_idx8);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::MalformedStorage,
              "Indexed8+Packed32 rejects half-zero 64x0 storage header");
    }
    {
        auto bad = idx8;
        bad.width = 0U;
        bad.height = 32U;
        const auto res = ExpandTextureStorageToRgba8(bad, valid_idx8);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::MalformedStorage,
              "Indexed8+Packed32 rejects half-zero 0x32 storage header");
    }
    {
        auto unset = idx8;
        unset.width = 0U;
        unset.height = 0U;
        const auto res = ExpandTextureStorageToRgba8(unset, valid_idx8);
        Check(res.has_value() && res->width == 32U && res->height == 32U,
              "Indexed8+Packed32 allows unset 0x0 storage header");
    }
    {
        auto bad = idx4;
        bad.width = 64U;
        bad.height = 0U;
        const auto res = ExpandTextureStorageToRgba8(bad, valid_idx4);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::MalformedStorage,
              "Indexed4+Packed32 rejects half-zero 64x0 storage header");
    }
    {
        auto bad = idx4;
        bad.width = 0U;
        bad.height = 32U;
        const auto res = ExpandTextureStorageToRgba8(bad, valid_idx4);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::MalformedStorage,
              "Indexed4+Packed32 rejects half-zero 0x32 storage header");
    }
    {
        auto unset = idx4;
        unset.width = 0U;
        unset.height = 0U;
        const auto res = ExpandTextureStorageToRgba8(unset, valid_idx4);
        Check(res.has_value() && res->width == 32U && res->height == 32U,
              "Indexed4+Packed32 allows unset 0x0 storage header");
    }

    // Indexed8+Packed32 with out_w > 3968 (tex_bw > 0x3E) fails closed with LimitExceeded.
    {
        TextureStorageIR wide_idx8;
        wide_idx8.width = 3970U; // upload 1985x1 -> expanded 3970x2 -> tex_bw = 64 > 0x3E
        wide_idx8.height = 2U;
        wide_idx8.sample_encoding = TextureSampleEncoding::Indexed8;
        TextureStorageBlockIR block;
        TextureStoragePlaneIR plane;
        plane.width = 1985U;
        plane.height = 1U;
        plane.element_encoding = TextureTransferElementEncoding::Packed32;
        plane.bytes.assign(1985U * 1U * 4U, std::byte{0});
        block.planes.push_back(std::move(plane));
        TexturePaletteStorageIR pal;
        pal.width = 16U;
        pal.height = 16U;
        pal.entries = MakeDistinguishingPalette(256U);
        block.palette = std::move(pal);
        wide_idx8.blocks.push_back(std::move(block));

        const auto res = ExpandTextureStorageToRgba8(wide_idx8, valid_idx8);
        Check(!res && res.error().code == LevelRenderBridgeErrorCode::LimitExceeded,
              "Indexed8+Packed32 with out_w > 3968 (tex_bw > 0x3E) fails closed with LimitExceeded");
    }

    // GS scratch buffer limit enforced when out_output_bytes fits but gs_bytes exceeds max_output_bytes.
    {
        LevelRenderBridgeLimits tight{};
        tight.max_output_bytes = 4096U; // 32x32 RGBA8 == 4096 fits, 1 GS page == 8192 exceeds!
        const auto res8 = ExpandTextureStorageToRgba8(idx8, valid_idx8, tight);
        Check(!res8 && res8.error().code == LevelRenderBridgeErrorCode::LimitExceeded,
              "Indexed8+Packed32 rejects gs_bytes > max_output_bytes when out_output_bytes fits");
        const auto res4 = ExpandTextureStorageToRgba8(idx4, valid_idx4, tight);
        Check(!res4 && res4.error().code == LevelRenderBridgeErrorCode::LimitExceeded,
              "Indexed4+Packed32 rejects gs_bytes > max_output_bytes when out_output_bytes fits");
    }

    // 1x1 tiny Packed32 upload safety (Indexed8 -> 2x2 out, Indexed4 -> 2x4 out).
    {
        const auto pal256 = MakeDistinguishingPalette(256U);
        TextureStorageIR tiny8;
        tiny8.width = 2U;
        tiny8.height = 2U;
        tiny8.sample_encoding = TextureSampleEncoding::Indexed8;
        TextureStorageBlockIR block;
        TextureStoragePlaneIR plane;
        plane.width = 1U;
        plane.height = 1U;
        plane.element_encoding = TextureTransferElementEncoding::Packed32;
        plane.bytes = {std::byte{42U}, std::byte{7U}, std::byte{13U}, std::byte{99U}};
        block.planes.push_back(std::move(plane));
        TexturePaletteStorageIR pal;
        pal.width = 16U;
        pal.height = 16U;
        pal.entries = pal256;
        block.palette = std::move(pal);
        tiny8.blocks.push_back(std::move(block));

        const auto res = ExpandTextureStorageToRgba8(tiny8, valid_idx8);
        const auto expected = BuildExpectedIndexedRgba8(
            {42U, 0U, 0U, 0U}, pal256, DiagnosticChannelOrder::Rgba,
            DiagnosticAlphaScale::Verbatim8Bit, DiagnosticPaletteOrder::Linear);
        Check(res.has_value() && res->width == 2U && res->height == 2U &&
                  res->rgba8_pixels == expected,
              "Indexed8+Packed32 1x1 tiny upload expands safely to 2x2 RGBA8");
    }
    {
        const auto pal16 = MakeDistinguishingPalette(16U);
        TextureStorageIR tiny4;
        tiny4.width = 2U;
        tiny4.height = 4U;
        tiny4.sample_encoding = TextureSampleEncoding::Indexed4;
        TextureStorageBlockIR block;
        TextureStoragePlaneIR plane;
        plane.width = 1U;
        plane.height = 1U;
        plane.element_encoding = TextureTransferElementEncoding::Packed32;
        plane.bytes = {std::byte{0x5BU}, std::byte{0U}, std::byte{0U}, std::byte{0U}};
        block.planes.push_back(std::move(plane));
        TexturePaletteStorageIR pal;
        pal.width = 8U;
        pal.height = 2U;
        pal.entries = pal16;
        block.palette = std::move(pal);
        tiny4.blocks.push_back(std::move(block));

        const auto res = ExpandTextureStorageToRgba8(tiny4, valid_idx4);
        const auto expected = BuildExpectedIndexedRgba8(
            {0x0BU, 0U, 0U, 0U, 0U, 0U, 0U, 0U}, pal16, DiagnosticChannelOrder::Rgba,
            DiagnosticAlphaScale::Verbatim8Bit, DiagnosticPaletteOrder::Linear);
        Check(res.has_value() && res->width == 2U && res->height == 4U &&
                  res->rgba8_pixels == expected,
              "Indexed4+Packed32 1x1 tiny upload expands safely to 2x4 RGBA8");
    }
}

void TestVertexColorPropagationAndValidation()
{
    // 1. Finite vertex colors propagate verbatim through both BuildLevelRenderMeshes and
    //    BuildLevelVisualPreviewBatch; empty source colors stay empty with zero extra byte cost.
    {
        VumVisualGeometryIR geom;
        auto colored = MakeValidTriangleMesh(0.0F);
        colored.colors = {
            Float3IR{.x = 0.25F, .y = 0.50F, .z = 0.75F},
            Float3IR{.x = 1.00F, .y = 0.20F, .z = 0.10F},
            Float3IR{.x = 0.00F, .y = 0.90F, .z = 0.40F},
        };
        auto uncolored = MakeValidTriangleMesh(4.0F);
        uncolored.colors.clear();
        geom.meshes.push_back(colored);
        geom.meshes.push_back(uncolored);

        const auto built = BuildLevelRenderMeshes(geom);
        Check(built.has_value() && built->size() == 2U,
              "BuildLevelRenderMeshes accepts both colored and uncolored meshes");
        if (built && built->size() == 2U)
        {
            Check((*built)[0].colors == colored.colors,
                  "BuildLevelRenderMeshes copies finite per-vertex colors verbatim");
            Check((*built)[1].colors.empty(),
                  "BuildLevelRenderMeshes keeps colors empty when source colors are empty");
        }

        const std::array<VumVisualGeometryIR, 1U> cells{geom};
        const auto batch = BuildLevelVisualPreviewBatch(cells);
        Check(batch.has_value() && batch->meshes.size() == 2U,
              "BuildLevelVisualPreviewBatch accepts both colored and uncolored meshes");
        if (batch && batch->meshes.size() == 2U)
        {
            Check(batch->meshes[0].colors == colored.colors,
                  "BuildLevelVisualPreviewBatch copies finite per-vertex colors verbatim");
            Check(batch->meshes[1].colors.empty(),
                  "BuildLevelVisualPreviewBatch keeps colors empty when source colors are empty");
        }

        // Exact max_output_bytes enforcement: colored mesh charges + 3 * sizeof(Float3IR),
        // uncolored mesh charges + 0.
        VumVisualGeometryIR colored_only;
        colored_only.meshes.push_back(colored);
        VumVisualGeometryIR uncolored_only;
        uncolored_only.meshes.push_back(uncolored);
        const std::uint64_t uncolored_bytes =
            sizeof(OwnedTexturedMeshGeometry) +
            3U * sizeof(Float3IR) +
            3U * sizeof(std::array<float, 2>) +
            3U * sizeof(std::uint32_t);
        const std::uint64_t colored_bytes = uncolored_bytes + 3U * sizeof(Float3IR);

        LevelRenderBridgeLimits exact_uncolored{};
        exact_uncolored.max_output_bytes = uncolored_bytes;
        Check(BuildLevelRenderMeshes(uncolored_only, nullptr, nullptr, std::nullopt, exact_uncolored)
                  .has_value(),
              "BuildLevelRenderMeshes charges 0 extra bytes when src.colors is empty");
        const auto colored_at_uncolored_budget =
            BuildLevelRenderMeshes(colored_only, nullptr, nullptr, std::nullopt, exact_uncolored);
        Check(!colored_at_uncolored_budget &&
                  colored_at_uncolored_budget.error().code ==
                      LevelRenderBridgeErrorCode::LimitExceeded,
              "BuildLevelRenderMeshes enforces vertex-color byte accounting in max_output_bytes");

        LevelRenderBridgeLimits exact_colored{};
        exact_colored.max_output_bytes = colored_bytes;
        Check(BuildLevelRenderMeshes(colored_only, nullptr, nullptr, std::nullopt, exact_colored)
                  .has_value(),
              "BuildLevelRenderMeshes succeeds at exact colored max_output_bytes");

        LevelRenderBridgeLimits one_below_colored = exact_colored;
        one_below_colored.max_output_bytes = colored_bytes - 1U;
        const auto single_fail =
            BuildLevelRenderMeshes(colored_only, nullptr, nullptr, std::nullopt, one_below_colored);
        Check(!single_fail &&
                  single_fail.error().code == LevelRenderBridgeErrorCode::LimitExceeded,
              "BuildLevelRenderMeshes rejects one byte below exact colored max_output_bytes");

        const std::array<VumVisualGeometryIR, 1U> batch_colored{colored_only};
        const std::array<VumVisualGeometryIR, 1U> batch_uncolored{uncolored_only};
        Check(BuildLevelVisualPreviewBatch(batch_uncolored, {}, nullptr, std::nullopt,
                                           exact_uncolored)
                  .has_value(),
              "BuildLevelVisualPreviewBatch charges 0 extra bytes when src.colors is empty");
        Check(BuildLevelVisualPreviewBatch(batch_colored, {}, nullptr, std::nullopt, exact_colored)
                  .has_value(),
              "BuildLevelVisualPreviewBatch succeeds at exact colored max_output_bytes");
        const auto batch_fail = BuildLevelVisualPreviewBatch(
            batch_colored, {}, nullptr, std::nullopt, one_below_colored);
        Check(!batch_fail &&
                  batch_fail.error().code == LevelRenderBridgeErrorCode::LimitExceeded,
              "BuildLevelVisualPreviewBatch rejects one byte below exact colored max_output_bytes");
    }

    // 2. Mismatched color count fails closed with InvalidGeometry in both APIs.
    {
        VumVisualGeometryIR bad;
        auto m = MakeValidTriangleMesh();
        m.colors.pop_back();
        bad.meshes.push_back(std::move(m));

        const auto single_res = BuildLevelRenderMeshes(bad);
        Check(!single_res && single_res.error().code == LevelRenderBridgeErrorCode::InvalidGeometry,
              "BuildLevelRenderMeshes rejects mismatched src.colors.size() with InvalidGeometry");

        const std::array<VumVisualGeometryIR, 1U> cells{bad};
        const auto batch_res = BuildLevelVisualPreviewBatch(cells);
        Check(!batch_res && batch_res.error().code == LevelRenderBridgeErrorCode::InvalidGeometry,
              "BuildLevelVisualPreviewBatch rejects mismatched src.colors.size() with InvalidGeometry");
    }

    // 3. Non-finite color components fail closed with NonFiniteCoordinate in both APIs.
    {
        VumVisualGeometryIR bad_nan;
        auto m_nan = MakeValidTriangleMesh();
        m_nan.colors[1].x = std::numeric_limits<float>::quiet_NaN();
        bad_nan.meshes.push_back(std::move(m_nan));

        const auto single_nan = BuildLevelRenderMeshes(bad_nan);
        Check(!single_nan &&
                  single_nan.error().code == LevelRenderBridgeErrorCode::NonFiniteCoordinate,
              "BuildLevelRenderMeshes rejects NaN vertex color with NonFiniteCoordinate");

        const std::array<VumVisualGeometryIR, 1U> cells_nan{bad_nan};
        const auto batch_nan = BuildLevelVisualPreviewBatch(cells_nan);
        Check(!batch_nan &&
                  batch_nan.error().code == LevelRenderBridgeErrorCode::NonFiniteCoordinate,
              "BuildLevelVisualPreviewBatch rejects NaN vertex color with NonFiniteCoordinate");

        VumVisualGeometryIR bad_inf;
        auto m_inf = MakeValidTriangleMesh();
        m_inf.colors[2].z = -std::numeric_limits<float>::infinity();
        bad_inf.meshes.push_back(std::move(m_inf));

        const auto single_inf = BuildLevelRenderMeshes(bad_inf);
        Check(!single_inf &&
                  single_inf.error().code == LevelRenderBridgeErrorCode::NonFiniteCoordinate,
              "BuildLevelRenderMeshes rejects Inf vertex color with NonFiniteCoordinate");

        const std::array<VumVisualGeometryIR, 1U> cells_inf{bad_inf};
        const auto batch_inf = BuildLevelVisualPreviewBatch(cells_inf);
        Check(!batch_inf &&
                  batch_inf.error().code == LevelRenderBridgeErrorCode::NonFiniteCoordinate,
              "BuildLevelVisualPreviewBatch rejects Inf vertex color with NonFiniteCoordinate");
    }
}

void TestVumBlendHintAndFogPropagation()
{
    using omega::retail::VumBlendHint;
    VumVisualGeometryIR geom;
    const std::array<std::pair<VumBlendHint, bool>, 4U> cases{{
        {VumBlendHint::OpaqueCutout, false},
        {VumBlendHint::AlphaBlend, true},
        {VumBlendHint::Additive, true},
        {VumBlendHint::Subtractive, false},
    }};
    for (const auto& [hint, fog] : cases)
    {
        auto m = MakeValidTriangleMesh();
        m.blend_hint = hint;
        m.gs_fog_enabled = fog;
        geom.meshes.push_back(std::move(m));
    }

    const auto single = BuildLevelRenderMeshes(geom);
    Check(single.has_value() && single->size() == 4U,
          "BuildLevelRenderMeshes builds all 4 blend-hint meshes");
    if (single && single->size() == 4U)
    {
        for (std::size_t i = 0U; i < 4U; ++i)
        {
            Check((*single)[i].blend_hint == cases[i].first &&
                      (*single)[i].gs_fog_enabled == cases[i].second,
                  "BuildLevelRenderMeshes preserves exact VumBlendHint and gs_fog_enabled");
        }
    }

    const std::array<VumVisualGeometryIR, 1U> cells{geom};
    const auto batch = BuildLevelVisualPreviewBatch(cells);
    Check(batch.has_value() && batch->meshes.size() == 4U,
          "BuildLevelVisualPreviewBatch builds all 4 blend-hint meshes");
    if (batch && batch->meshes.size() == 4U)
    {
        for (std::size_t i = 0U; i < 4U; ++i)
        {
            Check(batch->meshes[i].blend_hint == cases[i].first &&
                      batch->meshes[i].gs_fog_enabled == cases[i].second,
                  "BuildLevelVisualPreviewBatch preserves exact VumBlendHint and gs_fog_enabled");
        }
    }

    // Opaque / binary-cutout AlphaBlend promotion keeps depth writes enabled,
    // while genuinely translucent AlphaBlend, Additive, and Subtractive stay untouched.
    OwnedRgba8Texture opaque_cutout_tex{
        .width = 2U,
        .height = 1U,
        .rgba8_pixels = {255U, 255U, 255U, 255U, 10U, 20U, 30U, 0U},
    };
    OwnedRgba8Texture translucent_tex{
        .width = 2U,
        .height = 1U,
        .rgba8_pixels = {255U, 255U, 255U, 255U, 10U, 20U, 30U, 128U},
    };
    OwnedRgba8Texture empty_tex{};
    Check(IsOpaqueOrBinaryCutoutRgba8Texture(opaque_cutout_tex) &&
              !IsOpaqueOrBinaryCutoutRgba8Texture(translucent_tex) &&
              !IsOpaqueOrBinaryCutoutRgba8Texture(empty_tex),
          "IsOpaqueOrBinaryCutoutRgba8Texture distinguishes binary cutout/opaque from translucent");
    Check(ResolveEffectiveVumBlendHint(VumBlendHint::AlphaBlend, &opaque_cutout_tex) ==
                  VumBlendHint::OpaqueCutout &&
              ResolveEffectiveVumBlendHint(VumBlendHint::AlphaBlend, &translucent_tex) ==
                  VumBlendHint::AlphaBlend &&
              ResolveEffectiveVumBlendHint(VumBlendHint::AlphaBlend, nullptr) ==
                  VumBlendHint::AlphaBlend &&
              ResolveEffectiveVumBlendHint(VumBlendHint::Additive, &opaque_cutout_tex) ==
                  VumBlendHint::Additive &&
              ResolveEffectiveVumBlendHint(VumBlendHint::Subtractive, &opaque_cutout_tex) ==
                  VumBlendHint::Subtractive,
          "ResolveEffectiveVumBlendHint promotes opaque/cutout AlphaBlend only");
    Check(ResolveEffectiveVumBlendHint(
                  VumBlendHint::AlphaBlend, &opaque_cutout_tex, std::uint8_t{64U}) ==
                  VumBlendHint::AlphaBlend &&
              ResolveEffectiveVumBlendHint(
                  VumBlendHint::AlphaBlend, &opaque_cutout_tex, std::uint8_t{0U}) ==
                  VumBlendHint::AlphaBlend &&
              ResolveEffectiveVumBlendHint(
                  VumBlendHint::AlphaBlend, &opaque_cutout_tex, std::uint8_t{128U}) ==
                  VumBlendHint::OpaqueCutout &&
              ResolveEffectiveVumBlendHint(
                  VumBlendHint::Additive, &opaque_cutout_tex, std::uint8_t{64U}) ==
                  VumBlendHint::Additive,
          "ResolveEffectiveVumBlendHint preserves translucent 0x64 AlphaBlend when gs_fixed_alpha < 128");
}

void TestLoadSkinnedActorBundleSynthetic()
{
    auto push_u8 = [](std::vector<std::byte>& b, const std::uint8_t v) {
        b.push_back(static_cast<std::byte>(v));
    };
    auto push_u16 = [&](std::vector<std::byte>& b, const std::uint16_t v) {
        push_u8(b, static_cast<std::uint8_t>(v & 0xFFU));
        push_u8(b, static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    };
    auto push_u32 = [&](std::vector<std::byte>& b, const std::uint32_t v) {
        for (unsigned s = 0U; s < 32U; s += 8U)
            push_u8(b, static_cast<std::uint8_t>((v >> s) & 0xFFU));
    };
    auto push_f32 = [&](std::vector<std::byte>& b, const float v) {
        push_u32(b, std::bit_cast<std::uint32_t>(v));
    };
    auto build_hog = [&](const std::vector<std::pair<std::string, std::vector<std::byte>>>& files) {
        const std::uint32_t count = static_cast<std::uint32_t>(files.size());
        const std::uint32_t offsets_off = 0x14U;
        const std::uint32_t names_off = offsets_off + (count + 1U) * 4U;
        std::vector<std::byte> names_buf;
        for (const auto& [name, _] : files)
        {
            for (const char ch : name)
                push_u8(names_buf, static_cast<std::uint8_t>(ch));
            push_u8(names_buf, 0U);
        }
        const std::uint32_t data_off =
            static_cast<std::uint32_t>((names_off + names_buf.size() + 15U) & ~std::size_t{15U});
        std::vector<std::byte> hog;
        push_u32(hog, 0x00474F48U);
        push_u32(hog, count);
        push_u32(hog, offsets_off);
        push_u32(hog, names_off);
        push_u32(hog, data_off);
        std::uint32_t cur = 0U;
        for (const auto& [_, payload] : files)
        {
            push_u32(hog, cur);
            cur += static_cast<std::uint32_t>(payload.size());
        }
        push_u32(hog, cur);
        hog.insert(hog.end(), names_buf.begin(), names_buf.end());
        while (hog.size() < data_off)
            push_u8(hog, 0U);
        for (const auto& [_, payload] : files)
            hog.insert(hog.end(), payload.begin(), payload.end());
        return hog;
    };

    // Synthetic 1-chunk SKM (4 verts, 2 tris, bone 1 -> reg 140)
    auto build_skm = [&](const std::array<std::array<std::int16_t, 3>, 4>& pts) {
        std::vector<std::byte> skm_chunk;
        auto push_vif = [&](const std::uint8_t cmd, const std::uint8_t num,
                            const std::uint16_t imm) {
            push_u32(skm_chunk, static_cast<std::uint32_t>(imm) |
                                    (static_cast<std::uint32_t>(num) << 16U) |
                                    (static_cast<std::uint32_t>(cmd) << 24U));
        };
        push_vif(0x6CU, 1U, 117U);
        push_f32(skm_chunk, 0.0F);
        push_f32(skm_chunk, 1.0F);
        push_f32(skm_chunk, -1.0F);
        push_f32(skm_chunk, 16.0F);
        push_vif(0x6DU, 2U, static_cast<std::uint16_t>(0x4000U | 102U));
        push_u16(skm_chunk, 0U);
        push_u16(skm_chunk, 4U);
        push_u16(skm_chunk, 140U);
        push_u16(skm_chunk, 0U);
        push_u16(skm_chunk, 4U);
        push_u16(skm_chunk, 4U);
        push_u16(skm_chunk, 1U);
        push_u16(skm_chunk, 3U);
        push_vif(0x05U, 0U, 1U);
        push_vif(0x6DU, 8U, 0x4004U);
        for (const auto& p : pts)
        {
            push_u16(skm_chunk,
                     static_cast<std::uint16_t>(static_cast<std::int32_t>(p[0]) + 32768));
            push_u16(skm_chunk,
                     static_cast<std::uint16_t>(static_cast<std::int32_t>(p[1]) + 32768));
            push_u16(skm_chunk,
                     static_cast<std::uint16_t>(static_cast<std::int32_t>(p[2]) + 32768));
            push_u16(skm_chunk, 32768U);
            push_u16(skm_chunk, 32768U);
            push_u16(skm_chunk, 32768U);
            push_u16(skm_chunk, 32768U);
            push_u16(skm_chunk, 33024U);
        }
        push_vif(0x05U, 0U, 0U);
        push_vif(0x6EU, 1U, 80U);
        push_u8(skm_chunk, 0x80U);
        push_u8(skm_chunk, 0x81U);
        push_u8(skm_chunk, 0x02U);
        push_u8(skm_chunk, 0x03U);
        push_vif(0x14U, 0U, 0U);
        while ((skm_chunk.size() % 16U) != 0U || skm_chunk.size() < 64U)
            push_u32(skm_chunk, 0U);

        std::vector<std::byte> out_skm;
        push_u8(out_skm, 1U);
        push_u8(out_skm, 3U);
        push_u8(out_skm, static_cast<std::uint8_t>(skm_chunk.size() / 16U));
        push_u8(out_skm, 4U);
        while ((out_skm.size() % 16U) != 0U)
            push_u8(out_skm, 0U);
        out_skm.insert(out_skm.end(), skm_chunk.begin(), skm_chunk.end());
        return out_skm;
    };
    const auto skm_file = build_skm({{
        {0, 0, 0},
        {256, 0, 0},
        {0, 256, 0},
        {256, 256, 0},
    }});
    const auto tall_skm_file = build_skm({{
        {0, 0, 0},
        {256, 0, 0},
        {0, 0, 256},
        {256, 0, 256},
    }});

    // Synthetic 21-bone .SKEL
    std::vector<std::byte> skel_file;
    push_u32(skel_file, 21U);
    push_u32(skel_file, 0U);
    push_u32(skel_file, 0U);
    push_u32(skel_file, 0U);
    for (std::uint32_t i = 0U; i < 21U; ++i)
    {
        push_u8(skel_file, i == 0U ? static_cast<std::uint8_t>(0xFFU)
                                   : static_cast<std::uint8_t>(i - 1U));
        push_u8(skel_file, static_cast<std::uint8_t>(i));
        push_u8(skel_file, 0U);
        push_u8(skel_file, 0U);
        push_u32(skel_file, 0U);
        push_f32(skel_file, 0.0F);
        push_f32(skel_file, i == 0U ? 0.0F : 0.1F);
        push_f32(skel_file, 0.0F);
        push_f32(skel_file, 0.0F);
        push_f32(skel_file, 0.0F);
        push_f32(skel_file, 0.0F);
    }

    // Synthetic 21-bone .BON scale table (336 bytes):
    // bone 1 scales Y by 2.0, bone 2 clamps 0.05 -> 0.25, bone 3 clamps 10.0 -> 4.0,
    // bone 4 has non-positive -2.0 (ignored, remains 0.1).
    std::vector<std::byte> bon_file;
    bon_file.reserve(21U * 16U);
    for (std::uint32_t b = 0U; b < 21U; ++b)
    {
        float sy = 1.0F;
        if (b == 1U)
            sy = 2.0F;
        else if (b == 2U)
            sy = 0.05F;
        else if (b == 3U)
            sy = 10.0F;
        else if (b == 4U)
            sy = -2.0F;
        push_f32(bon_file, 1.0F);
        push_f32(bon_file, sy);
        push_f32(bon_file, 1.0F);
        push_f32(bon_file, 1.0F);
    }

    // Synthetic 2-frame .SKA (w08=88, 21 bones)
    std::vector<std::byte> ska_file(112U, std::byte{0});
    auto set32 = [&](const std::size_t off, const std::uint32_t v) {
        for (unsigned i = 0U; i < 4U; ++i)
            ska_file[off + i] = static_cast<std::byte>((v >> (i * 8U)) & 0xFFU);
    };
    set32(0U, 3U);
    set32(4U, 2U);
    set32(8U, 88U);
    set32(12U, std::bit_cast<std::uint32_t>(1.0F / 30.0F));
    set32(16U, 1U);
    set32(32U, 0x1FFFFFU);
    for (int f = 0; f < 2; ++f)
    {
        push_f32(ska_file, 0.0F);
        push_f32(ska_file, 1.0F);
        push_f32(ska_file, 0.0F);
        push_f32(ska_file, 0.0F);
        for (int b = 0; b < 21; ++b)
        {
            push_f32(ska_file, 0.0F);
            push_f32(ska_file, 0.0F);
            push_f32(ska_file, 0.0F);
            push_f32(ska_file, 1.0F);
        }
    }

    const std::string skl_text =
        "HERO_BON\r\n"
        "PRESET0\r\n"
        "HERO_BODY\r\n"
        "HUMANOID.SKEL\r\n"
        "HERO_BODY\r\n"
        "HERO_TEX\r\n"
        "HERO_BODY\r\n"
        "HERO_TEX\r\n"
        "HERO_BODY\r\n"
        "HERO_TEX\r\n";
    std::vector<std::byte> skl_file;
    for (const char ch : skl_text)
        skl_file.push_back(static_cast<std::byte>(ch));

    static std::atomic<std::uint64_t> counter{0U};
    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() /
        ("openomega_actor_bundle_test_" + std::to_string(stamp) + "_" +
         std::to_string(counter.fetch_add(1U, std::memory_order_relaxed)));
    std::error_code ec;
    std::filesystem::create_directories(root / "GAMEDATA" / "MINSK", ec);
    std::filesystem::create_directories(root / "GAMEDATA" / "SHARED", ec);

    auto write_file = [](const std::filesystem::path& p, const std::span<const std::byte> data) {
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        if (!f)
            return false;
        if (!data.empty())
            f.write(reinterpret_cast<const char*>(data.data()),
                    static_cast<std::streamsize>(data.size()));
        return static_cast<bool>(f);
    };
    auto write_text = [&](const std::filesystem::path& p, const std::string_view text) {
        const std::span<const std::byte> bytes(
            reinterpret_cast<const std::byte*>(text.data()), text.size());
        return write_file(p, bytes);
    };

    const bool wrote =
        write_text(root / "SYSTEM.CNF",
                   "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n") &&
        write_text(root / "SCUS_972.64", "ELF") &&
        write_file(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                   build_hog({{"HERO.SKL", skl_file}, {"HERO_BODY.SKM", skm_file}})) &&
        write_file(root / "GAMEDATA" / "SHARED" / "COMMON.HOG",
                   build_hog({{"HUMANOID.SKEL", skel_file},
                              {"HERO_BON.BON", bon_file},
                              {"WALK.SKA", ska_file}}));
    Check(wrote, "synthetic mounted actor fixture written to temp dir");

    if (wrote)
    {
        const auto service = GameDataService::Open(GameDataServiceConfig{.root = root});
        Check(service.has_value(), "GameDataService opens synthetic actor fixture");
        if (service)
        {
            const auto bundle = service->LoadSkinnedActorBundle("MINSK");
            Check(bundle.has_value(), "LoadSkinnedActorBundle decodes synthetic SKL/SKM/SKEL/SKA");
            if (bundle)
            {
                const auto near_f = [](const float a, const float b) noexcept {
                    const float d = a - b;
                    return d > -1.0e-5F && d < 1.0e-5F;
                };
                Check(bundle->has_skeleton && bundle->model.skeleton.has_value() &&
                          bundle->model.skeleton->joints.size() == 21U &&
                          bundle->decoded_part_count == 3U && bundle->total_triangles == 6U &&
                          bundle->model.mesh.positions.size() == 12U &&
                          bundle->model.skin_influences.has_value() &&
                          bundle->model.skin_influences->size() == 12U &&
                          bundle->clips.size() == 1U &&
                          bundle->clips[0].joint_count == 21U,
                      "LoadSkinnedActorBundle populates skeleton, merged parts, influences, and clips");
                if (bundle->model.skeleton.has_value() &&
                    bundle->model.skeleton->joints.size() >= 6U)
                {
                    const auto& joints = bundle->model.skeleton->joints;
                    Check(near_f(joints[1].local_bind_transform.row_major[7], 0.20F) &&
                              near_f(joints[2].local_bind_transform.row_major[7], 0.025F) &&
                              near_f(joints[3].local_bind_transform.row_major[7], 0.40F) &&
                              near_f(joints[4].local_bind_transform.row_major[7], 0.10F) &&
                              near_f(joints[5].local_bind_transform.row_major[7], 0.10F),
                          "LoadSkinnedActorBundle applies clamped positive .BON scales to bind translations");
                }
            }

            const auto named = service->LoadSkinnedActorBundle("MINSK", "HERO");
            Check(named.has_value() && named->has_skeleton && named->total_triangles == 6U,
                  "LoadSkinnedActorBundle resolves explicit model_stem");

            const auto missing = service->LoadSkinnedActorBundle("MINSK", "NO_SUCH_ACTOR");
            Check(!missing && missing.error().code == GameDataErrorCode::MissingRequiredFile,
                  "LoadSkinnedActorBundle returns MissingRequiredFile for unknown model_stem");
        }

        // When both a flat SKL (ranked first) and a vertically continuous SKL exist, Pass B
        // automatic selection still prefers the vertically continuous SKL while preserving
        // explicit stem lookup for the flat SKL.
        const std::string tall_skl_text =
            "HERO_BON\r\n"
            "PRESET0\r\n"
            "TALL_BODY\r\n"
            "HUMANOID.SKEL\r\n"
            "TALL_BODY\r\n"
            "HERO_TEX\r\n"
            "TALL_BODY\r\n"
            "HERO_TEX\r\n"
            "TALL_BODY\r\n"
            "HERO_TEX\r\n"
            "TALL_BODY\r\n"
            "HERO_TEX\r\n";
        std::vector<std::byte> tall_skl_file;
        for (const char ch : tall_skl_text)
            tall_skl_file.push_back(static_cast<std::byte>(ch));
        const bool wrote_pref = write_file(
            root / "GAMEDATA" / "MINSK" / "DATA.HOG",
            build_hog({{"AAA_FLAT.SKL", skl_file},
                       {"ZZZ_TALL.SKL", tall_skl_file},
                       {"HERO_BODY.SKM", skm_file},
                       {"TALL_BODY.SKM", tall_skm_file}}));
        Check(wrote_pref, "Pass B preference fixture written to temp dir");
        if (wrote_pref)
        {
            const auto pref_service = GameDataService::Open(GameDataServiceConfig{.root = root});
            Check(pref_service.has_value(), "GameDataService opens Pass B preference fixture");
            if (pref_service)
            {
                const auto auto_pick = pref_service->LoadSkinnedActorBundle("MINSK");
                const auto explicit_flat = pref_service->LoadSkinnedActorBundle("MINSK", "AAA_FLAT");
                const auto near_bon = [](const float a, const float b) noexcept {
                    const float d = a - b;
                    return d > -1.0e-5F && d < 1.0e-5F;
                };
                const bool auto_has_bon =
                    auto_pick.has_value() && auto_pick->model.skeleton.has_value() &&
                    auto_pick->model.skeleton->joints.size() >= 2U &&
                    near_bon(auto_pick->model.skeleton->joints[1].local_bind_transform.row_major[7],
                             0.20F);
                const bool auto_has_z =
                    auto_pick.has_value() &&
                    std::any_of(auto_pick->model.mesh.positions.begin(),
                                auto_pick->model.mesh.positions.end(),
                                [](const omega::asset::Float3IR& p) { return p.z > 0.0F; });
                Check(auto_pick.has_value() && auto_pick->decoded_part_count == 4U &&
                          auto_pick->total_triangles == 8U && auto_has_bon && auto_has_z &&
                          explicit_flat.has_value() && explicit_flat->decoded_part_count == 3U &&
                          explicit_flat->total_triangles == 6U,
                      "LoadSkinnedActorBundle Pass B prefers vertically continuous SKL over flat SKL");
            }
        }
    }

    std::filesystem::remove_all(root, ec);
}
} // namespace

int main()
{
    TestLimitsValidation();
    TestBuildLevelRenderMeshes();
    TestVertexColorPropagationAndValidation();
    TestVumBlendHintAndFogPropagation();
    TestLoadSkinnedActorBundleSynthetic();
    TestExpandPacked24();
    TestDiagnosticMipLevels();
    TestExpandIndexed8();
    TestExpandIndexed4AndLimits();
    TestOutOfRangeEnumsAndTextureStoreLookup();
    TestMaterialIndexResolutionAndCache();
    TestExpandPacked32();
    TestExpandIndexed8Packed32RoundTrip();
    TestExpandIndexed4Packed32RoundTrip();
    TestExpandPacked32SwizzleFailClosed();

    if (g_failures == 0)
    {
        std::cout << "omega_level_render_bridge_tests: all checks passed\n";
        return 0;
    }
    std::cerr << "omega_level_render_bridge_tests: " << g_failures << " failure(s)\n";
    return 1;
}
