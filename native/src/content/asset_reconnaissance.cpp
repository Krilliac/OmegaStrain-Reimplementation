#include "omega/content/asset_reconnaissance.h"

#include "omega/archive/hog_archive.h"
#include "omega/asset/decode.h"
#include "omega/asset/pop_terrain_index.h"
#include "omega/retail/col_spatial_mesh_decoder.h"
#include "omega/retail/container_descriptors.h"
#include "omega/retail/fnt_envelope_descriptor.h"
#include "omega/retail/fnt_v3_decoder.h"
#include "omega/retail/frontend_document_decoder.h"
#include "omega/retail/gui_envelope_descriptor.h"
#include "omega/retail/ie_envelope_descriptor.h"
#include "omega/retail/lpd_envelope_decoder.h"
#include "omega/retail/par_text_envelope_decoder.h"
#include "omega/retail/pop_post_terrain_hypothesis_descriptor.h"
#include "omega/retail/ska_container_descriptor.h"
#include "omega/retail/skas_text_envelope_decoder.h"
#include "omega/retail/skl_container_descriptor.h"
#include "omega/retail/skm_container_descriptor.h"
#include "omega/retail/so_module_descriptor.h"
#include "omega/retail/tbl_envelope_descriptor.h"
#include "omega/retail/tdx_texture_storage_decoder.h"
#include "omega/retail/vag_adpcm_decoder.h"
#include "omega/retail/vpk_wrapper_envelope_decoder.h"
#include "omega/retail/vum_material_catalog_decoder.h"
#include "omega/vfs/virtual_file_system.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <limits>
#include <new>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace omega::content
{
namespace
{
// Deterministic 18-family native capability registry matching
// analysis/formats/DECODER-COVERAGE.md:
//   9 CanonicalDecoder  (HOG, POP, COL, TDX, VAG, VUM, GUI, FNT, IE)
//   4 StructuralEnvelope (LPD, PAR, SKAS, VPK)
//   5 PassiveDescriptor  (SKA, SKL, SKM, SO, TBL)
// PSS, PF, and TM2 are deliberately excluded from suffix-wide canonical decoding.
inline constexpr std::array<AssetFormatCapability, kAssetReconRegisteredFamilyCount>
    kFormatRegistry{{
        AssetFormatCapability{
            .family = AssetFormatFamily::Hog,
            .canonical_name = "HOG",
            .canonical_suffix = ".hog",
            .tier = AssetFormatCapabilityTier::CanonicalDecoder,
            .has_passive_fallback = false,
            .is_container = true,
        },
        AssetFormatCapability{
            .family = AssetFormatFamily::Pop,
            .canonical_name = "POP",
            .canonical_suffix = ".pop",
            .tier = AssetFormatCapabilityTier::CanonicalDecoder,
            .has_passive_fallback = true,
            .is_container = false,
        },
        AssetFormatCapability{
            .family = AssetFormatFamily::Col,
            .canonical_name = "COL",
            .canonical_suffix = ".col",
            .tier = AssetFormatCapabilityTier::CanonicalDecoder,
            .has_passive_fallback = true,
            .is_container = false,
        },
        AssetFormatCapability{
            .family = AssetFormatFamily::Tdx,
            .canonical_name = "TDX",
            .canonical_suffix = ".tdx",
            .tier = AssetFormatCapabilityTier::CanonicalDecoder,
            .has_passive_fallback = true,
            .is_container = false,
        },
        AssetFormatCapability{
            .family = AssetFormatFamily::Vag,
            .canonical_name = "VAG",
            .canonical_suffix = ".vag",
            .tier = AssetFormatCapabilityTier::CanonicalDecoder,
            .has_passive_fallback = false,
            .is_container = false,
        },
        AssetFormatCapability{
            .family = AssetFormatFamily::Vum,
            .canonical_name = "VUM",
            .canonical_suffix = ".vum",
            .tier = AssetFormatCapabilityTier::CanonicalDecoder,
            .has_passive_fallback = true,
            .is_container = false,
        },
        AssetFormatCapability{
            .family = AssetFormatFamily::Lpd,
            .canonical_name = "LPD",
            .canonical_suffix = ".lpd",
            .tier = AssetFormatCapabilityTier::StructuralEnvelope,
            .has_passive_fallback = false,
            .is_container = false,
        },
        AssetFormatCapability{
            .family = AssetFormatFamily::Par,
            .canonical_name = "PAR",
            .canonical_suffix = ".par",
            .tier = AssetFormatCapabilityTier::StructuralEnvelope,
            .has_passive_fallback = false,
            .is_container = false,
        },
        AssetFormatCapability{
            .family = AssetFormatFamily::Skas,
            .canonical_name = "SKAS",
            .canonical_suffix = ".skas",
            .tier = AssetFormatCapabilityTier::StructuralEnvelope,
            .has_passive_fallback = false,
            .is_container = false,
        },
        AssetFormatCapability{
            .family = AssetFormatFamily::Vpk,
            .canonical_name = "VPK",
            .canonical_suffix = ".vpk",
            .tier = AssetFormatCapabilityTier::StructuralEnvelope,
            .has_passive_fallback = false,
            .is_container = false,
        },
        AssetFormatCapability{
            .family = AssetFormatFamily::Ska,
            .canonical_name = "SKA",
            .canonical_suffix = ".ska",
            .tier = AssetFormatCapabilityTier::PassiveDescriptor,
            .has_passive_fallback = false,
            .is_container = false,
        },
        AssetFormatCapability{
            .family = AssetFormatFamily::Skl,
            .canonical_name = "SKL",
            .canonical_suffix = ".skl",
            .tier = AssetFormatCapabilityTier::PassiveDescriptor,
            .has_passive_fallback = false,
            .is_container = false,
        },
        AssetFormatCapability{
            .family = AssetFormatFamily::Skm,
            .canonical_name = "SKM",
            .canonical_suffix = ".skm",
            .tier = AssetFormatCapabilityTier::PassiveDescriptor,
            .has_passive_fallback = false,
            .is_container = false,
        },
        AssetFormatCapability{
            .family = AssetFormatFamily::So,
            .canonical_name = "SO",
            .canonical_suffix = ".so",
            .tier = AssetFormatCapabilityTier::PassiveDescriptor,
            .has_passive_fallback = false,
            .is_container = false,
        },
        AssetFormatCapability{
            .family = AssetFormatFamily::Tbl,
            .canonical_name = "TBL",
            .canonical_suffix = ".tbl",
            .tier = AssetFormatCapabilityTier::PassiveDescriptor,
            .has_passive_fallback = false,
            .is_container = false,
        },
        AssetFormatCapability{
            .family = AssetFormatFamily::Gui,
            .canonical_name = "GUI",
            .canonical_suffix = ".gui",
            .tier = AssetFormatCapabilityTier::CanonicalDecoder,
            .has_passive_fallback = true,
            .is_container = false,
        },
        AssetFormatCapability{
            .family = AssetFormatFamily::Fnt,
            .canonical_name = "FNT",
            .canonical_suffix = ".fnt",
            .tier = AssetFormatCapabilityTier::CanonicalDecoder,
            .has_passive_fallback = true,
            .is_container = false,
        },
        AssetFormatCapability{
            .family = AssetFormatFamily::Ie,
            .canonical_name = "IE",
            .canonical_suffix = ".ie",
            .tier = AssetFormatCapabilityTier::CanonicalDecoder,
            .has_passive_fallback = true,
            .is_container = false,
        },
    }};

inline constexpr std::array<std::string_view, 3U> kExcludedNonCanonicalSuffixes{
    ".pss",
    ".pf",
    ".tm2",
};

inline constexpr std::array<std::string_view, 25U> kWindowsReservedStems{
    "aux",  "clock$", "con",  "conin$", "conout$", "nul",  "prn",  "com1", "com2",
    "com3", "com4",   "com5", "com6",   "com7",    "com8", "com9", "lpt1", "lpt2",
    "lpt3", "lpt4",   "lpt5", "lpt6",   "lpt7",    "lpt8", "lpt9",
};

[[nodiscard]] constexpr char AsciiToLower(const char character) noexcept
{
    if (character >= 'A' && character <= 'Z')
        return static_cast<char>(character - 'A' + 'a');
    return character;
}

[[nodiscard]] bool EqualsAsciiCaseInsensitive(const std::string_view left,
                                              const std::string_view right) noexcept
{
    if (left.size() != right.size())
        return false;
    for (std::size_t index = 0U; index < left.size(); ++index)
    {
        if (AsciiToLower(left[index]) != AsciiToLower(right[index]))
            return false;
    }
    return true;
}

[[nodiscard]] bool IsWindowsForbiddenChar(const char character) noexcept
{
    return character == '<' || character == '>' || character == '"' || character == '|' ||
           character == '?' || character == '*' || character == ':';
}

[[nodiscard]] bool IsWindowsReservedStem(const std::string_view component_lower) noexcept
{
    const std::size_t dot_pos = component_lower.find('.');
    const std::string_view stem =
        dot_pos == std::string_view::npos ? component_lower : component_lower.substr(0U, dot_pos);
    for (const std::string_view reserved : kWindowsReservedStems)
    {
        if (stem == reserved)
            return true;
    }
    return false;
}

enum class PathValidationStatus : std::uint8_t
{
    Valid = 0U,
    LengthLimitExceeded,
    UnsafePath,
};

struct ValidatedPath final
{
    PathValidationStatus status = PathValidationStatus::UnsafePath;
    std::string normalized;
};

[[nodiscard]] bool ValidateSingleComponentLower(const std::string_view component_lower) noexcept
{
    if (component_lower.empty())
        return false;
    if (component_lower == "." || component_lower == "..")
        return false;
    if (component_lower.back() == '.' || component_lower.back() == ' ')
        return false;
    if (IsWindowsReservedStem(component_lower))
        return false;
    return true;
}

[[nodiscard]] ValidatedPath ValidateAndNormalizePath(const std::string_view raw,
                                                     const std::uint32_t max_string_bytes,
                                                     const bool allow_separators)
{
    if (raw.size() > static_cast<std::size_t>(max_string_bytes))
    {
        return ValidatedPath{
            .status = PathValidationStatus::LengthLimitExceeded,
            .normalized = {},
        };
    }
    if (raw.empty())
    {
        return ValidatedPath{
            .status = PathValidationStatus::UnsafePath,
            .normalized = {},
        };
    }

    std::string normalized;
    normalized.reserve(raw.size());

    for (const char ch : raw)
    {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte < 0x20U || byte >= 0x7FU)
        {
            return ValidatedPath{.status = PathValidationStatus::UnsafePath, .normalized = {}};
        }
        if (IsWindowsForbiddenChar(ch))
        {
            return ValidatedPath{.status = PathValidationStatus::UnsafePath, .normalized = {}};
        }
        if (ch == '/' || ch == '\\')
        {
            if (!allow_separators)
            {
                return ValidatedPath{.status = PathValidationStatus::UnsafePath, .normalized = {}};
            }
            normalized.push_back('/');
        }
        else
        {
            normalized.push_back(AsciiToLower(ch));
        }
    }

    if (normalized.front() == '/' || normalized.back() == '/')
    {
        return ValidatedPath{.status = PathValidationStatus::UnsafePath, .normalized = {}};
    }

    std::size_t segment_start = 0U;
    while (segment_start < normalized.size())
    {
        const std::size_t slash = normalized.find('/', segment_start);
        const std::size_t segment_end =
            slash == std::string::npos ? normalized.size() : slash;
        const std::string_view segment(
            normalized.data() + segment_start, segment_end - segment_start);
        if (!ValidateSingleComponentLower(segment))
        {
            return ValidatedPath{.status = PathValidationStatus::UnsafePath, .normalized = {}};
        }
        if (slash == std::string::npos)
            break;
        segment_start = slash + 1U;
    }

    // Cross-check against omega::vfs::NormalizeGamePath for full VFS parity.
    const auto vfs_normalized = vfs::NormalizeGamePath(normalized);
    if (!vfs_normalized)
    {
        return ValidatedPath{.status = PathValidationStatus::UnsafePath, .normalized = {}};
    }

    return ValidatedPath{
        .status = PathValidationStatus::Valid,
        .normalized = std::move(normalized),
    };
}

[[nodiscard]] std::string_view ExtractSuffix(const std::string_view normalized_path) noexcept
{
    const std::size_t slash = normalized_path.rfind('/');
    const std::string_view leaf =
        slash == std::string_view::npos ? normalized_path : normalized_path.substr(slash + 1U);
    const std::size_t dot = leaf.rfind('.');
    if (dot == std::string_view::npos || dot == 0U)
        return {};
    return leaf.substr(dot);
}

[[nodiscard]] AssetReconSizeBucket ClassifySizeBucket(const std::uint64_t byte_size) noexcept
{
    if (byte_size == 0U)
        return AssetReconSizeBucket::Empty0;
    if (byte_size <= 64U)
        return AssetReconSizeBucket::Tiny1To64;
    if (byte_size <= 1024U)
        return AssetReconSizeBucket::Small65To1KiB;
    if (byte_size <= 64ULL * 1024ULL)
        return AssetReconSizeBucket::Medium1KiBTo64KiB;
    if (byte_size <= 1024ULL * 1024ULL)
        return AssetReconSizeBucket::Large64KiBTo1MiB;
    if (byte_size <= 64ULL * 1024ULL * 1024ULL)
        return AssetReconSizeBucket::VeryLarge1MiBTo64MiB;
    return AssetReconSizeBucket::HugeOver64MiB;
}

[[nodiscard]] bool IsPrintableAsciiByte(const std::byte value) noexcept
{
    const auto code = std::to_integer<unsigned char>(value);
    return code >= 0x20U && code <= 0x7EU;
}

[[nodiscard]] bool IsTextAsciiByte(const std::byte value) noexcept
{
    const auto code = std::to_integer<unsigned char>(value);
    return (code >= 0x20U && code <= 0x7EU) || code == '\t' || code == '\r' || code == '\n';
}

[[nodiscard]] AssetReconMagicPrefixClass ClassifyMagicPrefix(
    const std::span<const std::byte> bytes) noexcept
{
    if (bytes.empty())
        return AssetReconMagicPrefixClass::Empty;

    const std::size_t prefix_len = std::min<std::size_t>(bytes.size(), 16U);
    const auto prefix = bytes.first(prefix_len);

    bool all_zero = true;
    for (const std::byte value : prefix)
    {
        if (value != std::byte{0})
        {
            all_zero = false;
            break;
        }
    }
    if (all_zero)
        return AssetReconMagicPrefixClass::AllZeroPrefix;

    bool all_text = true;
    for (const std::byte value : prefix)
    {
        if (!IsTextAsciiByte(value))
        {
            all_text = false;
            break;
        }
    }
    if (all_text)
        return AssetReconMagicPrefixClass::PrintableAsciiText;

    if (bytes.size() >= 4U && IsPrintableAsciiByte(bytes[0]) && IsPrintableAsciiByte(bytes[1]) &&
        IsPrintableAsciiByte(bytes[2]) && IsPrintableAsciiByte(bytes[3]))
    {
        return AssetReconMagicPrefixClass::AsciiTag4;
    }

    return AssetReconMagicPrefixClass::BinaryOther;
}

[[nodiscard]] asset::DecodeLimits MakeDecodeLimits(const AssetReconLimits& limits,
                                                   const bool use_skas_default_string,
                                                   const bool use_so_default_string) noexcept
{
    asset::DecodeLimits decode_limits{};
    if (use_skas_default_string)
        decode_limits = retail::DefaultSkasDecodeLimits();
    else if (use_so_default_string)
        decode_limits = retail::DefaultSoDecodeLimits();

    decode_limits.maximum_input_bytes =
        std::min(decode_limits.maximum_input_bytes, limits.max_member_bytes);
    if (!use_skas_default_string && !use_so_default_string)
    {
        decode_limits.maximum_string_bytes =
            std::min(decode_limits.maximum_string_bytes, limits.max_string_bytes);
    }
    else if (limits.max_string_bytes < kAssetReconHardLimits.max_string_bytes)
    {
        decode_limits.maximum_string_bytes =
            std::min(decode_limits.maximum_string_bytes, limits.max_string_bytes);
    }
    return decode_limits;
}

[[nodiscard]] bool HasPrefix4(const std::span<const std::byte> bytes, const std::size_t offset,
                              const char a, const char b, const char c, const char d) noexcept
{
    return offset <= bytes.size() && bytes.size() - offset >= 4U &&
           bytes[offset] == static_cast<std::byte>(a) &&
           bytes[offset + 1U] == static_cast<std::byte>(b) &&
           bytes[offset + 2U] == static_cast<std::byte>(c) &&
           bytes[offset + 3U] == static_cast<std::byte>(d);
}

[[nodiscard]] std::uint32_t ReadLe32(const std::span<const std::byte> bytes,
                                     const std::size_t offset) noexcept
{
    return std::to_integer<std::uint32_t>(bytes[offset]) |
           (std::to_integer<std::uint32_t>(bytes[offset + 1U]) << 8U) |
           (std::to_integer<std::uint32_t>(bytes[offset + 2U]) << 16U) |
           (std::to_integer<std::uint32_t>(bytes[offset + 3U]) << 24U);
}

// Detects unambiguous suffix-vs-content conflict: when a node's declared known
// format fails to parse, check whether the payload cleanly validates as a
// different magic-tagged registered format family.
[[nodiscard]] bool MatchesDistinctUnambiguousFormat(const AssetFormatFamily declared_family,
                                                    const std::span<const std::byte> bytes,
                                                    const AssetReconLimits& limits)
{
    const asset::DecodeLimits decode_limits = MakeDecodeLimits(limits, false, false);

    if (declared_family != AssetFormatFamily::Vag && HasPrefix4(bytes, 0U, 'V', 'A', 'G', 'p'))
    {
        if (retail::DecodeVagAdpcm(bytes, decode_limits).has_value())
            return true;
    }

    if (declared_family != AssetFormatFamily::Pop && bytes.size() >= 16U &&
        ReadLe32(bytes, 0U) == 70U && HasPrefix4(bytes, 4U, 'T', 'E', 'R', ':'))
    {
        asset::PopTerrainParseLimits pop_limits{};
        pop_limits.maximum_name_bytes =
            std::min<std::size_t>(pop_limits.maximum_name_bytes, limits.max_string_bytes);
        if (asset::PopTerrainIndex::Parse(bytes, pop_limits).has_value())
            return true;
    }

    if (declared_family != AssetFormatFamily::Gui && bytes.size() >= 6U &&
        bytes[0] == static_cast<std::byte>('G') && bytes[1] == static_cast<std::byte>('U') &&
        bytes[2] == static_cast<std::byte>('I'))
    {
        if (retail::DecodeGuiFrontend(bytes, decode_limits).has_value())
            return true;
    }

    if (declared_family != AssetFormatFamily::Hog && bytes.size() >= 24U &&
        ReadLe32(bytes, 8U) == 0x14U && ReadLe32(bytes, 4U) > 0U)
    {
        if (archive::HogArchive::FromSpan(bytes, limits.max_member_bytes).has_value())
            return true;
    }

    return false;
}

struct DispatchResult final
{
    AssetReconOutcome outcome = AssetReconOutcome::InternalFailure;
    std::string_view diagnostic_token = "internal_error";
};

[[nodiscard]] DispatchResult MapDecodeError(const AssetFormatFamily family,
                                            const asset::DecodeErrorCode code,
                                            const std::span<const std::byte> bytes,
                                            const AssetReconLimits& limits)
{
    if (code == asset::DecodeErrorCode::LimitExceeded)
        return DispatchResult{AssetReconOutcome::LimitExceeded, "decoder_limit_exceeded"};
    if (MatchesDistinctUnambiguousFormat(family, bytes, limits))
        return DispatchResult{AssetReconOutcome::AmbiguousFormat, "suffix_content_conflict"};
    if (code == asset::DecodeErrorCode::UnsupportedVariant)
        return DispatchResult{AssetReconOutcome::UnsupportedVariant, "unsupported_variant"};
    return DispatchResult{AssetReconOutcome::MalformedKnownFormat, "malformed_known_format"};
}

template <typename PassiveFn>
[[nodiscard]] DispatchResult DispatchMixedCanonical(const AssetFormatFamily family,
                                                    const asset::DecodeErrorCode canonical_error,
                                                    const std::span<const std::byte> bytes,
                                                    const AssetReconLimits& limits,
                                                    const asset::DecodeLimits& decode_limits,
                                                    PassiveFn&& passive_fn)
{
    if (canonical_error == asset::DecodeErrorCode::LimitExceeded)
        return DispatchResult{AssetReconOutcome::LimitExceeded, "decoder_limit_exceeded"};

    if (canonical_error == asset::DecodeErrorCode::UnsupportedVariant)
    {
        const auto passive_result = passive_fn(bytes, decode_limits);
        if (passive_result.has_value())
            return DispatchResult{AssetReconOutcome::PartiallyDecoded, "passive_fallback_ok"};
        if (passive_result.error().code == asset::DecodeErrorCode::LimitExceeded)
            return DispatchResult{AssetReconOutcome::LimitExceeded, "decoder_limit_exceeded"};
        if (MatchesDistinctUnambiguousFormat(family, bytes, limits))
            return DispatchResult{AssetReconOutcome::AmbiguousFormat, "suffix_content_conflict"};
        return DispatchResult{AssetReconOutcome::UnsupportedVariant, "unsupported_variant"};
    }

    return MapDecodeError(family, canonical_error, bytes, limits);
}

[[nodiscard]] DispatchResult DispatchNonHogPayload(const AssetFormatFamily family,
                                                   const std::span<const std::byte> bytes,
                                                   const AssetReconLimits& limits)
{
    const asset::DecodeLimits decode_limits = MakeDecodeLimits(limits, false, false);

    switch (family)
    {
    case AssetFormatFamily::Unknown:
        return DispatchResult{AssetReconOutcome::UnknownFormat, "unknown_suffix"};

    case AssetFormatFamily::Hog:
        return DispatchResult{AssetReconOutcome::InternalFailure, "hog_handled_separately"};

    case AssetFormatFamily::Pop: {
        asset::PopTerrainParseLimits pop_limits{};
        pop_limits.maximum_name_bytes =
            std::min<std::size_t>(pop_limits.maximum_name_bytes, limits.max_string_bytes);
        const auto terrain = asset::PopTerrainIndex::Parse(bytes, pop_limits);
        if (terrain.has_value())
        {
            // PopTerrainIndex::Parse validates TER: through the immediate GOB: tag.
            // If bytes end right after GOB:, the prefix is complete; if trailing
            // post-terrain sections are present, inspect passive hypotheses and report
            // PartiallyDecoded because later sections remain uninterpreted.
            if (terrain->next_section_offset() + 4U == bytes.size())
                return DispatchResult{AssetReconOutcome::CanonicalDecoded, "ok"};

            const auto hypotheses = retail::InspectPopPostTerrainHypotheses(bytes, decode_limits);
            if (!hypotheses.has_value() &&
                hypotheses.error().code == asset::DecodeErrorCode::LimitExceeded)
            {
                return DispatchResult{AssetReconOutcome::LimitExceeded, "decoder_limit_exceeded"};
            }
            return DispatchResult{AssetReconOutcome::PartiallyDecoded, "pop_ter_prefix_only"};
        }
        if (terrain.error().code == asset::PopTerrainParseErrorCode::LimitExceeded)
            return DispatchResult{AssetReconOutcome::LimitExceeded, "decoder_limit_exceeded"};
        if (MatchesDistinctUnambiguousFormat(family, bytes, limits))
            return DispatchResult{AssetReconOutcome::AmbiguousFormat, "suffix_content_conflict"};
        return DispatchResult{AssetReconOutcome::MalformedKnownFormat, "malformed_pop"};
    }

    case AssetFormatFamily::Col: {
        const auto decoded = retail::DecodeColSpatialMesh(bytes, decode_limits);
        if (decoded.has_value())
            return DispatchResult{AssetReconOutcome::CanonicalDecoded, "ok"};
        return DispatchMixedCanonical(
            family, decoded.error().code, bytes, limits, decode_limits, retail::InspectColContainer);
    }

    case AssetFormatFamily::Tdx: {
        const auto decoded = retail::DecodeTdxTextureStorage(bytes, decode_limits);
        if (decoded.has_value())
            return DispatchResult{AssetReconOutcome::CanonicalDecoded, "ok"};
        return DispatchMixedCanonical(
            family, decoded.error().code, bytes, limits, decode_limits, retail::InspectTdxContainer);
    }

    case AssetFormatFamily::Vag: {
        const auto decoded = retail::DecodeVagAdpcm(bytes, decode_limits);
        if (decoded.has_value())
            return DispatchResult{AssetReconOutcome::CanonicalDecoded, "ok"};
        return MapDecodeError(family, decoded.error().code, bytes, limits);
    }

    case AssetFormatFamily::Vum: {
        const auto decoded = retail::DecodeVumMaterialCatalog(bytes, decode_limits);
        if (decoded.has_value())
            return DispatchResult{AssetReconOutcome::CanonicalDecoded, "ok"};
        return DispatchMixedCanonical(
            family, decoded.error().code, bytes, limits, decode_limits, retail::InspectVumContainer);
    }

    case AssetFormatFamily::Gui: {
        const auto decoded = retail::DecodeGuiFrontend(bytes, decode_limits);
        if (decoded.has_value())
            return DispatchResult{AssetReconOutcome::CanonicalDecoded, "ok"};
        return DispatchMixedCanonical(
            family, decoded.error().code, bytes, limits, decode_limits, retail::InspectGuiEnvelope);
    }

    case AssetFormatFamily::Fnt: {
        const auto decoded = retail::DecodeFntV3(bytes, decode_limits);
        if (decoded.has_value())
            return DispatchResult{AssetReconOutcome::CanonicalDecoded, "ok"};
        return DispatchMixedCanonical(
            family, decoded.error().code, bytes, limits, decode_limits, retail::InspectFntEnvelope);
    }

    case AssetFormatFamily::Ie: {
        const auto decoded = retail::DecodeIeFrontend(bytes, decode_limits);
        if (decoded.has_value())
            return DispatchResult{AssetReconOutcome::CanonicalDecoded, "ok"};
        return DispatchMixedCanonical(
            family, decoded.error().code, bytes, limits, decode_limits, retail::InspectIeEnvelope);
    }

    case AssetFormatFamily::Lpd: {
        const auto decoded = retail::DecodeLpdEnvelope(bytes, decode_limits);
        if (decoded.has_value())
            return DispatchResult{AssetReconOutcome::StructuralDecoded, "ok"};
        return MapDecodeError(family, decoded.error().code, bytes, limits);
    }

    case AssetFormatFamily::Par: {
        const auto decoded = retail::DecodeParTextEnvelope(bytes, decode_limits);
        if (decoded.has_value())
            return DispatchResult{AssetReconOutcome::StructuralDecoded, "ok"};
        return MapDecodeError(family, decoded.error().code, bytes, limits);
    }

    case AssetFormatFamily::Skas: {
        const asset::DecodeLimits skas_limits = MakeDecodeLimits(limits, true, false);
        const auto decoded = retail::DecodeSkasTextEnvelope(bytes, skas_limits);
        if (decoded.has_value())
            return DispatchResult{AssetReconOutcome::StructuralDecoded, "ok"};
        return MapDecodeError(family, decoded.error().code, bytes, limits);
    }

    case AssetFormatFamily::Vpk: {
        const auto decoded = retail::DecodeVpkWrapperEnvelope(bytes, decode_limits);
        if (decoded.has_value())
            return DispatchResult{AssetReconOutcome::StructuralDecoded, "ok"};
        return MapDecodeError(family, decoded.error().code, bytes, limits);
    }

    case AssetFormatFamily::Ska: {
        const auto described = retail::InspectSkaContainer(bytes, decode_limits);
        if (described.has_value())
            return DispatchResult{AssetReconOutcome::PassiveDescribed, "ok"};
        return MapDecodeError(family, described.error().code, bytes, limits);
    }

    case AssetFormatFamily::Skl: {
        const auto described = retail::InspectSklContainer(bytes, decode_limits);
        if (described.has_value())
            return DispatchResult{AssetReconOutcome::PassiveDescribed, "ok"};
        return MapDecodeError(family, described.error().code, bytes, limits);
    }

    case AssetFormatFamily::Skm: {
        const auto described = retail::InspectSkmContainer(bytes, decode_limits);
        if (described.has_value())
            return DispatchResult{AssetReconOutcome::PassiveDescribed, "ok"};
        return MapDecodeError(family, described.error().code, bytes, limits);
    }

    case AssetFormatFamily::So: {
        const asset::DecodeLimits so_limits = MakeDecodeLimits(limits, false, true);
        const auto described = retail::InspectSoModule(bytes, so_limits);
        if (described.has_value())
            return DispatchResult{AssetReconOutcome::PassiveDescribed, "ok"};
        return MapDecodeError(family, described.error().code, bytes, limits);
    }

    case AssetFormatFamily::Tbl: {
        const auto described = retail::InspectTblEnvelope(bytes, decode_limits);
        if (described.has_value())
            return DispatchResult{AssetReconOutcome::PassiveDescribed, "ok"};
        return MapDecodeError(family, described.error().code, bytes, limits);
    }
    }

    return DispatchResult{AssetReconOutcome::InternalFailure, "unhandled_family"};
}

[[nodiscard]] AssetReconOutcome MapSourceErrorOutcome(const AssetReconSourceErrorKind kind) noexcept
{
    switch (kind)
    {
    case AssetReconSourceErrorKind::ReadError:
        return AssetReconOutcome::ReadFailed;
    case AssetReconSourceErrorKind::IntegrityError:
        return AssetReconOutcome::IntegrityFailure;
    case AssetReconSourceErrorKind::InternalError:
        return AssetReconOutcome::InternalFailure;
    }
    return AssetReconOutcome::InternalFailure;
}

class ReconExecution final
{
public:
    ReconExecution(const AssetReconTreeSource& source,
                   const AssetReconLimits& limits,
                   AssetReconPrivateReport* private_report,
                   AssetReconObserver* observer)
        : source_(source),
          limits_(limits),
          private_report_(private_report),
          observer_(observer)
    {
        if (private_report_ != nullptr)
            private_report_->Clear();
    }

    [[nodiscard]] AssetReconPublicReport Run()
    {
        EmitObserverEvent(AssetReconObserverEvent{
            .kind = AssetReconObserverEventKind::RunStarted,
            .depth = 0U,
            .byte_size = 0U,
            .family = AssetFormatFamily::Unknown,
            .outcome = AssetReconOutcome::CanonicalDecoded,
        });

        TraverseDirectory(0U, "", 0U);

        FinalizeReport();
        EmitObserverEvent(AssetReconObserverEvent{
            .kind = AssetReconObserverEventKind::RunCompleted,
            .depth = report_.max_depth_reached,
            .byte_size = report_.total_input_bytes_consumed,
            .family = AssetFormatFamily::Unknown,
            .outcome = AssetReconOutcome::CanonicalDecoded,
        });
        return report_;
    }

private:
    void EmitObserverEvent(const AssetReconObserverEvent& event) noexcept
    {
        if (observer_ == nullptr)
            return;

        if (report_.observer_emitted_events >= limits_.max_observer_events)
        {
            ++report_.observer_dropped_events;
            report_.observer_event_limit_hit = true;
            return;
        }

        const bool accepted = observer_->OnEvent(event);
        if (accepted)
            ++report_.observer_emitted_events;
        else
            ++report_.observer_dropped_events;
    }

    void MarkNodeLimitHit(const std::uint32_t depth) noexcept
    {
        const bool first_hit = !report_.node_limit_hit;
        report_.truncated = true;
        report_.node_limit_hit = true;
        if (first_hit)
        {
            EmitObserverEvent(AssetReconObserverEvent{
                .kind = AssetReconObserverEventKind::LimitTriggered,
                .depth = depth,
                .byte_size = 0U,
                .family = AssetFormatFamily::Unknown,
                .outcome = AssetReconOutcome::LimitExceeded,
            });
        }
    }

    void RecordTerminalNode(const std::string_view virtual_path,
                            const std::uint32_t depth,
                            const std::uint64_t byte_size,
                            const AssetFormatFamily family,
                            const AssetReconOutcome outcome,
                            const AssetReconSizeBucket size_bucket,
                            const AssetReconMagicPrefixClass magic_class,
                            const bool is_container,
                            const std::string_view diagnostic_token)
    {
        ++report_.discovered_nodes;
        ++report_.outcome_counts[static_cast<std::size_t>(outcome)];
        ++report_.family_counts[static_cast<std::size_t>(family)];
        if (depth > report_.max_depth_reached)
            report_.max_depth_reached = depth;

        if (outcome == AssetReconOutcome::UnknownFormat)
        {
            ++report_.unknown_cohort.total_unknown_nodes;
            if (byte_size <=
                std::numeric_limits<std::uint64_t>::max() - report_.unknown_cohort.total_unknown_bytes)
            {
                report_.unknown_cohort.total_unknown_bytes += byte_size;
            }
            else
            {
                report_.unknown_cohort.total_unknown_bytes =
                    std::numeric_limits<std::uint64_t>::max();
            }
            ++report_.unknown_cohort.size_bucket_counts[static_cast<std::size_t>(size_bucket)];
            ++report_.unknown_cohort
                  .magic_prefix_class_counts[static_cast<std::size_t>(magic_class)];
        }

        if (private_report_ != nullptr)
        {
            if (private_report_->records.size() < limits_.max_report_records)
            {
                private_report_->records.push_back(AssetReconPrivateRecord{
                    .owner_private_virtual_path = std::string(virtual_path),
                    .depth = depth,
                    .byte_size = byte_size,
                    .family = family,
                    .outcome = outcome,
                    .size_bucket = size_bucket,
                    .magic_prefix_class = magic_class,
                    .is_container = is_container,
                    .diagnostic_token = std::string(diagnostic_token),
                });
            }
            else
            {
                ++private_report_->dropped_records;
                private_report_->truncated = true;
                report_.report_record_limit_hit = true;
            }
        }

        EmitObserverEvent(AssetReconObserverEvent{
            .kind = AssetReconObserverEventKind::NodeCompleted,
            .depth = depth,
            .byte_size = byte_size,
            .family = family,
            .outcome = outcome,
        });
    }

    [[nodiscard]] std::uint64_t ProcessedBudgetNodes() const noexcept
    {
        if (report_.directories_traversed >
            std::numeric_limits<std::uint64_t>::max() - report_.discovered_nodes)
        {
            return std::numeric_limits<std::uint64_t>::max();
        }
        return report_.discovered_nodes + report_.directories_traversed;
    }

    void AddEnumerated(const std::uint64_t count) noexcept
    {
        if (count <= std::numeric_limits<std::uint64_t>::max() - report_.enumerated_nodes)
            report_.enumerated_nodes += count;
        else
            report_.enumerated_nodes = std::numeric_limits<std::uint64_t>::max();
    }

    void AddSkippedByLimit(const std::uint64_t count) noexcept
    {
        if (count <= std::numeric_limits<std::uint64_t>::max() - report_.skipped_by_limit)
            report_.skipped_by_limit += count;
        else
            report_.skipped_by_limit = std::numeric_limits<std::uint64_t>::max();
    }

    void FinalizeReport() noexcept
    {
        report_.reconciled = report_.Reconciles();
    }

    void TraverseDirectory(const std::uint64_t directory_node_id,
                           const std::string_view parent_virtual_path,
                           const std::uint32_t depth)
    {
        const bool is_root = (depth == 0U && parent_virtual_path.empty());
        if (!visited_directories_.insert(directory_node_id).second)
        {
            if (is_root)
                AddEnumerated(1U);
            if (ProcessedBudgetNodes() >= limits_.max_nodes)
            {
                AddSkippedByLimit(1U);
                MarkNodeLimitHit(depth);
                return;
            }
            RecordTerminalNode(parent_virtual_path, depth, 0U, AssetFormatFamily::Unknown,
                               AssetReconOutcome::IntegrityFailure, AssetReconSizeBucket::Empty0,
                               AssetReconMagicPrefixClass::Empty, false, "directory_cycle");
            return;
        }

        std::expected<std::vector<AssetReconTreeEntry>, AssetReconSourceError> listed =
            std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::InternalError, "list_not_called"});
        try
        {
            listed = source_.ListChildren(directory_node_id);
        }
        catch (const std::bad_alloc&)
        {
            if (is_root)
                AddEnumerated(1U);
            if (ProcessedBudgetNodes() >= limits_.max_nodes)
            {
                AddSkippedByLimit(1U);
                MarkNodeLimitHit(depth);
                return;
            }
            RecordTerminalNode(parent_virtual_path, depth, 0U, AssetFormatFamily::Unknown,
                               AssetReconOutcome::InternalFailure, AssetReconSizeBucket::Empty0,
                               AssetReconMagicPrefixClass::Empty, false, "bad_alloc");
            return;
        }
        catch (...)
        {
            if (is_root)
                AddEnumerated(1U);
            if (ProcessedBudgetNodes() >= limits_.max_nodes)
            {
                AddSkippedByLimit(1U);
                MarkNodeLimitHit(depth);
                return;
            }
            RecordTerminalNode(parent_virtual_path, depth, 0U, AssetFormatFamily::Unknown,
                               AssetReconOutcome::InternalFailure, AssetReconSizeBucket::Empty0,
                               AssetReconMagicPrefixClass::Empty, false, "source_exception");
            return;
        }

        if (!listed.has_value())
        {
            if (is_root)
                AddEnumerated(1U);
            if (ProcessedBudgetNodes() >= limits_.max_nodes)
            {
                AddSkippedByLimit(1U);
                MarkNodeLimitHit(depth);
                return;
            }
            const AssetReconOutcome outcome = MapSourceErrorOutcome(listed.error().kind);
            RecordTerminalNode(parent_virtual_path, depth, 0U, AssetFormatFamily::Unknown, outcome,
                               AssetReconSizeBucket::Empty0, AssetReconMagicPrefixClass::Empty,
                               false, listed.error().diagnostic_token);
            return;
        }

        // Child directory succeeded listing: account for it in directories_traversed
        // and charge every enumerated child entry independently before processing.
        if (!is_root)
            ++report_.directories_traversed;
        const std::uint64_t listed_count = static_cast<std::uint64_t>(listed->size());
        AddEnumerated(listed_count);
        if (listed_count == 0U)
            return;

        // Guard against unbounded reserve on custom sources returning huge vectors.
        const std::uint64_t max_preparable = limits_.max_nodes + 1U;
        if (listed_count > max_preparable)
        {
            const std::uint64_t dropped = listed_count - max_preparable;
            listed->resize(static_cast<std::size_t>(max_preparable));
            AddSkippedByLimit(dropped);
            MarkNodeLimitHit(depth);
        }

        struct PreparedEntry final
        {
            AssetReconTreeEntry entry;
            ValidatedPath path_check;
            std::string sort_key;
        };

        std::vector<PreparedEntry> prepared;
        prepared.reserve(listed->size());
        std::unordered_map<std::string, std::size_t> normalized_counts;
        normalized_counts.reserve(listed->size());

        for (auto& entry : *listed)
        {
            ValidatedPath check =
                ValidateAndNormalizePath(entry.name, limits_.max_string_bytes, false);
            std::string sort_key = check.status == PathValidationStatus::Valid
                                       ? check.normalized
                                       : entry.name;
            if (check.status == PathValidationStatus::Valid)
                ++normalized_counts[check.normalized];
            prepared.push_back(PreparedEntry{
                .entry = std::move(entry),
                .path_check = std::move(check),
                .sort_key = std::move(sort_key),
            });
        }

        std::sort(prepared.begin(), prepared.end(),
                  [](const PreparedEntry& left, const PreparedEntry& right) {
                      if (left.sort_key != right.sort_key)
                          return left.sort_key < right.sort_key;
                      if (left.entry.name != right.entry.name)
                          return left.entry.name < right.entry.name;
                      return left.entry.node_id < right.entry.node_id;
                  });

        for (std::size_t item_index = 0U; item_index < prepared.size(); ++item_index)
        {
            if (ProcessedBudgetNodes() >= limits_.max_nodes)
            {
                AddSkippedByLimit(static_cast<std::uint64_t>(prepared.size() - item_index));
                MarkNodeLimitHit(depth);
                return;
            }
            const PreparedEntry& item = prepared[item_index];

            const std::string display_path =
                parent_virtual_path.empty()
                    ? (item.path_check.status == PathValidationStatus::Valid
                           ? item.path_check.normalized
                           : std::string("<unsafe>"))
                    : (std::string(parent_virtual_path) + "/" +
                       (item.path_check.status == PathValidationStatus::Valid
                            ? item.path_check.normalized
                            : std::string("<unsafe>")));

            if (item.entry.is_symlink_or_reparse)
            {
                RecordTerminalNode(display_path, depth, item.entry.byte_size,
                                   AssetFormatFamily::Unknown, AssetReconOutcome::IntegrityFailure,
                                   ClassifySizeBucket(item.entry.byte_size),
                                   AssetReconMagicPrefixClass::Empty, false,
                                   "symlink_or_reparse_rejected");
                continue;
            }

            if (item.path_check.status == PathValidationStatus::LengthLimitExceeded)
            {
                report_.truncated = true;
                report_.string_bytes_limit_hit = true;
                RecordTerminalNode("<string_limit>", depth, item.entry.byte_size,
                                   AssetFormatFamily::Unknown, AssetReconOutcome::LimitExceeded,
                                   ClassifySizeBucket(item.entry.byte_size),
                                   AssetReconMagicPrefixClass::Empty, false, "string_bytes_limit");
                continue;
            }

            if (item.path_check.status == PathValidationStatus::UnsafePath)
            {
                RecordTerminalNode(display_path, depth, item.entry.byte_size,
                                   AssetFormatFamily::Unknown, AssetReconOutcome::IntegrityFailure,
                                   ClassifySizeBucket(item.entry.byte_size),
                                   AssetReconMagicPrefixClass::Empty, false,
                                   "unsafe_path_component");
                continue;
            }

            if (display_path.size() > static_cast<std::size_t>(limits_.max_string_bytes))
            {
                report_.truncated = true;
                report_.string_bytes_limit_hit = true;
                RecordTerminalNode("<string_limit>", depth, item.entry.byte_size,
                                   AssetFormatFamily::Unknown, AssetReconOutcome::LimitExceeded,
                                   ClassifySizeBucket(item.entry.byte_size),
                                   AssetReconMagicPrefixClass::Empty, false,
                                   "virtual_path_string_limit");
                continue;
            }

            if (normalized_counts[item.path_check.normalized] > 1U)
            {
                RecordTerminalNode(display_path, depth, item.entry.byte_size,
                                   AssetFormatFamily::Unknown, AssetReconOutcome::IntegrityFailure,
                                   ClassifySizeBucket(item.entry.byte_size),
                                   AssetReconMagicPrefixClass::Empty, false,
                                   "normalized_path_collision");
                continue;
            }

            if (item.entry.kind == AssetReconNodeKind::Directory)
            {
                if (depth >= limits_.max_depth)
                {
                    report_.truncated = true;
                    report_.depth_limit_hit = true;
                    RecordTerminalNode(display_path, depth, 0U, AssetFormatFamily::Unknown,
                                       AssetReconOutcome::LimitExceeded,
                                       AssetReconSizeBucket::Empty0,
                                       AssetReconMagicPrefixClass::Empty, false, "depth_limit");
                    continue;
                }
                TraverseDirectory(item.entry.node_id, display_path, depth + 1U);
                continue;
            }

            ProcessFileNode(item.entry, display_path, item.path_check.normalized, depth);
        }
    }

    void ProcessFileNode(const AssetReconTreeEntry& entry,
                         const std::string_view virtual_path,
                         const std::string_view normalized_name,
                         const std::uint32_t depth)
    {
        const std::string_view suffix = ExtractSuffix(normalized_name);
        const std::optional<AssetFormatCapability> capability = FindAssetFormatBySuffix(suffix);
        const AssetFormatFamily family =
            capability.has_value() ? capability->family : AssetFormatFamily::Unknown;
        const bool is_container = capability.has_value() && capability->is_container;
        const AssetReconSizeBucket size_bucket = ClassifySizeBucket(entry.byte_size);

        if (entry.byte_size > limits_.max_member_bytes)
        {
            report_.truncated = true;
            report_.member_bytes_limit_hit = true;
            RecordTerminalNode(virtual_path, depth, entry.byte_size, family,
                               AssetReconOutcome::LimitExceeded, size_bucket,
                               AssetReconMagicPrefixClass::Empty, is_container,
                               "member_bytes_limit");
            return;
        }

        if (entry.byte_size > limits_.max_input_bytes - report_.total_input_bytes_consumed)
        {
            report_.truncated = true;
            report_.input_bytes_limit_hit = true;
            RecordTerminalNode(virtual_path, depth, entry.byte_size, family,
                               AssetReconOutcome::LimitExceeded, size_bucket,
                               AssetReconMagicPrefixClass::Empty, is_container,
                               "input_bytes_limit");
            return;
        }

        std::expected<std::vector<std::byte>, AssetReconSourceError> read_result =
            std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::InternalError, "read_not_called"});
        try
        {
            const std::uint64_t read_cap = std::min(entry.byte_size, limits_.max_member_bytes);
            read_result = source_.ReadFile(entry.node_id, read_cap);
        }
        catch (const std::bad_alloc&)
        {
            RecordTerminalNode(virtual_path, depth, entry.byte_size, family,
                               AssetReconOutcome::InternalFailure, size_bucket,
                               AssetReconMagicPrefixClass::Empty, is_container, "bad_alloc");
            return;
        }
        catch (...)
        {
            RecordTerminalNode(virtual_path, depth, entry.byte_size, family,
                               AssetReconOutcome::InternalFailure, size_bucket,
                               AssetReconMagicPrefixClass::Empty, is_container,
                               "source_exception");
            return;
        }

        if (!read_result.has_value())
        {
            RecordTerminalNode(virtual_path, depth, entry.byte_size, family,
                               MapSourceErrorOutcome(read_result.error().kind), size_bucket,
                               AssetReconMagicPrefixClass::Empty, is_container,
                               read_result.error().diagnostic_token);
            return;
        }

        const std::vector<std::byte>& bytes = *read_result;
        if (bytes.size() != entry.byte_size)
        {
            RecordTerminalNode(virtual_path, depth, static_cast<std::uint64_t>(bytes.size()),
                               family, AssetReconOutcome::IntegrityFailure,
                               ClassifySizeBucket(static_cast<std::uint64_t>(bytes.size())),
                               AssetReconMagicPrefixClass::Empty, is_container,
                               "file_size_mismatch");
            return;
        }

        report_.total_input_bytes_consumed += static_cast<std::uint64_t>(bytes.size());
        ProcessPayloadBytes(virtual_path, family, bytes, depth, false);
    }

    void ProcessPayloadBytes(const std::string_view virtual_path,
                             const AssetFormatFamily family,
                             const std::span<const std::byte> bytes,
                             const std::uint32_t depth,
                             const bool is_nested_hog_member)
    {
        const auto byte_size = static_cast<std::uint64_t>(bytes.size());
        const AssetReconSizeBucket size_bucket = ClassifySizeBucket(byte_size);
        const AssetReconMagicPrefixClass magic_class = ClassifyMagicPrefix(bytes);

        if (family == AssetFormatFamily::Hog)
        {
            ProcessHogPayload(virtual_path, bytes, depth, is_nested_hog_member, size_bucket,
                              magic_class);
            return;
        }

        DispatchResult dispatched{};
        try
        {
            dispatched = DispatchNonHogPayload(family, bytes, limits_);
        }
        catch (const std::bad_alloc&)
        {
            dispatched = DispatchResult{AssetReconOutcome::InternalFailure, "bad_alloc"};
        }
        catch (...)
        {
            dispatched = DispatchResult{AssetReconOutcome::InternalFailure, "decoder_exception"};
        }

        RecordTerminalNode(virtual_path, depth, byte_size, family, dispatched.outcome, size_bucket,
                           magic_class, false, dispatched.diagnostic_token);
    }

    void ProcessHogPayload(const std::string_view virtual_path,
                           const std::span<const std::byte> bytes,
                           const std::uint32_t depth,
                           const bool is_nested_hog_member,
                           const AssetReconSizeBucket size_bucket,
                           const AssetReconMagicPrefixClass magic_class)
    {
        const auto byte_size = static_cast<std::uint64_t>(bytes.size());

        std::expected<archive::HogArchive, std::string> parsed =
            std::unexpected(std::string("unparsed"));
        try
        {
            if (is_nested_hog_member)
            {
                parsed = archive::HogArchive::FromSpan(bytes, limits_.max_member_bytes);
            }
            else
            {
                std::vector<std::byte> owned(bytes.begin(), bytes.end());
                parsed = archive::HogArchive::FromBytes(std::move(owned));
            }
        }
        catch (const std::bad_alloc&)
        {
            RecordTerminalNode(virtual_path, depth, byte_size, AssetFormatFamily::Hog,
                               AssetReconOutcome::InternalFailure, size_bucket, magic_class, true,
                               "bad_alloc");
            return;
        }
        catch (...)
        {
            RecordTerminalNode(virtual_path, depth, byte_size, AssetFormatFamily::Hog,
                               AssetReconOutcome::InternalFailure, size_bucket, magic_class, true,
                               "hog_exception");
            return;
        }

        if (!parsed.has_value())
        {
            const AssetReconOutcome outcome =
                MatchesDistinctUnambiguousFormat(AssetFormatFamily::Hog, bytes, limits_)
                    ? AssetReconOutcome::AmbiguousFormat
                    : AssetReconOutcome::MalformedKnownFormat;
            const std::string_view token =
                outcome == AssetReconOutcome::AmbiguousFormat ? "suffix_content_conflict"
                                                              : "malformed_hog";
            RecordTerminalNode(virtual_path, depth, byte_size, AssetFormatFamily::Hog, outcome,
                               size_bucket, magic_class, true, token);
            return;
        }

        // Preflight EVERY HOG member before publishing the container as canonical:
        // zero partial canonical publication on unsafe paths, malformed ranges, or
        // normalized case/separator collisions inside the archive.
        struct PreparedHogMember final
        {
            std::size_t entry_index = 0U;
            std::string normalized_name;
            std::uint64_t member_size = 0U;
        };

        const auto entries = parsed->entries();
        std::vector<PreparedHogMember> members;
        members.reserve(entries.size());
        std::unordered_map<std::string, std::size_t> normalized_seen;
        normalized_seen.reserve(entries.size());

        for (std::size_t index = 0U; index < entries.size(); ++index)
        {
            const archive::HogEntry& member = entries[index];
            if (member.offset < parsed->header().data_offset ||
                member.offset > parsed->logical_size() ||
                member.size > parsed->logical_size() - member.offset)
            {
                RecordTerminalNode(virtual_path, depth, byte_size, AssetFormatFamily::Hog,
                                   AssetReconOutcome::IntegrityFailure, size_bucket, magic_class,
                                   true, "malformed_hog_member_range");
                return;
            }

            // Validate member path safety against hard ceiling first so unsafe paths
            // and collisions fail closed before child traversal.
            ValidatedPath path_check = ValidateAndNormalizePath(
                member.name, kAssetReconHardLimits.max_string_bytes, true);
            if (path_check.status != PathValidationStatus::Valid)
            {
                RecordTerminalNode(virtual_path, depth, byte_size, AssetFormatFamily::Hog,
                                   AssetReconOutcome::IntegrityFailure, size_bucket, magic_class,
                                   true, "unsafe_hog_member_path");
                return;
            }

            if (!normalized_seen.emplace(path_check.normalized, index).second)
            {
                RecordTerminalNode(virtual_path, depth, byte_size, AssetFormatFamily::Hog,
                                   AssetReconOutcome::IntegrityFailure, size_bucket, magic_class,
                                   true, "hog_normalized_collision");
                return;
            }

            members.push_back(PreparedHogMember{
                .entry_index = index,
                .normalized_name = std::move(path_check.normalized),
                .member_size = member.size,
            });
        }

        std::sort(members.begin(), members.end(),
                  [](const PreparedHogMember& left, const PreparedHogMember& right) {
                      if (left.normalized_name != right.normalized_name)
                          return left.normalized_name < right.normalized_name;
                      return left.entry_index < right.entry_index;
                  });

        // Container passed complete structural + integrity validation; publish it now.
        RecordTerminalNode(virtual_path, depth, byte_size, AssetFormatFamily::Hog,
                           AssetReconOutcome::CanonicalDecoded, size_bucket, magic_class, true,
                           "ok");

        AddEnumerated(static_cast<std::uint64_t>(members.size()));
        for (std::size_t member_idx = 0U; member_idx < members.size(); ++member_idx)
        {
            if (ProcessedBudgetNodes() >= limits_.max_nodes)
            {
                AddSkippedByLimit(static_cast<std::uint64_t>(members.size() - member_idx));
                MarkNodeLimitHit(depth + 1U);
                return;
            }
            const PreparedHogMember& member = members[member_idx];

            const std::uint32_t child_depth = depth + 1U;
            const std::string_view suffix = ExtractSuffix(member.normalized_name);
            const std::optional<AssetFormatCapability> capability = FindAssetFormatBySuffix(suffix);
            const AssetFormatFamily child_family =
                capability.has_value() ? capability->family : AssetFormatFamily::Unknown;
            const bool child_is_container = capability.has_value() && capability->is_container;
            const AssetReconSizeBucket child_size_bucket = ClassifySizeBucket(member.member_size);

            if (child_depth > limits_.max_depth)
            {
                report_.truncated = true;
                report_.depth_limit_hit = true;
                RecordTerminalNode("<depth_limit>", child_depth, member.member_size, child_family,
                                   AssetReconOutcome::LimitExceeded, child_size_bucket,
                                   AssetReconMagicPrefixClass::Empty, child_is_container,
                                   "depth_limit");
                continue;
            }

            const std::size_t joined_length =
                virtual_path.size() + 2U + member.normalized_name.size();
            if (member.normalized_name.size() > static_cast<std::size_t>(limits_.max_string_bytes) ||
                joined_length > static_cast<std::size_t>(limits_.max_string_bytes))
            {
                report_.truncated = true;
                report_.string_bytes_limit_hit = true;
                RecordTerminalNode("<string_limit>", child_depth, member.member_size, child_family,
                                   AssetReconOutcome::LimitExceeded, child_size_bucket,
                                   AssetReconMagicPrefixClass::Empty, child_is_container,
                                   "string_bytes_limit");
                continue;
            }

            std::string child_virtual_path;
            child_virtual_path.reserve(joined_length);
            child_virtual_path.append(virtual_path);
            child_virtual_path.append("::");
            child_virtual_path.append(member.normalized_name);

            if (member.member_size > limits_.max_member_bytes)
            {
                report_.truncated = true;
                report_.member_bytes_limit_hit = true;
                RecordTerminalNode(child_virtual_path, child_depth, member.member_size,
                                   child_family, AssetReconOutcome::LimitExceeded,
                                   child_size_bucket, AssetReconMagicPrefixClass::Empty,
                                   child_is_container, "member_bytes_limit");
                continue;
            }

            if (member.member_size > limits_.max_input_bytes - report_.total_input_bytes_consumed)
            {
                report_.truncated = true;
                report_.input_bytes_limit_hit = true;
                RecordTerminalNode(child_virtual_path, child_depth, member.member_size,
                                   child_family, AssetReconOutcome::LimitExceeded,
                                   child_size_bucket, AssetReconMagicPrefixClass::Empty,
                                   child_is_container, "input_bytes_limit");
                continue;
            }

            const std::span<const std::byte> payload = parsed->payload(entries[member.entry_index]);
            if (payload.size() != member.member_size)
            {
                RecordTerminalNode(child_virtual_path, child_depth, member.member_size,
                                   child_family, AssetReconOutcome::IntegrityFailure,
                                   child_size_bucket, AssetReconMagicPrefixClass::Empty,
                                   child_is_container, "malformed_hog_member_range");
                continue;
            }

            report_.total_input_bytes_consumed += member.member_size;
            ProcessPayloadBytes(child_virtual_path, child_family, payload, child_depth, true);
        }
    }

    const AssetReconTreeSource& source_;
    AssetReconLimits limits_;
    AssetReconPrivateReport* private_report_ = nullptr;
    AssetReconObserver* observer_ = nullptr;
    std::unordered_set<std::uint64_t> visited_directories_;
    AssetReconPublicReport report_{};
};

