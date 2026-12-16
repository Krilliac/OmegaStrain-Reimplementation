#include "omega/content/game_data_service.h"
#include "omega/content/level_render_bridge.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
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
        Check(m0.positions.size() == 3U && m0.uvs.size() == 3U && m0.indices.size() == 3U,
              "mesh 0 preserves vertex, UV, and index counts");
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
        manifest.texture_sources.push_back(SourceLocator{.game_path = "gamedata/synth/tex.hog"});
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
} // namespace

int main()
{
    TestLimitsValidation();
    TestBuildLevelRenderMeshes();
    TestExpandPacked24();
    TestExpandIndexed8();
    TestExpandIndexed4AndLimits();
    TestOutOfRangeEnumsAndTextureStoreLookup();

    if (g_failures == 0)
    {
        std::cout << "omega_level_render_bridge_tests: all checks passed\n";
        return 0;
    }
    std::cerr << "omega_level_render_bridge_tests: " << g_failures << " failure(s)\n";
    return 1;
}
