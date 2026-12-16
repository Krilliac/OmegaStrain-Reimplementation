#include "omega/content/asset_importer.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace
{
using omega::archive::HogEntry;
using omega::asset::DecodeErrorCode;
using omega::asset::DecodeLimits;
using omega::asset::FrontendVisualDocumentIR;
using omega::asset::FrontendWidgetDocumentIR;
using omega::asset::LevelManifestIR;
using omega::asset::MaterialCatalogIR;
using omega::asset::MonoPcm16IR;
using omega::asset::SourceLocator;
using omega::asset::SpatialMeshIR;
using omega::asset::TextureStorageIR;
using omega::content::AssetFamily;
using omega::content::AssetFamilyName;
using omega::content::AssetImportEligibility;
using omega::content::AssetImportEligibilityName;
using omega::content::AssetImportError;
using omega::content::AssetImportErrorCode;
using omega::content::AssetImportErrorCodeName;
using omega::content::AssetImportOptions;
using omega::content::AssetImportResult;
using omega::content::ClassifyAssetFamilyBySuffix;
using omega::content::ClassifyAssetImportEligibility;
using omega::content::ImportAssetBytes;
using omega::content::PopImportContext;
using omega::retail::FntV3IR;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

void WriteU16(
    std::vector<std::byte>& bytes, const std::size_t offset, const std::uint16_t value)
{
    bytes[offset] = static_cast<std::byte>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
}

void WriteU32(
    std::vector<std::byte>& bytes, const std::size_t offset, const std::uint32_t value)
{
    for (unsigned shift = 0U; shift < 32U; shift += 8U)
        bytes[offset + shift / 8U] = static_cast<std::byte>((value >> shift) & 0xFFU);
}

void WriteBe32(
    std::vector<std::byte>& bytes, const std::size_t offset, const std::uint32_t value)
{
    bytes[offset] = static_cast<std::byte>((value >> 24U) & 0xFFU);
    bytes[offset + 1U] = static_cast<std::byte>((value >> 16U) & 0xFFU);
    bytes[offset + 2U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
    bytes[offset + 3U] = static_cast<std::byte>(value & 0xFFU);
}

void WriteF32(std::vector<std::byte>& bytes, const std::size_t offset, const float value)
{
    WriteU32(bytes, offset, std::bit_cast<std::uint32_t>(value));
}

void WriteText(
    std::vector<std::byte>& bytes, const std::size_t offset, const std::string_view value)
{
    for (std::size_t i = 0U; i < value.size(); ++i)
        bytes[offset + i] = static_cast<std::byte>(static_cast<unsigned char>(value[i]));
}

void AppendU16(std::vector<std::byte>& bytes, const std::uint16_t value)
{
    bytes.push_back(static_cast<std::byte>(value & 0xFFU));
    bytes.push_back(static_cast<std::byte>((value >> 8U) & 0xFFU));
}

void AppendU32(std::vector<std::byte>& bytes, const std::uint32_t value)
{
    for (unsigned shift = 0U; shift < 32U; shift += 8U)
        bytes.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
}

void AppendF32(std::vector<std::byte>& bytes, const float value)
{
    AppendU32(bytes, std::bit_cast<std::uint32_t>(value));
}

void AppendText(std::vector<std::byte>& bytes, const std::string_view text)
{
    for (const char ch : text)
        bytes.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
}

void AppendCString(std::vector<std::byte>& bytes, const std::string_view text)
{
    AppendText(bytes, text);
    bytes.push_back(std::byte{0});
}

void Align4(std::vector<std::byte>& bytes)
{
    while ((bytes.size() % 4U) != 0U)
        bytes.push_back(std::byte{0});
}

void Align16(std::vector<std::byte>& bytes)
{
    while ((bytes.size() % 16U) != 0U)
        bytes.push_back(std::byte{0});
}

// 1. Minimal synthetic COL (1 direct leaf, 1 triangle, 3 vertices).
std::vector<std::byte> MakeSyntheticCol()
{
    std::vector<std::byte> bytes(176U, std::byte{0});
    WriteText(bytes, 0U, "COL");
    bytes[3U] = std::byte{5};
    WriteU32(bytes, 4U, 0U);
    WriteU32(bytes, 8U, 48U);
    WriteU32(bytes, 12U, 1U);
    WriteU32(bytes, 16U, 48U);
    WriteU32(bytes, 20U, 1U);
    WriteU32(bytes, 24U, 96U);
    WriteU32(bytes, 28U, 3U);
    WriteU32(bytes, 32U, 112U);
    WriteU32(bytes, 36U, 160U);
    WriteU32(bytes, 40U, 1U);
    WriteU32(bytes, 44U, 176U);
    // Leaf bounds [0,0,0]..[1,1,0].
    WriteF32(bytes, 48U, 0.0F);
    WriteF32(bytes, 52U, 0.0F);
    WriteF32(bytes, 56U, 0.0F);
    WriteF32(bytes, 60U, 1.0F);
    WriteF32(bytes, 64U, 1.0F);
    WriteF32(bytes, 68U, 1.0F);
    WriteF32(bytes, 72U, 0.0F);
    WriteF32(bytes, 76U, 1.0F);
    WriteU32(bytes, 80U, 1U);
    WriteU32(bytes, 84U, 160U);
    WriteU32(bytes, 96U, 0x7F800000U);
    WriteU16(bytes, 100U, 0U);
    WriteU16(bytes, 102U, 1U);
    WriteU16(bytes, 104U, 2U);
    WriteU16(bytes, 106U, 0xFFFFU);
    WriteU32(bytes, 108U, 0xA5A55A5AU);
    WriteF32(bytes, 112U, 0.0F);
    WriteF32(bytes, 116U, 0.0F);
    WriteF32(bytes, 120U, 0.0F);
    WriteF32(bytes, 124U, 1.0F);
    WriteF32(bytes, 128U, 1.0F);
    WriteF32(bytes, 132U, 0.0F);
    WriteF32(bytes, 136U, 0.0F);
    WriteF32(bytes, 140U, 1.0F);
    WriteF32(bytes, 144U, 0.0F);
    WriteF32(bytes, 148U, 1.0F);
    WriteF32(bytes, 152U, 0.0F);
    WriteF32(bytes, 156U, 1.0F);
    WriteU32(bytes, 160U, 0U);
    return bytes;
}

// 2. Minimal synthetic POP + synthetic DATA.HOG entries.
std::vector<std::byte> MakeSyntheticPop()
{
    std::vector<std::byte> bytes;
    AppendU32(bytes, 70U);
    AppendText(bytes, "TER:");
    AppendU32(bytes, 2U);
    auto append_record = [&](const std::uint32_t kind, const std::uint32_t index,
                             const std::string_view name) {
        AppendU32(bytes, kind);
        AppendU32(bytes, index);
        AppendCString(bytes, name);
        Align4(bytes);
    };
    append_record(4U, 10U, "CELL_A.VUM");
    append_record(9U, 22U, "cell_b.vum");
    AppendText(bytes, "GOB:");
    return bytes;
}

// 3. Minimal synthetic direct-24 TDX (1 block, 1 plane, 16x16).
std::vector<std::byte> MakeSyntheticTdx()
{
    constexpr std::uint16_t kWidth = 16U;
    constexpr std::uint16_t kHeight = 16U;
    constexpr std::uint32_t kDescriptorBytes = 128U;
    constexpr std::uint64_t kPrimaryBase = 0x20U;
    constexpr std::uint64_t kSecondaryBase = 0x20U;
    constexpr std::uint64_t kPrimaryStart = kPrimaryBase + kDescriptorBytes;
    constexpr std::uint64_t kPlaneBytes = static_cast<std::uint64_t>(kWidth) * kHeight * 3U;
    constexpr std::uint32_t kStride = static_cast<std::uint32_t>(kPrimaryStart + kPlaneBytes);

    std::vector<std::byte> bytes(64U + kStride, std::byte{0});
    WriteU16(bytes, 0x00U, 5U);
    WriteU16(bytes, 0x02U, 0U);
    WriteU16(bytes, 0x04U, kWidth);
    WriteU16(bytes, 0x06U, kHeight);
    WriteU16(bytes, 0x08U, 24U);
    WriteU16(bytes, 0x0AU, 0x01U);
    WriteU16(bytes, 0x0CU, 1U);
    WriteU16(bytes, 0x0EU, static_cast<std::uint16_t>(kPlaneBytes / 256U));
    WriteU16(bytes, 0x22U, 1U);
    WriteU16(bytes, 0x24U, 1U);
    WriteU16(bytes, 0x26U, 0U);
    WriteU16(bytes, 0x34U, kDescriptorBytes);
    WriteU16(bytes, 0x36U, 0U);
    WriteU32(bytes, 0x38U, kStride);

    const std::size_t block = 64U;
    WriteU32(bytes, block + 0x18U, static_cast<std::uint32_t>(kPrimaryBase));
    WriteU32(bytes, block + 0x1CU, static_cast<std::uint32_t>(kSecondaryBase));
    WriteU32(bytes, block + 0x00U, 0x20U);
    const std::size_t obj = block + static_cast<std::size_t>(kPrimaryBase + 0x20U);
    WriteU32(bytes, obj + 0x04U, 0x01U << 24U);
    WriteU32(bytes, obj + 0x20U, kWidth);
    WriteU32(bytes, obj + 0x24U, kHeight);
    WriteU32(bytes, obj + 0x40U, static_cast<std::uint32_t>(kPlaneBytes / 4U));
    WriteU32(bytes, obj + 0x54U, 0U);
    for (std::uint64_t i = 0U; i < kPlaneBytes; ++i)
        bytes[block + static_cast<std::size_t>(kPrimaryStart + i)] =
            static_cast<std::byte>(static_cast<std::uint8_t>(0x41U + i));
    return bytes;
}

// 4. Minimal synthetic VUM material catalog (2 names, 2 materials).
std::vector<std::byte> MakeSyntheticVum()
{
    constexpr std::uint32_t kNamesEnd = 132U;
    constexpr std::uint32_t kMaterialsEnd = 316U;
    constexpr std::uint32_t kPayloadA = 368U;
    constexpr std::uint32_t kPayloadB = 384U;
    constexpr std::uint32_t kPrimaryEnd = 432U;
    constexpr std::uint32_t kMetadataT = kMaterialsEnd;
    constexpr std::uint32_t kMetadataQ = kMaterialsEnd + 16U;
    constexpr std::uint32_t kMetadataP = kMaterialsEnd + 32U;
    constexpr std::uint32_t kInactive = 0xFFFFFFFFU;

    std::vector<std::byte> bytes(448U, std::byte{0});
    WriteText(bytes, 0U, "VUMS");
    WriteU32(bytes, 4U, 2U);
    WriteU32(bytes, 12U, 3U);
    WriteU32(bytes, 16U, 1U);
    WriteU32(bytes, 20U, 2U);
    WriteU32(bytes, 24U, 2U);
    WriteU32(bytes, 28U, 1U);
    WriteU32(bytes, 80U, kNamesEnd);
    WriteU32(bytes, 84U, kMaterialsEnd);
    WriteU32(bytes, 88U, kPrimaryEnd);
    WriteU32(bytes, 92U, kPayloadA);
    WriteU32(bytes, 96U, kPayloadB);
    WriteText(bytes, 112U, "BASE.TDX");
    WriteText(bytes, 121U, "DETAIL.TDX");

    auto write_material = [&](const std::size_t off, const std::vector<std::uint32_t>& ids) {
        WriteText(bytes, off, "MTRL");
        WriteU32(bytes, off + 68U, kInactive);
        WriteU32(bytes, off + 84U, kInactive);
        for (std::size_t slot = 0U; slot < 3U; ++slot)
        {
            WriteU32(bytes, off + 56U + slot * 4U, slot < ids.size() ? ids[slot] : kInactive);
            WriteU32(bytes, off + 72U + slot * 4U, kInactive);
        }
        WriteU32(bytes, off + 72U, 2U);
        if (ids.size() == 3U)
        {
            WriteU32(bytes, off + 76U, 12U);
            WriteU32(bytes, off + 80U, 14U);
        }
        WriteU32(bytes, off + 88U, static_cast<std::uint32_t>(ids.size()));
    };
    write_material(kNamesEnd, {0U});
    write_material(kNamesEnd + 92U, {1U, 0U, 1U});

    WriteU32(bytes, kMetadataT + 8U, kMetadataQ);
    WriteU32(bytes, kMetadataQ + 4U, kPayloadA);
    WriteU32(bytes, kPayloadA + 4U, kPayloadB + 16U);
    WriteU32(bytes, kMetadataQ + 12U, kPayloadB + 32U);
    WriteU32(bytes, kMetadataP, kPayloadB + 36U);
    WriteU32(bytes, kMetadataP + 8U, kPayloadB + 40U);
    WriteU32(bytes, kMetadataP + 12U, kPayloadB + 44U);
    return bytes;
}

// 5. Minimal synthetic VAG (1 silent ADPCM frame).
std::vector<std::byte> MakeSyntheticVag()
{
    std::vector<std::byte> bytes(48U + 16U, std::byte{0});
    WriteText(bytes, 0U, "VAGp");
    WriteBe32(bytes, 0x04U, 0x20U);
    WriteBe32(bytes, 0x08U, 0U);
    WriteBe32(bytes, 0x0CU, 16U);
    WriteBe32(bytes, 0x10U, 22050U);
    return bytes;
}

// 6. Minimal synthetic FNT v3 (2 glyphs, no pair table).
std::vector<std::byte> MakeSyntheticFnt()
{
    constexpr std::uint8_t kGlyphCount = 2U;
    constexpr std::size_t kGlyphsOffset = 19U;
    std::vector<std::byte> bytes(kGlyphsOffset + kGlyphCount * 16U + 2U, std::byte{0});
    WriteU16(bytes, 0U, 3U);
    bytes[2U] = std::byte{13U};
    WriteText(bytes, 3U, "SYNTH001.TDX");
    bytes[15U] = std::byte{0};
    bytes[16U] = std::byte{4};
    bytes[17U] = std::byte{8};
    bytes[18U] = std::byte{kGlyphCount};
    for (std::size_t g = 0U; g < kGlyphCount; ++g)
    {
        const std::size_t off = kGlyphsOffset + g * 16U;
        WriteF32(bytes, off + 0U, 0.0F);
        WriteF32(bytes, off + 4U, 0.25F);
        WriteF32(bytes, off + 8U, 0.0F);
        WriteF32(bytes, off + 12U, 0.25F);
    }
    bytes[kGlyphsOffset + kGlyphCount * 16U] = std::byte{0xFC};
    bytes[kGlyphsOffset + kGlyphCount * 16U + 1U] = std::byte{0};
    return bytes;
}

// 7. Minimal synthetic GUI widget document (single undecorated GuiWidget root).
std::vector<std::byte> MakeSyntheticGui()
{
    std::vector<std::byte> bytes = {
        std::byte{'G'}, std::byte{'U'}, std::byte{'I'},
        std::byte{0x7E}, std::byte{0x34}, std::byte{0x12},
    };
    AppendCString(bytes, "GuiWidget");
    AppendCString(bytes, "");
    AppendCString(bytes, "synthetic_root");
    Align4(bytes);
    AppendF32(bytes, 0.0F);
    AppendF32(bytes, 0.0F);
    AppendF32(bytes, 640.0F);
    AppendF32(bytes, 448.0F);
    AppendU16(bytes, 1U); // visible
    AppendU16(bytes, 1U); // enabled
    AppendU16(bytes, 0U); // child count
    Align16(bytes);
    return bytes;
}

// 8. Minimal synthetic IE visual document (root with 0 children, 16-byte aligned).
std::vector<std::byte> MakeSyntheticIe()
{
    std::vector<std::byte> bytes = {
        std::byte{0x11}, std::byte{0x22}, std::byte{0x33}, std::byte{0x44},
    };
    AppendCString(bytes, "synthetic_visual");
    AppendCString(bytes, "");
    Align4(bytes);
    for (unsigned i = 0U; i < 12U; ++i)
        AppendF32(bytes, static_cast<float>(i));
    for (unsigned i = 0U; i < 4U; ++i)
        AppendU32(bytes, 0U);
    AppendU32(bytes, 0U);
    AppendU32(bytes, 0U);
    AppendU32(bytes, 0U); // child count
    Align16(bytes);
    return bytes;
}

void TestSuffixAndEligibilityClassification()
{
    // All 8 canonical cookable families (case-insensitive, with or without leading dot).
    Check(ClassifyAssetFamilyBySuffix(".col") == AssetFamily::Col, ".col -> Col");
    Check(ClassifyAssetFamilyBySuffix("COL") == AssetFamily::Col, "COL -> Col");
    Check(ClassifyAssetFamilyBySuffix(".Pop") == AssetFamily::Pop, ".Pop -> Pop");
    Check(ClassifyAssetFamilyBySuffix(".tdx") == AssetFamily::Tdx, ".tdx -> Tdx");
    Check(ClassifyAssetFamilyBySuffix(".VUM") == AssetFamily::Vum, ".VUM -> Vum");
    Check(ClassifyAssetFamilyBySuffix(".vag") == AssetFamily::Vag, ".vag -> Vag");
    Check(ClassifyAssetFamilyBySuffix(".fnt") == AssetFamily::Fnt, ".fnt -> Fnt");
    Check(ClassifyAssetFamilyBySuffix(".gui") == AssetFamily::Gui, ".gui -> Gui");
    Check(ClassifyAssetFamilyBySuffix(".ie") == AssetFamily::Ie, ".ie -> Ie");

    for (const AssetFamily family : {AssetFamily::Col, AssetFamily::Pop, AssetFamily::Tdx,
             AssetFamily::Vum, AssetFamily::Vag, AssetFamily::Fnt, AssetFamily::Gui,
             AssetFamily::Ie})
    {
        Check(ClassifyAssetImportEligibility(family) ==
                  AssetImportEligibility::CanonicalImportable,
            "canonical family is classified CanonicalImportable");
        Check(!AssetFamilyName(family).empty() && AssetFamilyName(family) != "unknown",
            "canonical family has a stable name");
    }

    // All 4 structural envelopes -> StructuralEnvelopeInspectionOnly.
    for (const std::pair<std::string_view, AssetFamily>& pair :
        std::array<std::pair<std::string_view, AssetFamily>, 4U>{{
            {".lpd", AssetFamily::Lpd},
            {".par", AssetFamily::Par},
            {".skas", AssetFamily::Skas},
            {".vpk", AssetFamily::Vpk},
        }})
    {
        Check(ClassifyAssetFamilyBySuffix(pair.first) == pair.second,
            "structural suffix maps to expected family");
        Check(ClassifyAssetImportEligibility(pair.second) ==
                  AssetImportEligibility::StructuralEnvelopeInspectionOnly,
            "structural envelope family is inspection-only");
    }

    // All 5 passive descriptors -> PassiveDescriptorInspectionOnly.
    for (const std::pair<std::string_view, AssetFamily>& pair :
        std::array<std::pair<std::string_view, AssetFamily>, 5U>{{
            {".ska", AssetFamily::Ska},
            {".skl", AssetFamily::Skl},
            {".skm", AssetFamily::Skm},
            {".so", AssetFamily::So},
            {".tbl", AssetFamily::Tbl},
        }})
    {
        Check(ClassifyAssetFamilyBySuffix(pair.first) == pair.second,
            "passive suffix maps to expected family");
        Check(ClassifyAssetImportEligibility(pair.second) ==
                  AssetImportEligibility::PassiveDescriptorInspectionOnly,
            "passive descriptor family is inspection-only");
    }

    // Unknown / unproven families -> AssetFamily::Unknown -> Unsupported.
    for (const std::string_view suffix :
        {"", ".", ".pf", ".tm2", ".pss", ".hog", ".bin", "..col", "col.bak"})
    {
        Check(ClassifyAssetFamilyBySuffix(suffix) == AssetFamily::Unknown,
            "unregistered or unproven suffix maps to Unknown");
    }
    Check(ClassifyAssetImportEligibility(AssetFamily::Unknown) ==
              AssetImportEligibility::Unsupported,
        "Unknown family is Unsupported");
    Check(ClassifyAssetImportEligibility(static_cast<AssetFamily>(0xFFU)) ==
              AssetImportEligibility::Unsupported,
        "out-of-range AssetFamily enum value is Unsupported");

    Check(AssetImportEligibilityName(AssetImportEligibility::CanonicalImportable) ==
              "canonical-importable" &&
              AssetImportEligibilityName(
                  AssetImportEligibility::StructuralEnvelopeInspectionOnly) ==
                  "structural-envelope-inspection-only" &&
              AssetImportEligibilityName(
                  AssetImportEligibility::PassiveDescriptorInspectionOnly) ==
                  "passive-descriptor-inspection-only" &&
              AssetImportEligibilityName(AssetImportEligibility::Unsupported) == "unsupported",
        "eligibility diagnostic names are stable");
    Check(AssetImportErrorCodeName(AssetImportErrorCode::DecodeFailed) == "decode-failed" &&
              AssetImportErrorCodeName(AssetImportErrorCode::InspectionOnlyNotCookable) ==
                  "inspection-only-not-cookable" &&
              AssetImportErrorCodeName(AssetImportErrorCode::UnsupportedFamily) ==
                  "unsupported-family" &&
              AssetImportErrorCodeName(AssetImportErrorCode::MissingContext) == "missing-context",
        "error code diagnostic names are stable");
}

void TestCanonicalImportsAllEightFamilies()
{
    // 1. COL
    {
        const auto bytes = MakeSyntheticCol();
        const AssetImportResult result = ImportAssetBytes(AssetFamily::Col, bytes);
        Check(result.has_value(), "synthetic COL imports cleanly");
        if (result)
        {
            Check(result->family == AssetFamily::Col, "COL family tag matches");
            const auto* mesh = std::get_if<SpatialMeshIR>(&result->payload);
            Check(mesh != nullptr && mesh->vertices.size() == 3U && mesh->triangles.size() == 1U,
                "COL payload is owned SpatialMeshIR with expected counts");
        }
    }

    // 2. POP (missing context rejected; valid context succeeds)
    {
        const auto bytes = MakeSyntheticPop();
        const AssetImportResult no_ctx = ImportAssetBytes(AssetFamily::Pop, bytes);
        Check(!no_ctx && no_ctx.error().code == AssetImportErrorCode::MissingContext &&
                  !no_ctx.error().decode_error.has_value(),
            "POP without context fails closed with MissingContext");

        const std::vector<HogEntry> entries{
            HogEntry{.name = "cell_a.hog", .offset = 64U, .size = 128U},
            HogEntry{.name = "CELL_B.HOG", .offset = 192U, .size = 256U},
        };
        const AssetImportOptions options{
            .pop_context = PopImportContext{
                .data_hog_entries = entries,
                .data_hog_source = SourceLocator{.game_path = "SYNTH/TEST/DATA.HOG"},
            },
        };
        const AssetImportResult result = ImportAssetBytes(AssetFamily::Pop, bytes, {}, options);
        Check(result.has_value(), "synthetic POP with context imports cleanly");
        if (result)
        {
            Check(result->family == AssetFamily::Pop, "POP family tag matches");
            const auto* manifest = std::get_if<LevelManifestIR>(&result->payload);
            Check(manifest != nullptr && manifest->terrain_cells.size() == 2U,
                "POP payload is owned LevelManifestIR with 2 terrain cells");
        }
    }

    // 3. TDX
    {
        const auto bytes = MakeSyntheticTdx();
        const AssetImportResult result = ImportAssetBytes(AssetFamily::Tdx, bytes);
        Check(result.has_value(), "synthetic TDX imports cleanly");
        if (result)
        {
            Check(result->family == AssetFamily::Tdx, "TDX family tag matches");
            const auto* tex = std::get_if<TextureStorageIR>(&result->payload);
            Check(tex != nullptr && tex->width == 16U && tex->height == 16U,
                "TDX payload is owned TextureStorageIR with 16x16 extent");
        }
    }

    // 4. VUM
    {
        const auto bytes = MakeSyntheticVum();
        const AssetImportResult result = ImportAssetBytes(AssetFamily::Vum, bytes);
        Check(result.has_value(), "synthetic VUM imports cleanly");
        if (result)
        {
            Check(result->family == AssetFamily::Vum, "VUM family tag matches");
            const auto* cat = std::get_if<MaterialCatalogIR>(&result->payload);
            Check(cat != nullptr && cat->names.size() == 2U && cat->materials.size() == 2U,
                "VUM payload is owned MaterialCatalogIR with 2 names and 2 materials");
        }
    }

    // 5. VAG
    {
        const auto bytes = MakeSyntheticVag();
        const AssetImportResult result = ImportAssetBytes(AssetFamily::Vag, bytes);
        Check(result.has_value(), "synthetic VAG imports cleanly");
        if (result)
        {
            Check(result->family == AssetFamily::Vag, "VAG family tag matches");
            const auto* audio = std::get_if<MonoPcm16IR>(&result->payload);
            Check(audio != nullptr && audio->sample_rate_hz == 22050U &&
                      audio->samples.size() == 28U,
                "VAG payload is owned MonoPcm16IR with 28 samples at 22050 Hz");
        }
    }

    // 6. FNT
    {
        const auto bytes = MakeSyntheticFnt();
        const AssetImportResult result = ImportAssetBytes(AssetFamily::Fnt, bytes);
        Check(result.has_value(), "synthetic FNT imports cleanly");
        if (result)
        {
            Check(result->family == AssetFamily::Fnt, "FNT family tag matches");
            const auto* font = std::get_if<FntV3IR>(&result->payload);
            Check(font != nullptr && font->glyphs.size() == 2U &&
                      font->atlas_reference == "SYNTH001.TDX",
                "FNT payload is owned FntV3IR with 2 glyphs");
        }
    }

    // 7. GUI
    {
        const auto bytes = MakeSyntheticGui();
        const AssetImportResult result = ImportAssetBytes(AssetFamily::Gui, bytes);
        Check(result.has_value(), "synthetic GUI imports cleanly");
        if (result)
        {
            Check(result->family == AssetFamily::Gui, "GUI family tag matches");
            const auto* doc = std::get_if<FrontendWidgetDocumentIR>(&result->payload);
            Check(doc != nullptr && doc->root.identifier == "synthetic_root",
                "GUI payload is owned FrontendWidgetDocumentIR");
        }
    }

    // 8. IE
    {
        const auto bytes = MakeSyntheticIe();
        const AssetImportResult result = ImportAssetBytes(AssetFamily::Ie, bytes);
        Check(result.has_value(), "synthetic IE imports cleanly");
        if (result)
        {
            Check(result->family == AssetFamily::Ie, "IE family tag matches");
            const auto* doc = std::get_if<FrontendVisualDocumentIR>(&result->payload);
            Check(doc != nullptr && doc->root.identifier == "synthetic_visual",
                "IE payload is owned FrontendVisualDocumentIR");
        }
    }
}

void TestInspectionOnlyAndUnsupportedFamiliesFailClosed()
{
    const std::vector<std::byte> sample = {std::byte{0x01}, std::byte{0x02}};

    // Structural envelopes (4) and passive descriptors (5) -> InspectionOnlyNotCookable.
    for (const AssetFamily family : {AssetFamily::Lpd, AssetFamily::Par, AssetFamily::Skas,
             AssetFamily::Vpk, AssetFamily::Ska, AssetFamily::Skl, AssetFamily::Skm,
             AssetFamily::So, AssetFamily::Tbl})
    {
        const AssetImportResult result = ImportAssetBytes(family, sample);
        Check(!result && result.error().code == AssetImportErrorCode::InspectionOnlyNotCookable &&
                  !result.error().decode_error.has_value(),
            "inspection-only family fails closed as InspectionOnlyNotCookable");
    }

    // Unknown / unproven / out-of-range -> UnsupportedFamily.
    for (const AssetFamily family :
        {AssetFamily::Unknown, ClassifyAssetFamilyBySuffix(".pf"),
            ClassifyAssetFamilyBySuffix(".tm2"), ClassifyAssetFamilyBySuffix(".pss"),
            static_cast<AssetFamily>(0xFEU)})
    {
        const AssetImportResult result = ImportAssetBytes(family, sample);
        Check(!result && result.error().code == AssetImportErrorCode::UnsupportedFamily &&
                  !result.error().decode_error.has_value(),
            "unknown/unproven family fails closed as UnsupportedFamily");
    }
}

void TestTypedErrorPreservationBudgetsAndPrivacy()
{
    // Malformed / truncated inputs preserve typed DecodeErrorCode and never echo secret markers.
    const std::string canary = "PRIVATE_CANARY_PATH_XYZ";
    std::vector<std::byte> bogus(canary.size());
    for (std::size_t i = 0U; i < canary.size(); ++i)
        bogus[i] = static_cast<std::byte>(static_cast<unsigned char>(canary[i]));

    const AssetImportResult bad_vag = ImportAssetBytes(AssetFamily::Vag, bogus);
    Check(!bad_vag && bad_vag.error().code == AssetImportErrorCode::DecodeFailed &&
              bad_vag.error().decode_error == DecodeErrorCode::Truncated,
        "short VAG input preserves DecodeErrorCode::Truncated");
    if (!bad_vag)
    {
        Check(bad_vag.error().message.find(canary) == std::string::npos,
            "error diagnostic never echoes caller bytes");
    }

    // POP invalid reference error never echoes the caller's game_path.
    const auto pop = MakeSyntheticPop();
    const AssetImportOptions bad_pop_options{
        .pop_context = PopImportContext{
            .data_hog_entries = {},
            .data_hog_source = SourceLocator{.game_path = "../" + canary + "/DATA.HOG"},
        },
    };
    const AssetImportResult bad_pop = ImportAssetBytes(AssetFamily::Pop, pop, {}, bad_pop_options);
    Check(!bad_pop && bad_pop.error().code == AssetImportErrorCode::DecodeFailed &&
              bad_pop.error().decode_error == DecodeErrorCode::InvalidReference,
        "POP with unsafe locator preserves DecodeErrorCode::InvalidReference");
    if (!bad_pop)
    {
        Check(bad_pop.error().message.find(canary) == std::string::npos,
            "POP error diagnostic never echoes caller locator path");
    }

    // Exact tight input budget boundary: size - 1 fails with LimitExceeded, size succeeds.
    const auto vag = MakeSyntheticVag();
    DecodeLimits tight{};
    tight.maximum_input_bytes = vag.size() - 1U;
    const AssetImportResult over_input = ImportAssetBytes(AssetFamily::Vag, vag, tight);
    Check(!over_input && over_input.error().code == AssetImportErrorCode::DecodeFailed &&
              over_input.error().decode_error == DecodeErrorCode::LimitExceeded,
        "input one byte over maximum_input_bytes fails with LimitExceeded");
    tight.maximum_input_bytes = vag.size();
    Check(ImportAssetBytes(AssetFamily::Vag, vag, tight).has_value(),
        "input at exact maximum_input_bytes succeeds");

    // Raised caller limits are clamped to fixed ceilings (cannot widen past 64 MiB default).
    {
        constexpr std::size_t kCeilingBytes = 64U * 1024U * 1024U;
        const std::vector<std::byte> oversized(kCeilingBytes + 1U, std::byte{0});
        DecodeLimits widened{};
        widened.maximum_input_bytes = std::numeric_limits<std::uint64_t>::max();
        widened.maximum_output_bytes = std::numeric_limits<std::uint64_t>::max();
        widened.maximum_scratch_bytes = std::numeric_limits<std::uint64_t>::max();
        widened.maximum_items = std::numeric_limits<std::uint64_t>::max();
        const AssetImportResult clamped = ImportAssetBytes(AssetFamily::Vag, oversized, widened);
        Check(!clamped && clamped.error().code == AssetImportErrorCode::DecodeFailed &&
                  clamped.error().decode_error == DecodeErrorCode::LimitExceeded,
            "widened caller limits are clamped to the fixed input ceiling");
    }

    // Determinism: importing the same fixture twice yields identical results; mutating caller
    // buffer after import does not alter owned payload.
    {
        auto vag_buf = MakeSyntheticVag();
        const AssetImportResult first = ImportAssetBytes(AssetFamily::Vag, vag_buf);
        const AssetImportResult second = ImportAssetBytes(AssetFamily::Vag, vag_buf);
        std::ranges::fill(vag_buf, std::byte{0xFF});
        Check(first.has_value() && second.has_value(), "repeated imports succeed");
        if (first && second)
        {
            const auto* a = std::get_if<MonoPcm16IR>(&first->payload);
            const auto* b = std::get_if<MonoPcm16IR>(&second->payload);
            Check(a != nullptr && b != nullptr && a->sample_rate_hz == b->sample_rate_hz &&
                      a->samples == b->samples,
                "imported payload is deterministic and owns its storage independently");
        }
    }
}
} // namespace

int main()
{
    TestSuffixAndEligibilityClassification();
    TestCanonicalImportsAllEightFamilies();
    TestInspectionOnlyAndUnsupportedFamiliesFailClosed();
    TestTypedErrorPreservationBudgetsAndPrivacy();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " asset importer test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_asset_importer_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