class FilesystemTreeSource final : public AssetReconTreeSource
{
public:
    explicit FilesystemTreeSource(std::filesystem::path root_directory)
    {
        paths_.push_back(std::move(root_directory));
    }

    [[nodiscard]] std::expected<std::vector<AssetReconTreeEntry>, AssetReconSourceError>
    ListChildren(const std::uint64_t directory_node_id) const override
    {
        if (directory_node_id >= paths_.size())
        {
            return std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::InternalError, "invalid_fs_node_id"});
        }

        const std::filesystem::path directory_path = paths_[static_cast<std::size_t>(directory_node_id)];
        std::error_code ec;
        const std::filesystem::file_status dir_status =
            std::filesystem::symlink_status(directory_path, ec);
        if (ec)
        {
            return std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::ReadError, "directory_stat_failed"});
        }
        if (std::filesystem::is_symlink(dir_status) ||
            dir_status.type() != std::filesystem::file_type::directory)
        {
            return std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::IntegrityError, "symlink_or_non_directory_root"});
        }

        std::filesystem::directory_iterator iterator(directory_path, ec);
        if (ec)
        {
            return std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::ReadError, "directory_open_failed"});
        }

        std::vector<AssetReconTreeEntry> entries;
        for (const std::filesystem::directory_iterator end; iterator != end; iterator.increment(ec))
        {
            if (ec)
            {
                return std::unexpected(AssetReconSourceError{
                    AssetReconSourceErrorKind::ReadError, "directory_iteration_failed"});
            }

            const std::filesystem::path entry_path = iterator->path();
            const std::filesystem::file_status status =
                std::filesystem::symlink_status(entry_path, ec);
            if (ec)
            {
                return std::unexpected(AssetReconSourceError{
                    AssetReconSourceErrorKind::ReadError, "entry_stat_failed"});
            }

            const std::string entry_name = entry_path.filename().string();
            const bool is_symlink_or_special =
                std::filesystem::is_symlink(status) ||
                (status.type() != std::filesystem::file_type::regular &&
                 status.type() != std::filesystem::file_type::directory);

            std::uint64_t file_size = 0U;
            if (!is_symlink_or_special && status.type() == std::filesystem::file_type::regular)
            {
                const std::uintmax_t raw_size = std::filesystem::file_size(entry_path, ec);
                if (ec)
                {
                    return std::unexpected(AssetReconSourceError{
                        AssetReconSourceErrorKind::ReadError, "file_size_failed"});
                }
                file_size = static_cast<std::uint64_t>(raw_size);
            }

            const auto child_id = static_cast<std::uint64_t>(paths_.size());
            paths_.push_back(entry_path);

            entries.push_back(AssetReconTreeEntry{
                .name = entry_name,
                .kind = (!is_symlink_or_special &&
                         status.type() == std::filesystem::file_type::directory)
                            ? AssetReconNodeKind::Directory
                            : AssetReconNodeKind::File,
                .byte_size = file_size,
                .is_symlink_or_reparse = is_symlink_or_special,
                .node_id = child_id,
            });
        }
        // Standard directory_iterator resets to end on increment(ec) error, so check ec
        // after the loop as well to avoid silently returning a partial listing.
        if (ec)
        {
            return std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::ReadError, "directory_iteration_failed"});
        }
        return entries;
    }

    [[nodiscard]] std::expected<std::vector<std::byte>, AssetReconSourceError> ReadFile(
        const std::uint64_t file_node_id, const std::uint64_t max_bytes) const override
    {
        if (file_node_id >= paths_.size())
        {
            return std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::InternalError, "invalid_fs_node_id"});
        }

        const std::filesystem::path& file_path = paths_[static_cast<std::size_t>(file_node_id)];
        std::error_code ec;
        const std::filesystem::file_status status = std::filesystem::symlink_status(file_path, ec);
        if (ec)
        {
            return std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::ReadError, "file_stat_failed"});
        }
        if (std::filesystem::is_symlink(status) ||
            status.type() != std::filesystem::file_type::regular)
        {
            return std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::IntegrityError, "symlink_or_non_regular_file"});
        }

        const std::uintmax_t expected_size = std::filesystem::file_size(file_path, ec);
        if (ec)
        {
            return std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::ReadError, "file_size_failed"});
        }
        if (static_cast<std::uint64_t>(expected_size) > max_bytes ||
            expected_size > static_cast<std::uintmax_t>(std::numeric_limits<std::size_t>::max()) ||
            expected_size >
                static_cast<std::uintmax_t>(std::numeric_limits<std::streamsize>::max()))
        {
            return std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::ReadError, "file_exceeds_read_cap"});
        }

        std::ifstream stream(file_path, std::ios::binary);
        if (!stream)
        {
            return std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::ReadError, "file_open_failed"});
        }

        std::vector<std::byte> bytes(static_cast<std::size_t>(expected_size));
        if (!bytes.empty())
        {
            stream.read(reinterpret_cast<char*>(bytes.data()),
                        static_cast<std::streamsize>(bytes.size()));
            if (!stream || stream.gcount() != static_cast<std::streamsize>(bytes.size()))
            {
                return std::unexpected(AssetReconSourceError{
                    AssetReconSourceErrorKind::ReadError, "file_short_read"});
            }
        }
        // Fail closed if the file grew concurrently beyond expected_size.
        char extra = 0;
        if (stream.read(&extra, 1))
        {
            return std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::IntegrityError, "file_grew_during_read"});
        }

        return bytes;
    }

