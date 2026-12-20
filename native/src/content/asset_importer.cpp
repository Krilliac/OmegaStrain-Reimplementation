#include "omega/content/asset_importer.h"

#include "omega/retail/col_spatial_mesh_decoder.h"
#include "omega/retail/frontend_document_decoder.h"
#include "omega/retail/pop_level_manifest_decoder.h"
#include "omega/retail/tdx_texture_storage_decoder.h"
#include "omega/retail/vag_adpcm_decoder.h"
#include "omega/retail/vum_material_catalog_decoder.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace omega::content
{
namespace
{
// Fixed, unraiseable importer ceilings (the asset::DecodeLimits defaults). Caller limits may
// tighten these ceilings but can never widen them.
[[nodiscard]] asset::DecodeLimits TightenToCeilings(
    const asset::DecodeLimits requested) noexcept
{
    const asset::DecodeLimits ceiling{};
    return asset::DecodeLimits{
        .maximum_input_bytes =
            std::min(requested.maximum_input_bytes, ceiling.maximum_input_bytes),
        .maximum_output_bytes =
            std::min(requested.maximum_output_bytes, ceiling.maximum_output_bytes),
        .maximum_scratch_bytes =
            std::min(requested.maximum_scratch_bytes, ceiling.maximum_scratch_bytes),
        .maximum_items = std::min(requested.maximum_items, ceiling.maximum_items),
        .maximum_string_bytes =
            std::min(requested.maximum_string_bytes, ceiling.maximum_string_bytes),
        .maximum_nesting_depth =
            std::min(requested.maximum_nesting_depth, ceiling.maximum_nesting_depth),
    };
}

[[nodiscard]] AssetImportError MakeError(const AssetImportErrorCode code,
    const std::string_view message,
    const std::optional<asset::DecodeErrorCode> decode_error = std::nullopt,
    const std::optional<std::uint64_t> byte_offset = std::nullopt) noexcept
{
    try
    {
        return AssetImportError{
            .code = code,
            .decode_error = decode_error,
            .byte_offset = byte_offset,
            .message = std::string(message),
        };
    }
    catch (...)
    {
        return AssetImportError{
            .code = code,
            .decode_error = decode_error,
            .byte_offset = byte_offset,
            .message = {},
        };
    }
}

// Identity-free fixed diagnostic strings keyed strictly by DecodeErrorCode so no caller path,
// member name, or raw input byte can ever be echoed through an error message.
[[nodiscard]] std::string_view StaticDecodeErrorMessage(
    const asset::DecodeErrorCode code) noexcept
{
    switch (code)
    {
    case asset::DecodeErrorCode::Truncated:
        return "asset import failed: input is truncated";
    case asset::DecodeErrorCode::Malformed:
        return "asset import failed: input is malformed";
    case asset::DecodeErrorCode::Overflow:
        return "asset import failed: arithmetic overflow";
    case asset::DecodeErrorCode::LimitExceeded:
        return "asset import failed: decode budget exceeded";
    case asset::DecodeErrorCode::UnsupportedVariant:
        return "asset import failed: unsupported format variant";
    case asset::DecodeErrorCode::InvalidReference:
        return "asset import failed: invalid asset reference";
    case asset::DecodeErrorCode::DuplicateReference:
        return "asset import failed: duplicate asset reference";
    }
    return "asset import failed: decode error";
}

[[nodiscard]] AssetImportError MapDecodeError(const asset::DecodeError& error) noexcept
{
    return MakeError(AssetImportErrorCode::DecodeFailed,
        StaticDecodeErrorMessage(error.code), error.code, error.byte_offset);
}

template <typename T>
[[nodiscard]] AssetImportResult WrapDecoded(
    const AssetFamily family, asset::DecodeResult<T> decoded) noexcept
{
    if (!decoded)
        return std::unexpected(MapDecodeError(decoded.error()));
    try
    {
        return ImportedAsset{
            .family = family,
            .payload = ImportedAssetPayload(std::move(*decoded)),
        };
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(AssetImportErrorCode::DecodeFailed,
            StaticDecodeErrorMessage(asset::DecodeErrorCode::LimitExceeded),
            asset::DecodeErrorCode::LimitExceeded));
    }
    catch (const std::length_error&)
    {
        return std::unexpected(MakeError(AssetImportErrorCode::DecodeFailed,
            StaticDecodeErrorMessage(asset::DecodeErrorCode::Overflow),
            asset::DecodeErrorCode::Overflow));
    }
    catch (...)
    {
        return std::unexpected(MakeError(AssetImportErrorCode::DecodeFailed,
            StaticDecodeErrorMessage(asset::DecodeErrorCode::Malformed),
            asset::DecodeErrorCode::Malformed));
    }
}

[[nodiscard]] char AsciiLower(const char character) noexcept
{
    if (character >= 'A' && character <= 'Z')
        return static_cast<char>(character - 'A' + 'a');
    return character;
}

[[nodiscard]] bool EqualsAsciiLower(
    const std::string_view input, const std::string_view lower_literal) noexcept
{
    if (input.size() != lower_literal.size())
        return false;
    for (std::size_t index = 0U; index < input.size(); ++index)
    {
        if (AsciiLower(input[index]) != lower_literal[index])
            return false;
    }
    return true;
}

struct SuffixEntry final
{
    std::string_view lower_name;
    AssetFamily family;
};

constexpr std::array<SuffixEntry, 17U> kSuffixTable{{
    {"col", AssetFamily::Col},
    {"pop", AssetFamily::Pop},
    {"tdx", AssetFamily::Tdx},
    {"vum", AssetFamily::Vum},
    {"vag", AssetFamily::Vag},
    {"fnt", AssetFamily::Fnt},
    {"gui", AssetFamily::Gui},
    {"ie", AssetFamily::Ie},
    {"lpd", AssetFamily::Lpd},
    {"par", AssetFamily::Par},
    {"skas", AssetFamily::Skas},
    {"vpk", AssetFamily::Vpk},
    {"ska", AssetFamily::Ska},
    {"skl", AssetFamily::Skl},
    {"skm", AssetFamily::Skm},
    {"so", AssetFamily::So},
    {"tbl", AssetFamily::Tbl},
}};
} // namespace

