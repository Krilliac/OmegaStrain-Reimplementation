#pragma once

#include "omega/archive/hog_archive.h"
#include "omega/asset/audio_ir.h"
#include "omega/asset/decode.h"
#include "omega/asset/frontend_ir.h"
#include "omega/asset/level_ir.h"
#include "omega/asset/material_catalog_ir.h"
#include "omega/asset/source_locator.h"
#include "omega/asset/spatial_mesh_ir.h"
#include "omega/asset/texture_storage_ir.h"
#include "omega/retail/fnt_v3_decoder.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>

namespace omega::content
{
// SDK-1 Unified Importer Boundary.
//
// Converges eligible canonical semantic decoders behind one deterministic, bounded typed import
// contract while explicitly classifying structural-envelope and passive-descriptor families as
// inspection-only (ineligible for runtime cooking) and unknown/unproven families as unsupported.
//
// Every returned payload is an independently owned value with no pointer, span, or reference to
// caller input bytes. Errors preserve typed DecodeErrorCode values and static identity-free
// messages without echoing filenames, member names, or input bytes.

enum class AssetFamily : std::uint8_t
{
    // Eligible canonical semantic decoders (cookable).
    Col = 0U,
    Pop,
    Tdx,
    Vum,
    Vag,
    Fnt,
    Gui,
    Ie,
    // Structural envelopes (inspection-only, not cookable).
    Lpd,
    Par,
    Skas,
    Vpk,
    // Passive descriptors (inspection-only, not cookable).
    Ska,
    Skl,
    Skm,
    So,
    Tbl,
    // Unknown or unproven families (including .pf, .tm2, .pss, .hog container, etc.).
    Unknown,
};

enum class AssetImportEligibility : std::uint8_t
{
    CanonicalImportable = 0U,
    StructuralEnvelopeInspectionOnly,
    PassiveDescriptorInspectionOnly,
    Unsupported,
};

enum class AssetImportErrorCode : std::uint8_t
{
    DecodeFailed = 0U,
    InspectionOnlyNotCookable,
    UnsupportedFamily,
    MissingContext,
};

struct AssetImportError final
{
    AssetImportErrorCode code = AssetImportErrorCode::DecodeFailed;
    std::optional<asset::DecodeErrorCode> decode_error;
    std::optional<std::uint64_t> byte_offset;
    std::string message;

    [[nodiscard]] bool operator==(const AssetImportError&) const = default;
};

// Context required only when importing AssetFamily::Pop (resolving TER: entries against a
// DATA.HOG directory). Ignored for all other families.
struct PopImportContext final
{
    std::span<const archive::HogEntry> data_hog_entries;
    asset::SourceLocator data_hog_source;
};

struct AssetImportOptions final
{
    std::optional<PopImportContext> pop_context;
};

using ImportedAssetPayload = std::variant<
    asset::SpatialMeshIR,
    asset::LevelManifestIR,
    asset::TextureStorageIR,
    asset::MaterialCatalogIR,
    asset::MonoPcm16IR,
    retail::FntV3IR,
    asset::FrontendWidgetDocumentIR,
    asset::FrontendVisualDocumentIR>;

struct ImportedAsset final
{
    AssetFamily family = AssetFamily::Unknown;
    ImportedAssetPayload payload;
};

using AssetImportResult = std::expected<ImportedAsset, AssetImportError>;

// [any thread; reentrant] Classifies a file extension or dot-prefixed suffix (ASCII
// case-insensitive, e.g. ".col", "COL", ".lpd", ".pf"). Suffixes that are not explicitly
// registered (including ".pf", ".tm2", ".pss", ".hog") map to AssetFamily::Unknown.
[[nodiscard]] AssetFamily ClassifyAssetFamilyBySuffix(std::string_view suffix) noexcept;

// [any thread; reentrant] Returns the SDK-1 eligibility tier for a family. Out-of-range enum
// values return AssetImportEligibility::Unsupported.
[[nodiscard]] AssetImportEligibility ClassifyAssetImportEligibility(AssetFamily family) noexcept;

// [any thread; reentrant] Stable ASCII names for diagnostics and tests (never input-derived).
[[nodiscard]] std::string_view AssetFamilyName(AssetFamily family) noexcept;
[[nodiscard]] std::string_view AssetImportEligibilityName(
    AssetImportEligibility eligibility) noexcept;
[[nodiscard]] std::string_view AssetImportErrorCodeName(AssetImportErrorCode code) noexcept;

// [any thread; reentrant] Deterministic, bounded typed import of an asset byte span.
// - Caller limits can only tighten the fixed decoder ceilings (asset::DecodeLimits defaults);
//   values larger than the default ceilings are clamped before dispatch.
// - Eligible canonical families dispatch to their canonical decoder and return an owned
//   ImportedAsset value.
// - Structural-envelope (.lpd, .par, .skas, .vpk) and passive-descriptor (.ska, .skl, .skm,
//   .so, .tbl) families fail closed with AssetImportErrorCode::InspectionOnlyNotCookable.
// - Unknown/unproven families (.pf, .tm2, .pss, AssetFamily::Unknown, out-of-range values) fail
//   closed with AssetImportErrorCode::UnsupportedFamily.
// - AssetFamily::Pop requires options.pop_context; without it, fails closed with MissingContext.
[[nodiscard]] AssetImportResult ImportAssetBytes(
    AssetFamily family, std::span<const std::byte> bytes, asset::DecodeLimits limits = {},
    const AssetImportOptions& options = {}) noexcept;
} // namespace omega::content