private:
    mutable std::vector<std::filesystem::path> paths_;
};

[[nodiscard]] bool IsVfsIntegrityError(const std::string_view message) noexcept
{
    return message.find("changed after it was mounted") != std::string_view::npos ||
           message.find("changed while") != std::string_view::npos ||
           message.find("changed after it was indexed") != std::string_view::npos ||
           message.find("no longer resolves within its root") != std::string_view::npos ||
           message.find("no longer valid") != std::string_view::npos;
}

class VfsTreeSource final : public AssetReconTreeSource
{
public:
    VfsTreeSource(const vfs::VirtualFileSystem& files, const AssetReconLimits& limits)
        : files_(files), limits_(limits)
    {
        Initialize();
    }

    [[nodiscard]] bool source_node_limit_exceeded() const noexcept
    {
        return source_node_limit_exceeded_;
    }

    [[nodiscard]] std::expected<std::vector<AssetReconTreeEntry>, AssetReconSourceError>
    ListChildren(const std::uint64_t directory_node_id) const override
    {
        if (directory_node_id == 0U && root_error_.has_value())
            return std::unexpected(*root_error_);

        if (directory_node_id >= nodes_.size() ||
            nodes_[static_cast<std::size_t>(directory_node_id)].kind !=
                AssetReconNodeKind::Directory)
        {
            return std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::InternalError, "invalid_vfs_node_id"});
        }
        return nodes_[static_cast<std::size_t>(directory_node_id)].children;
    }

    [[nodiscard]] std::expected<std::vector<std::byte>, AssetReconSourceError> ReadFile(
        const std::uint64_t file_node_id, const std::uint64_t max_bytes) const override
    {
        if (file_node_id >= nodes_.size() ||
            nodes_[static_cast<std::size_t>(file_node_id)].kind != AssetReconNodeKind::File)
        {
            return std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::InternalError, "invalid_vfs_node_id"});
        }

        const auto read =
            files_.Read(nodes_[static_cast<std::size_t>(file_node_id)].game_path, max_bytes);
        if (!read.has_value())
        {
            if (IsVfsIntegrityError(read.error()))
            {
                return std::unexpected(AssetReconSourceError{
                    AssetReconSourceErrorKind::IntegrityError, "vfs_integrity_failure"});
            }
            return std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::ReadError, "vfs_read_failed"});
        }
        return *read;
    }