AssetFamily ClassifyAssetFamilyBySuffix(std::string_view suffix) noexcept
{
    if (suffix.empty())
        return AssetFamily::Unknown;
    if (suffix.front() == '.')
        suffix.remove_prefix(1U);
    if (suffix.empty())
        return AssetFamily::Unknown;
    for (const SuffixEntry& entry : kSuffixTable)
    {
        if (EqualsAsciiLower(suffix, entry.lower_name))
            return entry.family;
    }
    return AssetFamily::Unknown;
}

AssetImportEligibility ClassifyAssetImportEligibility(const AssetFamily family) noexcept
{
    switch (family)
    {
    case AssetFamily::Col:
    case AssetFamily::Pop:
    case AssetFamily::Tdx:
    case AssetFamily::Vum:
    case AssetFamily::Vag:
    case AssetFamily::Fnt:
    case AssetFamily::Gui:
    case AssetFamily::Ie:
        return AssetImportEligibility::CanonicalImportable;
    case AssetFamily::Lpd:
    case AssetFamily::Par:
    case AssetFamily::Skas:
    case AssetFamily::Vpk:
        return AssetImportEligibility::StructuralEnvelopeInspectionOnly;
    case AssetFamily::Ska:
    case AssetFamily::Skl:
    case AssetFamily::Skm:
    case AssetFamily::So:
    case AssetFamily::Tbl:
        return AssetImportEligibility::PassiveDescriptorInspectionOnly;
    case AssetFamily::Unknown:
        return AssetImportEligibility::Unsupported;
    }
    return AssetImportEligibility::Unsupported;
}

std::string_view AssetFamilyName(const AssetFamily family) noexcept
{
    switch (family)
    {
    case AssetFamily::Col:
        return "col";
    case AssetFamily::Pop:
        return "pop";
    case AssetFamily::Tdx:
        return "tdx";
    case AssetFamily::Vum:
        return "vum";
    case AssetFamily::Vag:
        return "vag";
    case AssetFamily::Fnt:
        return "fnt";
    case AssetFamily::Gui:
        return "gui";
    case AssetFamily::Ie:
        return "ie";
    case AssetFamily::Lpd:
        return "lpd";
    case AssetFamily::Par:
        return "par";
    case AssetFamily::Skas:
        return "skas";
    case AssetFamily::Vpk:
        return "vpk";
    case AssetFamily::Ska:
        return "ska";
    case AssetFamily::Skl:
        return "skl";
    case AssetFamily::Skm:
        return "skm";
    case AssetFamily::So:
        return "so";
    case AssetFamily::Tbl:
        return "tbl";
    case AssetFamily::Unknown:
        return "unknown";
    }
    return "unknown";
}

std::string_view AssetImportEligibilityName(
    const AssetImportEligibility eligibility) noexcept
{
    switch (eligibility)
    {
    case AssetImportEligibility::CanonicalImportable:
        return "canonical-importable";
    case AssetImportEligibility::StructuralEnvelopeInspectionOnly:
        return "structural-envelope-inspection-only";
    case AssetImportEligibility::PassiveDescriptorInspectionOnly:
        return "passive-descriptor-inspection-only";
    case AssetImportEligibility::Unsupported:
        return "unsupported";
    }
    return "unsupported";
}