private:
    static constexpr std::size_t kNoDirMap = std::numeric_limits<std::size_t>::max();

    struct TreeNode final
    {
        AssetReconNodeKind kind = AssetReconNodeKind::Directory;
        std::size_t dir_map_index = kNoDirMap;
        std::vector<AssetReconTreeEntry> children;
        std::string game_path;
    };

    void FailRoot(const AssetReconSourceErrorKind kind,
                  const std::string_view diagnostic_token) noexcept
    {
        root_error_ = AssetReconSourceError{kind, diagnostic_token};
        nodes_.resize(1U);
        nodes_[0U].children.clear();
        nodes_[0U].dir_map_index = kNoDirMap;
    }

    void Initialize()
    {
        std::vector<std::unordered_map<std::string, std::uint64_t>> dir_child_maps;
        dir_child_maps.emplace_back();
        nodes_.push_back(TreeNode{
            .kind = AssetReconNodeKind::Directory,
            .dir_map_index = 0U,
            .children = {},
            .game_path = {},
        });

        if (!files_.frozen())
        {
            FailRoot(AssetReconSourceErrorKind::IntegrityError, "vfs_not_frozen");
            return;
        }

        const auto entries = files_.ListFileEntries({}, kAssetReconHardLimits.max_nodes);
        if (!entries.has_value())
        {
            if (entries.error().find("VFS listing exceeds caller's entry limit") !=
                std::string::npos)
            {
                source_node_limit_exceeded_ = true;
                return;
            }
            if (IsVfsIntegrityError(entries.error()))
            {
                FailRoot(AssetReconSourceErrorKind::IntegrityError, "vfs_integrity_failure");
                return;
            }
            FailRoot(AssetReconSourceErrorKind::ReadError, "vfs_list_failed");
            return;
        }

        // Keep at most min(limits.max_nodes, hard.max_nodes) + 1 non-root nodes so
        // ReconExecution detects node_limit_hit and reconciles without unbounded memory.
        const std::uint64_t max_non_root_nodes =
            std::min<std::uint64_t>(limits_.max_nodes, kAssetReconHardLimits.max_nodes) + 1U;
        const std::uint64_t max_total_nodes = max_non_root_nodes + 1U;

        bool node_cap_reached = false;
        for (const vfs::VfsFileEntry& entry : *entries)
        {
            if (node_cap_reached)
                break;
            if (entry.game_path.empty())
            {
                FailRoot(AssetReconSourceErrorKind::IntegrityError, "vfs_invalid_path");
                return;
            }

            std::uint64_t current_dir_id = 0U;
            std::uint32_t current_depth = 0U;
            std::size_t current_virtual_path_len = 0U;
            std::size_t pos = 0U;
            while (true)
            {
                const std::size_t slash = entry.game_path.find('/', pos);
                const std::size_t end = slash == std::string::npos ? entry.game_path.size() : slash;
                const std::string_view segment(entry.game_path.data() + pos, end - pos);
                if (segment.empty())
                {
                    FailRoot(AssetReconSourceErrorKind::IntegrityError, "vfs_invalid_path");
                    return;
                }

                const std::size_t current_map_index =
                    nodes_[static_cast<std::size_t>(current_dir_id)].dir_map_index;
                if (current_map_index == kNoDirMap)
                    break;

                const std::string segment_key(segment);
                if (slash != std::string::npos)
                {
                    const ValidatedPath segment_check =
                        ValidateAndNormalizePath(segment, limits_.max_string_bytes, false);
                    const std::size_t child_virtual_path_len =
                        current_virtual_path_len == 0U
                            ? segment.size()
                            : (current_virtual_path_len + 1U + segment.size());
                    const bool can_descend =
                        current_depth < limits_.max_depth &&
                        segment_check.status == PathValidationStatus::Valid &&
                        child_virtual_path_len <= static_cast<std::size_t>(limits_.max_string_bytes);

                    const auto existing = dir_child_maps[current_map_index].find(segment_key);
                    if (existing != dir_child_maps[current_map_index].end())
                    {
                        const std::uint64_t existing_id = existing->second;
                        if (nodes_[static_cast<std::size_t>(existing_id)].kind !=
                            AssetReconNodeKind::Directory)
                        {
                            FailRoot(AssetReconSourceErrorKind::IntegrityError,
                                     "vfs_path_collision");
                            return;
                        }
                        if (!can_descend)
                            break;
                        current_dir_id = existing_id;
                        ++current_depth;
                        current_virtual_path_len = child_virtual_path_len;
                    }
                    else
                    {
                        if (static_cast<std::uint64_t>(nodes_.size()) >= max_total_nodes)
                        {
                            node_cap_reached = true;
                            break;
                        }
                        const auto new_dir_id = static_cast<std::uint64_t>(nodes_.size());
                        dir_child_maps[current_map_index].emplace(segment_key, new_dir_id);
                        nodes_[static_cast<std::size_t>(current_dir_id)].children.push_back(
                            AssetReconTreeEntry{
                                .name = segment_key,
                                .kind = AssetReconNodeKind::Directory,
                                .byte_size = 0U,
                                .is_symlink_or_reparse = false,
                                .node_id = new_dir_id,
                            });
                        std::size_t new_dir_map_index = kNoDirMap;
                        if (can_descend)
                        {
                            new_dir_map_index = dir_child_maps.size();
                            dir_child_maps.emplace_back();
                        }
                        nodes_.push_back(TreeNode{
                            .kind = AssetReconNodeKind::Directory,
                            .dir_map_index = new_dir_map_index,
                            .children = {},
                            .game_path = {},
                        });
                        if (static_cast<std::uint64_t>(nodes_.size()) >= max_total_nodes)
                        {
                            node_cap_reached = true;
                            break;
                        }
                        if (!can_descend)
                            break;
                        current_dir_id = new_dir_id;
                        ++current_depth;
                        current_virtual_path_len = child_virtual_path_len;
                    }
                    pos = slash + 1U;
                    continue;
                }

                if (dir_child_maps[current_map_index].contains(segment_key))
                {
                    FailRoot(AssetReconSourceErrorKind::IntegrityError, "vfs_path_collision");
                    return;
                }

                if (static_cast<std::uint64_t>(nodes_.size()) >= max_total_nodes)
                {
                    node_cap_reached = true;
                    break;
                }

                const auto new_file_id = static_cast<std::uint64_t>(nodes_.size());
                dir_child_maps[current_map_index].emplace(segment_key, new_file_id);
                nodes_[static_cast<std::size_t>(current_dir_id)].children.push_back(
                    AssetReconTreeEntry{
                        .name = segment_key,
                        .kind = AssetReconNodeKind::File,
                        .byte_size = entry.byte_size,
                        .is_symlink_or_reparse = false,
                        .node_id = new_file_id,
                    });
                nodes_.push_back(TreeNode{
                    .kind = AssetReconNodeKind::File,
                    .dir_map_index = kNoDirMap,
                    .children = {},
                    .game_path = entry.game_path,
                });
                if (static_cast<std::uint64_t>(nodes_.size()) >= max_total_nodes)
                    node_cap_reached = true;
                break;
            }
        }

        for (TreeNode& node : nodes_)
        {
            if (node.kind == AssetReconNodeKind::Directory && node.children.size() > 1U)
            {
                std::sort(node.children.begin(), node.children.end(),
                          [](const AssetReconTreeEntry& left, const AssetReconTreeEntry& right) {
                              if (left.name != right.name)
                                  return left.name < right.name;
                              return left.node_id < right.node_id;
                          });
            }
        }
    }

    const vfs::VirtualFileSystem& files_;
    AssetReconLimits limits_;
    std::vector<TreeNode> nodes_;
    std::optional<AssetReconSourceError> root_error_;
    bool source_node_limit_exceeded_ = false;
};
} // namespace

std::expected<void, AssetReconConfigError> ValidateAssetReconLimits(
    const AssetReconLimits& limits) noexcept
{
    if (limits.max_nodes == 0U)
    {
        return std::unexpected(AssetReconConfigError{
            .code = AssetReconConfigErrorCode::ZeroRequiredLimit,
            .field_name = "max_nodes",
            .message = "max_nodes must be greater than zero",
        });
    }
    if (limits.max_nodes > kAssetReconHardLimits.max_nodes)
    {
        return std::unexpected(AssetReconConfigError{
            .code = AssetReconConfigErrorCode::LimitExceedsHardCeiling,
            .field_name = "max_nodes",
            .message = "max_nodes exceeds immutable hard ceiling",
        });
    }
    if (limits.max_depth > kAssetReconHardLimits.max_depth)
    {
        return std::unexpected(AssetReconConfigError{
            .code = AssetReconConfigErrorCode::LimitExceedsHardCeiling,
            .field_name = "max_depth",
            .message = "max_depth exceeds immutable hard ceiling",
        });
    }
    if (limits.max_input_bytes == 0U)
    {
        return std::unexpected(AssetReconConfigError{
            .code = AssetReconConfigErrorCode::ZeroRequiredLimit,
            .field_name = "max_input_bytes",
            .message = "max_input_bytes must be greater than zero",
        });
    }
    if (limits.max_input_bytes > kAssetReconHardLimits.max_input_bytes)
    {
        return std::unexpected(AssetReconConfigError{
            .code = AssetReconConfigErrorCode::LimitExceedsHardCeiling,
            .field_name = "max_input_bytes",
            .message = "max_input_bytes exceeds immutable hard ceiling",
        });
    }
    if (limits.max_member_bytes == 0U)
    {
        return std::unexpected(AssetReconConfigError{
            .code = AssetReconConfigErrorCode::ZeroRequiredLimit,
            .field_name = "max_member_bytes",
            .message = "max_member_bytes must be greater than zero",
        });
    }
    if (limits.max_member_bytes > kAssetReconHardLimits.max_member_bytes)
    {
        return std::unexpected(AssetReconConfigError{
            .code = AssetReconConfigErrorCode::LimitExceedsHardCeiling,
            .field_name = "max_member_bytes",
            .message = "max_member_bytes exceeds immutable hard ceiling",
        });
    }
    if (limits.max_string_bytes == 0U)
    {
        return std::unexpected(AssetReconConfigError{
            .code = AssetReconConfigErrorCode::ZeroRequiredLimit,
            .field_name = "max_string_bytes",
            .message = "max_string_bytes must be greater than zero",
        });
    }
    if (limits.max_string_bytes > kAssetReconHardLimits.max_string_bytes)
    {
        return std::unexpected(AssetReconConfigError{
            .code = AssetReconConfigErrorCode::LimitExceedsHardCeiling,
            .field_name = "max_string_bytes",
            .message = "max_string_bytes exceeds immutable hard ceiling",
        });
    }
    if (limits.max_report_records > kAssetReconHardLimits.max_report_records)
    {
        return std::unexpected(AssetReconConfigError{
            .code = AssetReconConfigErrorCode::LimitExceedsHardCeiling,
            .field_name = "max_report_records",
            .message = "max_report_records exceeds immutable hard ceiling",
        });
    }
    if (limits.max_observer_events > kAssetReconHardLimits.max_observer_events)
    {
        return std::unexpected(AssetReconConfigError{
            .code = AssetReconConfigErrorCode::LimitExceedsHardCeiling,
            .field_name = "max_observer_events",
            .message = "max_observer_events exceeds immutable hard ceiling",
        });
    }
    return {};
}