std::string_view AssetImportErrorCodeName(const AssetImportErrorCode code) noexcept
{
    switch (code)
    {
    case AssetImportErrorCode::DecodeFailed:
        return "decode-failed";
    case AssetImportErrorCode::InspectionOnlyNotCookable:
        return "inspection-only-not-cookable";
    case AssetImportErrorCode::UnsupportedFamily:
        return "unsupported-family";
    case AssetImportErrorCode::MissingContext:
        return "missing-context";
    }
    return "unknown";
}

AssetImportResult ImportAssetBytes(const AssetFamily family,
    const std::span<const std::byte> bytes, const asset::DecodeLimits requested_limits,
    const AssetImportOptions& options) noexcept
{
    const AssetImportEligibility eligibility = ClassifyAssetImportEligibility(family);
    if (eligibility == AssetImportEligibility::StructuralEnvelopeInspectionOnly)
    {
        return std::unexpected(MakeError(AssetImportErrorCode::InspectionOnlyNotCookable,
            "structural envelope family is inspection-only and not cookable"));
    }
    if (eligibility == AssetImportEligibility::PassiveDescriptorInspectionOnly)
    {
        return std::unexpected(MakeError(AssetImportErrorCode::InspectionOnlyNotCookable,
            "passive descriptor family is inspection-only and not cookable"));
    }
    if (eligibility != AssetImportEligibility::CanonicalImportable)
    {
        return std::unexpected(MakeError(AssetImportErrorCode::UnsupportedFamily,
            "asset family is unsupported by the canonical importer"));
    }

    const asset::DecodeLimits limits = TightenToCeilings(requested_limits);
    if (bytes.size() > limits.maximum_input_bytes)
    {
        return std::unexpected(MakeError(AssetImportErrorCode::DecodeFailed,
            StaticDecodeErrorMessage(asset::DecodeErrorCode::LimitExceeded),
            asset::DecodeErrorCode::LimitExceeded));
    }

    try
    {
        switch (family)
        {
        case AssetFamily::Col:
            return WrapDecoded(family, retail::DecodeColSpatialMesh(bytes, limits));
        case AssetFamily::Pop:
            if (!options.pop_context.has_value())
            {
                return std::unexpected(MakeError(AssetImportErrorCode::MissingContext,
                    "POP level manifest import requires a DATA.HOG directory context"));
            }
            return WrapDecoded(family,
                retail::DecodePopLevelManifest(bytes, options.pop_context->data_hog_entries,
                    options.pop_context->data_hog_source, limits));
        case AssetFamily::Tdx:
            return WrapDecoded(family, retail::DecodeTdxTextureStorage(bytes, limits));
        case AssetFamily::Vum:
            return WrapDecoded(family, retail::DecodeVumMaterialCatalog(bytes, limits));
        case AssetFamily::Vag:
            return WrapDecoded(family, retail::DecodeVagAdpcm(bytes, limits));
        case AssetFamily::Fnt:
            return WrapDecoded(family, retail::DecodeFntV3(bytes, limits));
        case AssetFamily::Gui:
            return WrapDecoded(family, retail::DecodeGuiFrontend(bytes, limits));
        case AssetFamily::Ie:
            return WrapDecoded(family, retail::DecodeIeFrontend(bytes, limits));
        case AssetFamily::Lpd:
        case AssetFamily::Par:
        case AssetFamily::Skas:
        case AssetFamily::Vpk:
        case AssetFamily::Ska:
        case AssetFamily::Skl:
        case AssetFamily::Skm:
        case AssetFamily::So:
        case AssetFamily::Tbl:
        case AssetFamily::Unknown:
            break;
        }
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(AssetImportErrorCode::DecodeFailed,
            StaticDecodeErrorMessage(asset::DecodeErrorCode::LimitExceeded),
            asset::DecodeErrorCode::LimitExceeded));
    }
    catch (const std::length_error&)
    {
        return std::unexpected(MakeError(AssetImportErrorCode::DecodeFailed,
            StaticDecodeErrorMessage(asset::DecodeErrorCode::Overflow),
            asset::DecodeErrorCode::Overflow));
    }
    catch (...)
    {
        return std::unexpected(MakeError(AssetImportErrorCode::DecodeFailed,
            StaticDecodeErrorMessage(asset::DecodeErrorCode::Malformed),
            asset::DecodeErrorCode::Malformed));
    }

    return std::unexpected(MakeError(AssetImportErrorCode::UnsupportedFamily,
        "asset family is unsupported by the canonical importer"));
}
} // namespace omega::content