std::span<const AssetFormatCapability> AssetReconFormatRegistry() noexcept
{
    return kFormatRegistry;
}

std::optional<AssetFormatCapability> FindAssetFormatBySuffix(
    const std::string_view suffix) noexcept
{
    if (suffix.empty())
        return std::nullopt;

    std::string_view normalized_input = suffix;
    if (normalized_input.front() == '.')
        normalized_input.remove_prefix(1U);
    if (normalized_input.empty())
        return std::nullopt;

    for (const AssetFormatCapability& entry : kFormatRegistry)
    {
        std::string_view entry_ext = entry.canonical_suffix;
        if (!entry_ext.empty() && entry_ext.front() == '.')
            entry_ext.remove_prefix(1U);
        if (EqualsAsciiCaseInsensitive(normalized_input, entry_ext))
            return entry;
    }
    return std::nullopt;
}

bool IsSuffixExcludedFromSuffixWideCanonicalDecoding(const std::string_view suffix) noexcept
{
    if (suffix.empty())
        return false;

    std::string_view normalized_input = suffix;
    if (normalized_input.front() == '.')
        normalized_input.remove_prefix(1U);
    if (normalized_input.empty())
        return false;

    for (const std::string_view excluded : kExcludedNonCanonicalSuffixes)
    {
        std::string_view excluded_ext = excluded;
        if (!excluded_ext.empty() && excluded_ext.front() == '.')
            excluded_ext.remove_prefix(1U);
        if (EqualsAsciiCaseInsensitive(normalized_input, excluded_ext))
            return true;
    }
    return false;
}

std::string SerializeAssetReconPublicReportJson(const AssetReconPublicReport& report)
{
    std::ostringstream out;
    out << "{\"schema_version\":" << report.schema_version
        << ",\"enumerated_nodes\":" << report.enumerated_nodes
        << ",\"discovered_nodes\":" << report.discovered_nodes
        << ",\"directories_traversed\":" << report.directories_traversed
        << ",\"skipped_by_limit\":" << report.skipped_by_limit << ",\"outcome_counts\":{";
    for (std::size_t index = 0U; index < kAssetReconOutcomeCount; ++index)
    {
        if (index != 0U)
            out << ',';
        out << '"' << AssetReconOutcomeName(static_cast<AssetReconOutcome>(index))
            << "\":" << report.outcome_counts[index];
    }
    out << "},\"family_counts\":{";
    for (std::size_t index = 0U; index < kAssetReconFormatFamilyCount; ++index)
    {
        if (index != 0U)
            out << ',';
        out << '"' << AssetFormatFamilyName(static_cast<AssetFormatFamily>(index))
            << "\":" << report.family_counts[index];
    }
    out << "},\"unknown_cohort\":{\"total_unknown_nodes\":"
        << report.unknown_cohort.total_unknown_nodes
        << ",\"total_unknown_bytes\":" << report.unknown_cohort.total_unknown_bytes
        << ",\"size_buckets\":{";
    for (std::size_t index = 0U; index < kAssetReconSizeBucketCount; ++index)
    {
        if (index != 0U)
            out << ',';
        out << '"' << AssetReconSizeBucketName(static_cast<AssetReconSizeBucket>(index))
            << "\":" << report.unknown_cohort.size_bucket_counts[index];
    }
    out << "},\"magic_prefix_classes\":{";
    for (std::size_t index = 0U; index < kAssetReconMagicPrefixClassCount; ++index)
    {
        if (index != 0U)
            out << ',';
        out << '"'
            << AssetReconMagicPrefixClassName(static_cast<AssetReconMagicPrefixClass>(index))
            << "\":" << report.unknown_cohort.magic_prefix_class_counts[index];
    }
    out << "}},\"max_depth_reached\":" << report.max_depth_reached
        << ",\"total_input_bytes_consumed\":" << report.total_input_bytes_consumed
        << ",\"truncated\":" << (report.truncated ? "true" : "false")
        << ",\"node_limit_hit\":" << (report.node_limit_hit ? "true" : "false")
        << ",\"depth_limit_hit\":" << (report.depth_limit_hit ? "true" : "false")
        << ",\"input_bytes_limit_hit\":" << (report.input_bytes_limit_hit ? "true" : "false")
        << ",\"member_bytes_limit_hit\":" << (report.member_bytes_limit_hit ? "true" : "false")
        << ",\"string_bytes_limit_hit\":" << (report.string_bytes_limit_hit ? "true" : "false")
        << ",\"report_record_limit_hit\":" << (report.report_record_limit_hit ? "true" : "false")
        << ",\"observer_event_limit_hit\":" << (report.observer_event_limit_hit ? "true" : "false")
        << ",\"observer_emitted_events\":" << report.observer_emitted_events
        << ",\"observer_dropped_events\":" << report.observer_dropped_events
        << ",\"reconciled\":" << (report.reconciled ? "true" : "false") << '}';
    return out.str();
}

BoundedAssetReconObserver::BoundedAssetReconObserver(const std::size_t capacity) noexcept
    : capacity_(capacity)
{
    try
    {
        events_.reserve(std::min<std::size_t>(capacity_, 1024U));
    }
    catch (...)
    {
        // Bounded observer remains usable even if pre-reservation fails.
    }
}

bool BoundedAssetReconObserver::OnEvent(const AssetReconObserverEvent& event) noexcept
{
    if (events_.size() >= capacity_)
    {
        ++dropped_events_;
        return false;
    }
    try
    {
        events_.push_back(event);
        return true;
    }
    catch (...)
    {
        ++dropped_events_;
        return false;
    }
}

std::expected<AssetReconPublicReport, AssetReconConfigError> RunAssetReconnaissance(
    const AssetReconTreeSource& source,
    const AssetReconLimits limits,
    AssetReconPrivateReport* const private_report,
    AssetReconObserver* const observer)
{
    if (private_report != nullptr)
        private_report->Clear();

    const auto valid = ValidateAssetReconLimits(limits);
    if (!valid)
        return std::unexpected(valid.error());

    try
    {
        ReconExecution execution(source, limits, private_report, observer);
        return execution.Run();
    }
    catch (...)
    {
        if (private_report != nullptr)
            private_report->Clear();
        return std::unexpected(AssetReconConfigError{
            .code = AssetReconConfigErrorCode::InternalFailure,
            .field_name = "runtime",
            .message = "asset reconnaissance aborted on internal failure",
        });
    }
}

std::expected<AssetReconPublicReport, AssetReconConfigError> RunAssetReconnaissanceOnDirectory(
    const std::filesystem::path& root_directory,
    const AssetReconLimits limits,
    AssetReconPrivateReport* const private_report,
    AssetReconObserver* const observer)
{
    if (private_report != nullptr)
        private_report->Clear();

    const auto valid = ValidateAssetReconLimits(limits);
    if (!valid)
        return std::unexpected(valid.error());

    try
    {
        FilesystemTreeSource source(root_directory);
        ReconExecution execution(source, limits, private_report, observer);
        return execution.Run();
    }
    catch (...)
    {
        if (private_report != nullptr)
            private_report->Clear();
        return std::unexpected(AssetReconConfigError{
            .code = AssetReconConfigErrorCode::InternalFailure,
            .field_name = "runtime",
            .message = "asset reconnaissance aborted on internal failure",
        });
    }
}

std::expected<AssetReconPublicReport, AssetReconConfigError> RunAssetReconnaissanceOnVfs(
    const vfs::VirtualFileSystem& files,
    const AssetReconLimits limits,
    AssetReconPrivateReport* const private_report,
    AssetReconObserver* const observer)
{
    if (private_report != nullptr)
        private_report->Clear();

    const auto valid = ValidateAssetReconLimits(limits);
    if (!valid)
        return std::unexpected(valid.error());

    if (!files.frozen())
    {
        return std::unexpected(AssetReconConfigError{
            .code = AssetReconConfigErrorCode::InternalFailure,
            .field_name = "vfs",
            .message = "virtual file system must be frozen before reconnaissance",
        });
    }

    try
    {
        VfsTreeSource source(files, limits);
        if (source.source_node_limit_exceeded())
        {
            AssetReconPublicReport report{};
            report.enumerated_nodes = 1U;
            report.skipped_by_limit = 1U;
            report.truncated = true;
            report.node_limit_hit = true;
            report.reconciled = report.Reconciles();
            if (observer != nullptr)
            {
                auto emit = [&](const AssetReconObserverEvent& event) noexcept {
                    if (report.observer_emitted_events >= limits.max_observer_events)
                    {
                        ++report.observer_dropped_events;
                        report.observer_event_limit_hit = true;
                        return;
                    }
                    if (observer->OnEvent(event))
                        ++report.observer_emitted_events;
                    else
                        ++report.observer_dropped_events;
                };
                emit(AssetReconObserverEvent{
                    .kind = AssetReconObserverEventKind::RunStarted,
                    .depth = 0U,
                    .byte_size = 0U,
                    .family = AssetFormatFamily::Unknown,
                    .outcome = AssetReconOutcome::CanonicalDecoded,
                });
                emit(AssetReconObserverEvent{
                    .kind = AssetReconObserverEventKind::LimitTriggered,
                    .depth = 0U,
                    .byte_size = 0U,
                    .family = AssetFormatFamily::Unknown,
                    .outcome = AssetReconOutcome::LimitExceeded,
                });
                emit(AssetReconObserverEvent{
                    .kind = AssetReconObserverEventKind::RunCompleted,
                    .depth = 0U,
                    .byte_size = 0U,
                    .family = AssetFormatFamily::Unknown,
                    .outcome = AssetReconOutcome::CanonicalDecoded,
                });
            }
            return report;
        }
        ReconExecution execution(source, limits, private_report, observer);
        return execution.Run();
    }
    catch (...)
    {
        if (private_report != nullptr)
            private_report->Clear();
        return std::unexpected(AssetReconConfigError{
            .code = AssetReconConfigErrorCode::InternalFailure,
            .field_name = "runtime",
            .message = "asset reconnaissance aborted on internal failure",
        });
    }
}

std::expected<AssetReconPublicReport, AssetReconConfigError> RunAssetReconnaissanceOnIso(
    const std::filesystem::path& iso_path,
    const AssetReconLimits limits,
    AssetReconPrivateReport* const private_report,
    AssetReconObserver* const observer)
{
    if (private_report != nullptr)
        private_report->Clear();

    const auto valid = ValidateAssetReconLimits(limits);
    if (!valid)
        return std::unexpected(valid.error());

    try
    {
        std::error_code ec;
        const std::filesystem::file_status status = std::filesystem::symlink_status(iso_path, ec);
        if (ec || std::filesystem::is_symlink(status) ||
            status.type() != std::filesystem::file_type::regular)
        {
            return std::unexpected(AssetReconConfigError{
                .code = AssetReconConfigErrorCode::InternalFailure,
                .field_name = "iso_path",
                .message = "ISO9660 source is not a readable regular file",
            });
        }

        vfs::VirtualFileSystem vfs;
        const auto mounted = vfs.MountIso9660(iso_path);
        if (!mounted.has_value())
        {
            return std::unexpected(AssetReconConfigError{
                .code = AssetReconConfigErrorCode::InternalFailure,
                .field_name = "iso_path",
                .message = "unable to mount ISO9660 image",
            });
        }

        vfs.Freeze();
        return RunAssetReconnaissanceOnVfs(vfs, limits, private_report, observer);
    }
    catch (...)
    {
        if (private_report != nullptr)
            private_report->Clear();
        return std::unexpected(AssetReconConfigError{
            .code = AssetReconConfigErrorCode::InternalFailure,
            .field_name = "runtime",
            .message = "asset reconnaissance aborted on internal failure",
        });
    }
}

} // namespace omega::content
