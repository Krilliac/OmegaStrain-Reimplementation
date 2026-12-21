#include "omega/content/game_data_service.h"

#include "omega/archive/hog_archive.h"
#include "omega/asset/pop_terrain_index.h"
#include "omega/asset/source_locator.h"
#include "omega/content/retail_level_table.h"
#include "omega/debug/subsystem_entry_break.h"
#include "omega/retail/bnk_sound_bank_decoder.h"
#include "omega/retail/col_spatial_mesh_decoder.h"
#include "omega/retail/fnt_v3_decoder.h"
#include "omega/retail/frontend_document_decoder.h"
#include "omega/retail/frontend_tdx_decoder.h"
#include "omega/retail/gun_rig_decoder.h"
#include "omega/retail/pop_level_manifest_decoder.h"
#include "omega/retail/retail_string_table_decoder.h"
#include "omega/retail/skas_text_envelope_decoder.h"
#include "omega/retail/skel_animation_decoder.h"
#include "omega/retail/skm_visual_mesh_decoder.h"
#include "omega/retail/tdx_texture_storage_decoder.h"
#include "omega/retail/vag_adpcm_decoder.h"
#include "omega/retail/vum_material_catalog_decoder.h"
#include "omega/vfs/virtual_file_system.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace omega::content
{
namespace
{
// Mounted stems are normalized to upper case. Broad substring matching alone
// lets a grab containing STAND or a backward jog containing COMBAT win by order.
[[nodiscard]] PlayerClipRole PlayerRoleForStem(const std::string_view stem) noexcept
{
    using Role = PlayerClipRole;
    const auto has = [stem](std::string_view token) { return stem.contains(token); };
    if (has("DEATH") || has("DEAD") || stem.starts_with("DIE"))
        return Role::Downed;
    if (has("BACKWARD") || has("STRAFE") || has("TURN") || has("GRAB") ||
        has("KNIFE") || has("PEEK") || has("THROW") || has("PRONE") ||
        has("CRAWL") || has("LADDER") || has("HURT") || has("CLIMB"))
        return Role::Count;
    const bool crouch = has("CROUCH") || has("KNEEL") || has("DUCK");
    const bool pistol = has("PISTOL") || has("SIDEARM") || has("HANDGUN");
    if (has("RELOAD"))
        return !crouch && !pistol ? Role::Reload : Role::Count;
    if (has("WALK") || has("JOG") || has("RUN"))
        return crouch ? Role::CrouchMove : Role::Move;
    if (has("AIM") || has("FIRING") || has("SHOOT") || has("HELD_AT_SHOULDER"))
    {
        if (crouch)
            return Role::CrouchAim;
        return pistol ? Role::SidearmAim : Role::RifleAim;
    }
    if (has("IDLE") && (crouch || stem.starts_with("STAND") || stem.starts_with("IDLE")))
        return crouch ? Role::Crouch : Role::Idle;
    return Role::Count;
}

// Use complete movement stems for the directional bank. Several backward
// labels actually describe a lateral cycle, and other matches are stunts.
[[nodiscard]] PlayerClipRole DirectionalRole(std::string_view stem) noexcept
{
    using Role = PlayerClipRole;
    if (stem == "WALK_COMBAT_BACKWARDS") return Role::Reverse;
    if (stem == "SLOW_STRAFE_LEFT") return Role::Left;
    if (stem == "FAST_STRAFE_RIGHT") return Role::Right;
    if (stem == "COMBAT_RUN") return Role::Run;
    if (stem == "CROUCHING_WALK_BACKWARDS") return Role::CrouchReverse;
    if (stem == "BACKWARDS_CROUCH_STRAFE_LEFT") return Role::CrouchLeft;
    if (stem == "CROUCHING_WALK_RIGHT_STRAFE") return Role::CrouchRight;
    return Role::Count;
}

constexpr std::string_view kExpectedBootExecutable = "SCUS_972.64";
constexpr std::string_view kExpectedBootValue = "CDROM0:\\SCUS_972.64;1";
constexpr std::string_view kOpeningMovieArchiveGamePath = "ZMEDIA/ZMOVIES.HOG";
constexpr std::string_view kOpeningMovieArchiveMountRoot = "OPENING_MOVIE_ARCHIVE";
constexpr std::size_t kMaximumLevelCodeBytes = 32;
constexpr std::string_view kFrontEndArchiveGamePath = "GAMEDATA/FRONTEND/NTSC.HOG";
constexpr std::string_view kFontArchiveGamePath = "GAMEDATA/COMMON/FONTS.HOG";
constexpr std::string_view kArcadeHudArchiveGamePath = "GAMEDATA/COMMON/IARCADEN.HOG";
constexpr std::string_view kDefaultFrontEndFontMember = "DEFAULT.FNT";
constexpr std::string_view kStringTableGamePath = "GAMEDATA/COMMON/STRINGS.DAT";
constexpr std::uint64_t kFrontEndMaximumAggregateInputBytes = 64ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kFrontEndMaximumAggregateOutputBytes = 128ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kFrontEndMaximumAggregateScratchBytes = 128ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kFrontEndMaximumAggregateItems = 64ULL * 1024ULL * 1024ULL;
constexpr std::uint32_t kFrontEndMaximumNestingDepth = 16U;
constexpr std::size_t kFrontEndMaximumVisualScopes = 20U;
// Matches vag_adpcm_decoder.cpp fixed ceiling: header (48) + max data (4 MiB) + max tail (2032).
constexpr std::uint64_t kMaximumVagPreflightBytes =
    48U + 4ULL * 1024ULL * 1024ULL + 2032U;

struct FrontEndRoute final
{
    std::string_view scope;
    std::string_view archive_member;
    std::string_view gui_member;
    std::string_view visual_member;
};

[[nodiscard]] std::optional<FrontEndRoute> RouteFor(const FrontEndScreenKey key) noexcept
{
    switch (key)
    {
    case FrontEndScreenKey::Title:
        return FrontEndRoute{
            .scope = "TITLESCR",
            .archive_member = "TITLESCR.HOG",
            .gui_member = "TITLESCR.GUI",
            .visual_member = "TITLESCR.IE",
        };
    case FrontEndScreenKey::CreateAgent:
        return FrontEndRoute{
            .scope = "AGENTNEW",
            .archive_member = "AGENTNEW.HOG",
            .gui_member = "AGENTNEW.GUI",
            .visual_member = "AGENTNEW.IE",
        };
    case FrontEndScreenKey::LoadAgent:
        return FrontEndRoute{
            .scope = "AGENTOPN",
            .archive_member = "AGENTOPN.HOG",
            .gui_member = "AGENTOPN.GUI",
            .visual_member = "AGENTOPN.IE",
        };
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<FrontEndRoute> RouteForUi(
    const RetailUiScreenKey key) noexcept
{
    switch (key)
    {
    case RetailUiScreenKey::CommandCenter:
        return FrontEndRoute{
            .scope = "CMDCENTR",
            .archive_member = "CMDCENTR.HOG",
            .gui_member = "CMDCENTR.GUI",
            .visual_member = "CMDCENTR.IE",
        };
    case RetailUiScreenKey::InGameBaseShell:
        return FrontEndRoute{
            .scope = "GAME",
            .archive_member = "GAME.HOG",
            .gui_member = "GAME.GUI",
            .visual_member = "GAME.IE",
        };
    case RetailUiScreenKey::InGamePauseMenu:
        return FrontEndRoute{
            .scope = "INGAMENU",
            .archive_member = "INGAMENU.HOG",
            .gui_member = "INGAMENU.GUI",
            .visual_member = "INGAMENU.IE",
        };
    case RetailUiScreenKey::MissionSummary:
        return FrontEndRoute{
            .scope = "SUMMARY",
            .archive_member = "SUMMARY.HOG",
            .gui_member = "SUMMARY.GUI",
            .visual_member = "SUMMARY.IE",
        };
    case RetailUiScreenKey::OptionsMenu:
        return FrontEndRoute{
            .scope = "GAMEOPT",
            .archive_member = "GAMEOPT.HOG",
            .gui_member = "GAMEOPT.GUI",
            .visual_member = "GAMEOPT.IE",
        };
    case RetailUiScreenKey::AgentMenu:
        return FrontEndRoute{
            .scope = "AGENTOPN",
            .archive_member = "AGENTOPN.HOG",
            .gui_member = "AGENTOPN.GUI",
            .visual_member = "AGENTOPN.IE",
        };
    case RetailUiScreenKey::ShellModal:
        return FrontEndRoute{
            .scope = "SHELL",
            .archive_member = "SHELL.HOG",
            .gui_member = "SHELL.GUI",
            .visual_member = "SHELL.IE",
        };
    case RetailUiScreenKey::MpJoinLobby:
        return FrontEndRoute{
            .scope = "JOINMIS",
            .archive_member = "JOINMIS.HOG",
            .gui_member = "JOINMIS.GUI",
            .visual_member = "JOINMIS.IE",
        };
    case RetailUiScreenKey::Briefing:
        return FrontEndRoute{
            .scope = "BRIEFING",
            .archive_member = "BRIEFING.HOG",
            .gui_member = "BRIEFING.GUI",
            .visual_member = "BRIEFING.IE",
        };
    case RetailUiScreenKey::Dossiers:
        return FrontEndRoute{
            .scope = "DOSSIERS",
            .archive_member = "DOSSIERS.HOG",
            .gui_member = "DOSSIERS.GUI",
            .visual_member = "DOSSIERS.IE",
        };
    case RetailUiScreenKey::EquipSetup:
        return FrontEndRoute{
            .scope = "EQSETUP",
            .archive_member = "EQSETUP.HOG",
            .gui_member = "EQSETUP.GUI",
            .visual_member = "EQSETUP.IE",
        };
    case RetailUiScreenKey::EquipModify:
        return FrontEndRoute{
            .scope = "EQMODIFY",
            .archive_member = "EQMODIFY.HOG",
            .gui_member = "EQMODIFY.GUI",
            .visual_member = "EQMODIFY.IE",
        };
    case RetailUiScreenKey::OptionsAdvanced:
        return FrontEndRoute{
            .scope = "GAMEOPT2",
            .archive_member = "GAMEOPT2.HOG",
            .gui_member = "GAMEOPT2.GUI",
            .visual_member = "GAMEOPT2.IE",
        };
    case RetailUiScreenKey::Medals:
        return FrontEndRoute{
            .scope = "MEDALS",
            .archive_member = "MEDALS.HOG",
            .gui_member = "MEDALS.GUI",
            .visual_member = "MEDALS.IE",
        };
    case RetailUiScreenKey::Ranks:
        return FrontEndRoute{
            .scope = "RANKS",
            .archive_member = "RANKS.HOG",
            .gui_member = "RANKS.GUI",
            .visual_member = "RANKS.IE",
        };
    case RetailUiScreenKey::Stats:
        return FrontEndRoute{
            .scope = "STATS",
            .archive_member = "STATS.HOG",
            .gui_member = "STATS.GUI",
            .visual_member = "STATS.IE",
        };
    }
    return std::nullopt;
}

[[nodiscard]] bool HasIsoExtension(const std::filesystem::path& path)
{
    const std::string extension = path.extension().string();
    if (extension.size() != 4 || extension.front() != '.')
        return false;
    constexpr std::string_view expected = "ISO";
    for (std::size_t index = 0; index < expected.size(); ++index)
    {
        const unsigned char value = static_cast<unsigned char>(extension[index + 1]);
        if (value >= 'a' && value <= 'z')
        {
            if (static_cast<char>(value - ('a' - 'A')) != expected[index])
                return false;
        }
        else if (static_cast<char>(value) != expected[index])
        {
            return false;
        }
    }
    return true;
}

enum class OpeningMovieArchiveState
{
    Missing,
    Unavailable,
    Ready,
};

struct SourceIdentityToken final
{
};

[[nodiscard]] GameDataError Error(const GameDataErrorCode code, std::string message)
{
    return GameDataError{
        .code = code,
        .message = std::move(message),
        .decode_error = std::nullopt,
    };
}

[[nodiscard]] asset::DecodeError AssetError(
    const asset::DecodeErrorCode code, std::string message)
{
    return asset::DecodeError{
        .code = code,
        .byte_offset = std::nullopt,
        .message = std::move(message),
    };
}

[[nodiscard]] GameDataError DecodeFailure(
    std::string context, asset::DecodeError decode_error)
{
    context += ": ";
    context += decode_error.message;
    return GameDataError{
        .code = GameDataErrorCode::DecodeFailed,
        .message = std::move(context),
        .decode_error = std::move(decode_error),
    };
}

[[nodiscard]] bool Add(
    const std::uint64_t left, const std::uint64_t right, std::uint64_t& result) noexcept
{
    if (right > std::numeric_limits<std::uint64_t>::max() - left)
        return false;
    result = left + right;
    return true;
}

[[nodiscard]] bool Multiply(
    const std::uint64_t left, const std::uint64_t right, std::uint64_t& result) noexcept
{
    if (left != 0 && right > std::numeric_limits<std::uint64_t>::max() / left)
        return false;
    result = left * right;
    return true;
}

[[nodiscard]] std::uint32_t ReadU32(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept
{
    return std::to_integer<std::uint32_t>(bytes[offset]) |
           (std::to_integer<std::uint32_t>(bytes[offset + 1U]) << 8U) |
           (std::to_integer<std::uint32_t>(bytes[offset + 2U]) << 16U) |
           (std::to_integer<std::uint32_t>(bytes[offset + 3U]) << 24U);
}

class LevelDecodeBudget final
{
public:
    [[nodiscard]] static asset::DecodeResult<LevelDecodeBudget> Create(
        const asset::LevelManifestIR& manifest, const asset::DecodeLimits limits)
    {
        std::uint64_t initial_items = 0;
        if (!Add(manifest.terrain_cells.size(), manifest.data_hog_source.hog_entries.size(),
                initial_items) ||
            initial_items > limits.maximum_items)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "level cells and source chain exceed the shared item limit"));

        std::uint64_t cell_storage = 0;
        std::uint64_t minimum_output = 0;
        if (!Multiply(manifest.terrain_cells.size(), sizeof(asset::SpatialMeshIR), cell_storage) ||
            !Add(sizeof(asset::LevelSpatialIR), cell_storage, minimum_output))
            return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                "level spatial result size overflows"));
        if (minimum_output > limits.maximum_output_bytes)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "level spatial result exceeds the shared output limit"));

        const std::uint64_t cell_depth = manifest.terrain_cells.empty() ? 0U : 1U;
        std::uint64_t required_archive_depth = 0;
        if (!Add(manifest.data_hog_source.hog_entries.size(), cell_depth,
                required_archive_depth) ||
            required_archive_depth > limits.maximum_nesting_depth)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "level archive chain exceeds the shared nesting-depth limit"));

        return LevelDecodeBudget(limits, initial_items, sizeof(asset::LevelSpatialIR));
    }

    [[nodiscard]] static asset::DecodeResult<LevelDecodeBudget> CreateMaterialCatalogs(
        const asset::LevelManifestIR& manifest, const asset::DecodeLimits limits)
    {
        std::uint64_t initial_items = 0;
        if (!Add(manifest.terrain_cells.size(), manifest.data_hog_source.hog_entries.size(),
                initial_items) ||
            initial_items > limits.maximum_items)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "level cells and source chain exceed the shared item limit"));

        std::uint64_t cell_storage = 0;
        std::uint64_t minimum_output = 0;
        if (!Multiply(manifest.terrain_cells.size(), sizeof(asset::MaterialCatalogIR),
                cell_storage) ||
            !Add(sizeof(asset::LevelMaterialCatalogsIR), cell_storage, minimum_output))
            return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                "level material-catalog result size overflows"));
        if (minimum_output > limits.maximum_output_bytes)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "level material-catalog result exceeds the shared output limit"));

        const std::uint64_t cell_depth = manifest.terrain_cells.empty() ? 0U : 1U;
        std::uint64_t required_archive_depth = 0;
        if (!Add(manifest.data_hog_source.hog_entries.size(), cell_depth,
                required_archive_depth) ||
            required_archive_depth > limits.maximum_nesting_depth)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "level archive chain exceeds the shared nesting-depth limit"));

        return LevelDecodeBudget(
            limits, initial_items, sizeof(asset::LevelMaterialCatalogsIR));
    }

    [[nodiscard]] static asset::DecodeResult<LevelDecodeBudget> CreateContent(
        const asset::LevelManifestIR& manifest, const asset::DecodeLimits limits)
    {
        std::uint64_t initial_items = 0;
        if (!Add(manifest.terrain_cells.size(), manifest.data_hog_source.hog_entries.size(),
                initial_items) ||
            initial_items > limits.maximum_items)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "level cells and source chain exceed the shared item limit"));

        std::uint64_t mesh_storage = 0;
        std::uint64_t catalog_storage = 0;
        std::uint64_t cell_storage = 0;
        std::uint64_t minimum_output = 0;
        if (!Multiply(manifest.terrain_cells.size(), sizeof(asset::SpatialMeshIR), mesh_storage) ||
            !Multiply(manifest.terrain_cells.size(), sizeof(asset::MaterialCatalogIR),
                catalog_storage) ||
            !Add(mesh_storage, catalog_storage, cell_storage) ||
            !Add(sizeof(asset::LevelContentIR), cell_storage, minimum_output))
            return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                "level content result size overflows"));
        if (minimum_output > limits.maximum_output_bytes)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "level content result exceeds the shared output limit"));

        const std::uint64_t cell_depth = manifest.terrain_cells.empty() ? 0U : 1U;
        std::uint64_t required_archive_depth = 0;
        if (!Add(manifest.data_hog_source.hog_entries.size(), cell_depth,
                required_archive_depth) ||
            required_archive_depth > limits.maximum_nesting_depth)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "level archive chain exceeds the shared nesting-depth limit"));

        return LevelDecodeBudget(limits, initial_items, sizeof(asset::LevelContentIR));
    }

    [[nodiscard]] static asset::DecodeResult<LevelDecodeBudget> CreateVisualGeometry(
        const asset::LevelManifestIR& manifest, const asset::DecodeLimits limits)
    {
        std::uint64_t initial_items = 0;
        if (!Add(manifest.terrain_cells.size(), manifest.data_hog_source.hog_entries.size(),
                initial_items) ||
            initial_items > limits.maximum_items)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "level cells and source chain exceed the shared item limit"));

        std::uint64_t cell_storage = 0;
        std::uint64_t minimum_output = 0;
        if (!Multiply(manifest.terrain_cells.size(), sizeof(retail::VumVisualGeometryIR),
                cell_storage) ||
            !Add(sizeof(LevelVisualGeometryIR), cell_storage, minimum_output))
            return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                "level visual-geometry result size overflows"));
        if (minimum_output > limits.maximum_output_bytes)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "level visual-geometry result exceeds the shared output limit"));

        const std::uint64_t cell_depth = manifest.terrain_cells.empty() ? 0U : 1U;
        std::uint64_t required_archive_depth = 0;
        if (!Add(manifest.data_hog_source.hog_entries.size(), cell_depth,
                required_archive_depth) ||
            required_archive_depth > limits.maximum_nesting_depth)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "level archive chain exceeds the shared nesting-depth limit"));

        return LevelDecodeBudget(limits, initial_items, sizeof(LevelVisualGeometryIR));
    }

    [[nodiscard]] asset::DecodeResult<void> ConsumeInput(
        const std::uint64_t bytes, const std::string_view description)
    {
        if (bytes > remaining_input_bytes_)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                std::string(description) + " exceeds the shared input limit"));
        remaining_input_bytes_ -= bytes;
        return {};
    }

    [[nodiscard]] asset::DecodeResult<void> ConsumeItems(
        const std::uint64_t items, const std::string_view description)
    {
        if (items > remaining_items_)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                std::string(description) + " exceeds the shared item limit"));
        remaining_items_ -= items;
        return {};
    }

    // Atomically checks nested-HOG byte cap, shared input budget, and valid HOG directory item
    // count before debiting the shared budget. On failure, no budget counters are mutated.
    [[nodiscard]] asset::DecodeResult<void> ConsumeArchivePreflight(
        const std::span<const std::byte> bytes, const std::uint64_t maximum_nested_bytes,
        const std::string_view description)
    {
        if (bytes.size() > maximum_nested_bytes)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                std::string(description) + " exceeds the configured nested-HOG byte limit"));
        }
        if (bytes.size() > remaining_input_bytes_)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                std::string(description) + " exceeds the shared input limit"));
        }
        std::uint64_t directory_items = 0U;
        if (bytes.size() >= 0x14U + sizeof(std::uint32_t))
        {
            const std::uint32_t count = ReadU32(bytes, 4U);
            const std::uint32_t offsets_offset = ReadU32(bytes, 0x08U);
            const std::uint32_t names_offset = ReadU32(bytes, 0x0CU);
            const std::uint32_t data_offset = ReadU32(bytes, 0x10U);
            const std::uint64_t expected_names =
                0x14ULL + (static_cast<std::uint64_t>(count) + 1ULL) * sizeof(std::uint32_t);
            if (offsets_offset == 0x14U && names_offset == expected_names &&
                names_offset <= data_offset && data_offset <= bytes.size())
            {
                directory_items = count;
            }
        }
        if (directory_items > remaining_items_)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                std::string(description) + " directory exceeds the shared item limit"));
        }
        remaining_input_bytes_ -= bytes.size();
        remaining_items_ -= directory_items;
        return {};
    }

    [[nodiscard]] asset::DecodeLimits ChildLimits(const std::uint32_t archive_depth) const noexcept
    {
        asset::DecodeLimits child = limits_;
        child.maximum_input_bytes = remaining_input_bytes_;
        child.maximum_output_bytes = remaining_output_bytes_;
        child.maximum_items = remaining_items_;
        child.maximum_nesting_depth = archive_depth > limits_.maximum_nesting_depth
            ? 0
            : limits_.maximum_nesting_depth - archive_depth;
        return child;
    }

    [[nodiscard]] asset::DecodeResult<void> CommitMesh(
        const asset::SpatialMeshIR& mesh, const std::uint64_t input_bytes)
    {
        std::uint64_t item_count = mesh.root ? mesh.nodes.size() : 1U;
        if (!Add(item_count, mesh.leaves.size(), item_count) ||
            !Add(item_count, mesh.vertices.size(), item_count) ||
            !Add(item_count, mesh.triangles.size(), item_count) ||
            !Add(item_count, mesh.leaf_triangle_references.size(), item_count))
            return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                "decoded level mesh item count overflows"));

        std::uint64_t output_bytes = sizeof(asset::SpatialMeshIR);
        constexpr std::array<std::uint64_t, 5> element_bytes{
            sizeof(asset::SpatialNodeIR), sizeof(asset::SpatialLeafIR),
            sizeof(asset::Float3IR), sizeof(asset::SpatialTriangleIR), sizeof(std::uint32_t)};
        const std::array<std::uint64_t, 5> counts{mesh.nodes.size(), mesh.leaves.size(),
            mesh.vertices.size(), mesh.triangles.size(), mesh.leaf_triangle_references.size()};
        for (std::size_t index = 0; index < counts.size(); ++index)
        {
            std::uint64_t bytes = 0;
            if (!Multiply(counts[index], element_bytes[index], bytes) ||
                !Add(output_bytes, bytes, output_bytes))
                return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                    "decoded level mesh output size overflows"));
        }

        return CommitDecoded(
            input_bytes, item_count, output_bytes, "decoded mesh");
    }

    [[nodiscard]] asset::DecodeResult<void> CommitCatalog(
        const retail::DecodedVumMaterialCatalog& decoded, const std::uint64_t input_bytes)
    {
        return CommitDecoded(input_bytes, decoded.decoded_items,
            decoded.logical_output_bytes, "decoded material catalog");
    }

    [[nodiscard]] asset::DecodeResult<void> CommitVisualGeometry(
        const retail::VumVisualGeometryIR& geometry, const std::uint64_t input_bytes)
    {
        std::uint64_t item_count = 0U;
        std::uint64_t output_bytes = sizeof(retail::VumVisualGeometryIR);
        constexpr std::array<std::uint64_t, 4> element_bytes{
            sizeof(asset::Float3IR),
            sizeof(std::array<float, 2>),
            sizeof(asset::Float3IR),
            sizeof(std::uint32_t),
        };
        for (const auto& mesh : geometry.meshes)
        {
            if (!Add(item_count, 1U, item_count) ||
                !Add(item_count, mesh.positions.size(), item_count) ||
                !Add(item_count, mesh.uvs.size(), item_count) ||
                !Add(item_count, mesh.colors.size(), item_count) ||
                !Add(item_count, mesh.triangle_indices.size(), item_count))
                return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                    "decoded level visual geometry item count overflows"));

            if (!Add(output_bytes, sizeof(retail::VumVisualMeshIR), output_bytes))
                return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                    "decoded level visual geometry output size overflows"));

            const std::array<std::uint64_t, 4> counts{
                mesh.positions.size(),
                mesh.uvs.size(),
                mesh.colors.size(),
                mesh.triangle_indices.size(),
            };
            for (std::size_t index = 0U; index < counts.size(); ++index)
            {
                std::uint64_t bytes = 0U;
                if (!Multiply(counts[index], element_bytes[index], bytes) ||
                    !Add(output_bytes, bytes, output_bytes))
                    return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                        "decoded level visual geometry output size overflows"));
            }
        }
        return CommitDecoded(
            input_bytes, item_count, output_bytes, "decoded visual geometry");
    }

private:
    LevelDecodeBudget(const asset::DecodeLimits limits, const std::uint64_t initial_items,
        const std::uint64_t root_output_bytes)
        : limits_(limits), remaining_input_bytes_(limits.maximum_input_bytes),
          remaining_output_bytes_(limits.maximum_output_bytes - root_output_bytes),
          remaining_items_(limits.maximum_items - initial_items)
    {
    }

    [[nodiscard]] asset::DecodeResult<void> CommitDecoded(const std::uint64_t input_bytes,
        const std::uint64_t item_count, const std::uint64_t output_bytes,
        const std::string_view description)
    {
        if (input_bytes > remaining_input_bytes_ || item_count > remaining_items_ ||
            output_bytes > remaining_output_bytes_)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                std::string(description) + " exceeded its shared operation budget"));
        remaining_input_bytes_ -= input_bytes;
        remaining_items_ -= item_count;
        remaining_output_bytes_ -= output_bytes;
        return {};
    }

    asset::DecodeLimits limits_;
    std::uint64_t remaining_input_bytes_ = 0;
    std::uint64_t remaining_output_bytes_ = 0;
    std::uint64_t remaining_items_ = 0;
};

class SourceResolveBudget final
{
public:
    explicit SourceResolveBudget(const asset::DecodeLimits limits) noexcept
        : limits_(limits)
    {
    }

    [[nodiscard]] asset::DecodeResult<void> ConsumeAncestorArchive(
        const std::span<const std::byte> bytes)
    {
        std::uint64_t next_input = 0;
        if (!Add(input_bytes_, bytes.size(), next_input))
            return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                "source locator ancestor input size overflows"));
        if (next_input > limits_.maximum_input_bytes)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "source locator ancestors exceed the input limit"));

        std::uint64_t next_items = directory_items_;
        if (bytes.size() >= 0x14U + sizeof(std::uint32_t))
        {
            if (!Add(directory_items_, ReadU32(bytes, 4U), next_items))
                return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                    "source locator directory item count overflows"));
            if (next_items > limits_.maximum_items)
                return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                    "source locator ancestors exceed the item limit"));
        }

        input_bytes_ = next_input;
        directory_items_ = next_items;
        return {};
    }

    [[nodiscard]] asset::DecodeResult<void> CheckTerminal(
        const std::uint64_t terminal_bytes) const
    {
        if (terminal_bytes > limits_.maximum_input_bytes - input_bytes_)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "source locator terminal exceeds the remaining input limit"));
        return {};
    }

    [[nodiscard]] asset::DecodeResult<void> ObserveScratch(const std::uint64_t bytes)
    {
        if (bytes > limits_.maximum_scratch_bytes)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "source locator resolution exceeds the scratch limit"));
        peak_scratch_bytes_ = std::max(peak_scratch_bytes_, bytes);
        return {};
    }

    [[nodiscard]] std::uint64_t input_bytes() const noexcept { return input_bytes_; }
    [[nodiscard]] std::uint64_t directory_items() const noexcept { return directory_items_; }
    [[nodiscard]] std::uint64_t peak_scratch_bytes() const noexcept
    {
        return peak_scratch_bytes_;
    }

private:
    asset::DecodeLimits limits_;
    std::uint64_t input_bytes_ = 0;
    std::uint64_t directory_items_ = 0;
    std::uint64_t peak_scratch_bytes_ = 0;
};

struct ExtendedFrontEndTdxResult final
{
    std::optional<asset::IndexedImageIR> image;
    FrontEndTextureAlphaMode alpha_mode = FrontEndTextureAlphaMode::IgnoresTextureAlpha;
    std::uint64_t decoded_items = 0U;
    std::uint64_t logical_output_bytes = 0U;
    std::uint64_t peak_scratch_bytes = 0U;
};

[[nodiscard]] asset::DecodeResult<ExtendedFrontEndTdxResult>
DecodeExtendedFrontEndTdxViaStorage(
    const std::span<const std::byte> bytes, const asset::DecodeLimits limits)
{
    if (bytes.size() < 4U)
    {
        return std::unexpected(AssetError(
            asset::DecodeErrorCode::Truncated, "extended front-end texture header is truncated"));
    }
    const std::uint16_t header_flags = static_cast<std::uint16_t>(
        std::to_integer<std::uint8_t>(bytes[2U]) |
        (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(bytes[3U])) << 8U));

    auto measured = retail::DecodeTdxTextureStorageMeasured(bytes, limits);
    if (!measured)
        return std::unexpected(measured.error());

    DiagnosticProjectionPolicy policy{};
    policy.block_index = 0U;
    policy.plane_index = 0U;
    policy.packed24_rgb_order = DiagnosticRgbOrder::Rgb;
    policy.indexed_channel_order = DiagnosticChannelOrder::Rgba;
    policy.indexed_alpha_scale = DiagnosticAlphaScale::Ps2GsDoubleClamped;
    policy.indexed8_palette_order = DiagnosticPaletteOrder::Ps2Csm1BlockSwap;
    policy.indexed4_nibble_order = DiagnosticNibbleOrder::LowNibbleFirst;
    policy.packed32_channel_order = DiagnosticChannelOrder::Rgba;
    policy.packed32_alpha_scale = DiagnosticAlphaScale::Ps2GsDoubleClamped;
    policy.indexed_packed32_swizzle = DiagnosticSwizzleOrder::Ps2GsPsmct32;

    const auto expanded = ExpandTextureStorageToRgba8(measured->storage, policy);
    if (!expanded)
    {
        return std::unexpected(AssetError(asset::DecodeErrorCode::UnsupportedVariant,
            "extended front-end texture storage could not be expanded"));
    }
    if (expanded->width == 0U || expanded->height == 0U)
    {
        return std::unexpected(AssetError(
            asset::DecodeErrorCode::Malformed, "extended front-end texture has zero dimension"));
    }
    std::uint64_t pixel_count = 0U;
    std::uint64_t expected_rgba_bytes = 0U;
    if (!Multiply(expanded->width, expanded->height, pixel_count) ||
        !Multiply(pixel_count, 4ULL, expected_rgba_bytes) ||
        expanded->rgba8_pixels.size() != expected_rgba_bytes)
    {
        return std::unexpected(AssetError(asset::DecodeErrorCode::Malformed,
            "extended front-end texture pixel count is inconsistent"));
    }

    asset::IndexedImageIR image{};
    image.width = expanded->width;
    image.height = expanded->height;
    image.source_encoding = asset::IndexedImageEncoding::Indexed8;
    image.indices.resize(static_cast<std::size_t>(pixel_count));
    std::unordered_map<std::uint32_t, std::uint8_t> palette_lookup;
    palette_lookup.reserve(256U);

    bool too_many_colors = false;
    for (std::size_t i = 0U; i < static_cast<std::size_t>(pixel_count); ++i)
    {
        const std::size_t p = i * 4U;
        const std::uint8_t r = expanded->rgba8_pixels[p + 0U];
        const std::uint8_t g = expanded->rgba8_pixels[p + 1U];
        const std::uint8_t b = expanded->rgba8_pixels[p + 2U];
        const std::uint8_t a = expanded->rgba8_pixels[p + 3U];
        const std::uint8_t gs_a =
            static_cast<std::uint8_t>((static_cast<std::uint32_t>(a) * 128U + 127U) / 255U);
        const std::uint32_t packed =
            static_cast<std::uint32_t>(r) |
            (static_cast<std::uint32_t>(g) << 8U) |
            (static_cast<std::uint32_t>(b) << 16U) |
            (static_cast<std::uint32_t>(gs_a) << 24U);
        const auto found = palette_lookup.find(packed);
        if (found != palette_lookup.end())
        {
            image.indices[i] = found->second;
        }
        else if (image.palette.size() >= 256U)
        {
            too_many_colors = true;
            break;
        }
        else
        {
            const auto idx = static_cast<std::uint8_t>(image.palette.size());
            palette_lookup.emplace(packed, idx);
            image.palette.push_back(asset::RawGsRgba8{
                .red = r,
                .green = g,
                .blue = b,
                .alpha = gs_a,
            });
            image.indices[i] = idx;
        }
    }

    const FrontEndTextureAlphaMode alpha_mode = ((header_flags & 4U) != 0U)
        ? FrontEndTextureAlphaMode::UsesPaletteAlpha
        : FrontEndTextureAlphaMode::IgnoresTextureAlpha;
    if (too_many_colors)
    {
        return ExtendedFrontEndTdxResult{
            .image = std::nullopt,
            .alpha_mode = alpha_mode,
            .decoded_items = measured->decoded_items,
            .logical_output_bytes = measured->logical_output_bytes,
            .peak_scratch_bytes = expanded->rgba8_pixels.size(),
        };
    }

    std::uint64_t palette_bytes = 0U;
    std::uint64_t retained_output = 0U;
    if (!Multiply(image.palette.size(), sizeof(asset::RawGsRgba8), palette_bytes) ||
        !Add(sizeof(asset::IndexedImageIR), image.indices.size(), retained_output) ||
        !Add(retained_output, palette_bytes, retained_output))
    {
        return std::unexpected(AssetError(
            asset::DecodeErrorCode::Overflow, "extended front-end texture output size overflows"));
    }

    return ExtendedFrontEndTdxResult{
        .image = std::move(image),
        .alpha_mode = alpha_mode,
        .decoded_items = measured->decoded_items,
        .logical_output_bytes = retained_output,
        .peak_scratch_bytes = expanded->rgba8_pixels.size(),
    };
}

class FrontEndLoadBudget final
{
public:
    class RetainedScratchCheckpoint final
    {
    public:
        explicit RetainedScratchCheckpoint(FrontEndLoadBudget& budget) noexcept
            : budget_(budget), retained_scratch_bytes_(budget.retained_scratch_bytes_)
        {
        }

        ~RetainedScratchCheckpoint()
        {
            budget_.RestoreRetainedScratch(retained_scratch_bytes_);
        }

        RetainedScratchCheckpoint(const RetainedScratchCheckpoint&) = delete;
        RetainedScratchCheckpoint& operator=(const RetainedScratchCheckpoint&) = delete;
        RetainedScratchCheckpoint(RetainedScratchCheckpoint&&) = delete;
        RetainedScratchCheckpoint& operator=(RetainedScratchCheckpoint&&) = delete;

    private:
        FrontEndLoadBudget& budget_;
        std::uint64_t retained_scratch_bytes_ = 0U;
    };

    [[nodiscard]] static asset::DecodeResult<FrontEndLoadBudget> Create(
        const asset::DecodeLimits caller_limits)
    {
        asset::DecodeLimits limits{
            .maximum_input_bytes = std::min(caller_limits.maximum_input_bytes,
                kFrontEndMaximumAggregateInputBytes),
            .maximum_output_bytes = std::min(caller_limits.maximum_output_bytes,
                kFrontEndMaximumAggregateOutputBytes),
            .maximum_scratch_bytes = std::min(caller_limits.maximum_scratch_bytes,
                kFrontEndMaximumAggregateScratchBytes),
            .maximum_items = std::min(caller_limits.maximum_items,
                kFrontEndMaximumAggregateItems),
            .maximum_string_bytes = std::min(caller_limits.maximum_string_bytes,
                retail::kFrontendMaximumStringBytes),
            .maximum_nesting_depth = std::min(caller_limits.maximum_nesting_depth,
                kFrontEndMaximumNestingDepth),
        };
        FrontEndLoadBudget budget(limits);
        auto bundle = budget.Commit(0U, 1U, sizeof(FrontEndScreenBundle), 0U,
            "front-end bundle");
        if (!bundle)
            return std::unexpected(bundle.error());
        return budget;
    }

    [[nodiscard]] RetainedScratchCheckpoint MakeRetainedScratchCheckpoint() noexcept
    {
        return RetainedScratchCheckpoint(*this);
    }

    [[nodiscard]] asset::DecodeResult<asset::DecodeLimits> ChildLimits(
        const std::uint32_t container_depth) const
    {
        if (container_depth > limits_.maximum_nesting_depth)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "front-end route exceeds the nesting-depth limit"));
        }
        return asset::DecodeLimits{
            .maximum_input_bytes = remaining_input_bytes_,
            .maximum_output_bytes = remaining_output_bytes_,
            // Retained archive/index/reference workspace shares the operation
            // allowance. A child may reuse only the transient headroom left
            // after those live allocations have been debited.
            .maximum_scratch_bytes = remaining_scratch_bytes_,
            .maximum_items = remaining_items_,
            .maximum_string_bytes = limits_.maximum_string_bytes,
            .maximum_nesting_depth = limits_.maximum_nesting_depth - container_depth,
        };
    }

    [[nodiscard]] asset::DecodeResult<void> Commit(const std::uint64_t input_bytes,
        const std::uint64_t item_count, const std::uint64_t output_bytes,
        const std::uint64_t scratch_bytes, const std::string_view description)
    {
        // Decoder scratch is transient. Every sequential texture decode may
        // reuse the same GS workspace, but that peak must still fit beside all
        // retained workspace that is live at the time of the decode.
        if (input_bytes > remaining_input_bytes_ || item_count > remaining_items_ ||
            output_bytes > remaining_output_bytes_ ||
            scratch_bytes > remaining_scratch_bytes_)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                std::string(description) + " exceeded the shared front-end operation budget"));
        }
        std::uint64_t observed_scratch_bytes = 0U;
        if (!Add(retained_scratch_bytes_, scratch_bytes, observed_scratch_bytes))
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                "front-end scratch size overflows"));
        }
        remaining_input_bytes_ -= input_bytes;
        remaining_items_ -= item_count;
        remaining_output_bytes_ -= output_bytes;
        peak_scratch_bytes_ = std::max(peak_scratch_bytes_, observed_scratch_bytes);
        return {};
    }

    [[nodiscard]] asset::DecodeResult<void> CommitRetained(
        const std::uint64_t input_bytes, const std::uint64_t item_count,
        const std::uint64_t output_bytes, const std::uint64_t scratch_bytes,
        const std::string_view description)
    {
        if (input_bytes > remaining_input_bytes_ || item_count > remaining_items_ ||
            output_bytes > remaining_output_bytes_ ||
            scratch_bytes > remaining_scratch_bytes_)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                std::string(description) + " exceeded the shared front-end operation budget"));
        }
        std::uint64_t retained_scratch_bytes = 0U;
        if (!Add(retained_scratch_bytes_, scratch_bytes, retained_scratch_bytes))
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                "front-end retained scratch size overflows"));
        }
        remaining_input_bytes_ -= input_bytes;
        remaining_items_ -= item_count;
        remaining_output_bytes_ -= output_bytes;
        remaining_scratch_bytes_ -= scratch_bytes;
        retained_scratch_bytes_ = retained_scratch_bytes;
        peak_scratch_bytes_ = std::max(peak_scratch_bytes_, retained_scratch_bytes_);
        return {};
    }

private:
    void RestoreRetainedScratch(const std::uint64_t retained_scratch_bytes) noexcept
    {
        // The checkpoint can only restore an earlier value from this budget.
        // Peak usage deliberately remains historical and is never rewound.
        retained_scratch_bytes_ = retained_scratch_bytes;
        remaining_scratch_bytes_ =
            limits_.maximum_scratch_bytes - retained_scratch_bytes_;
    }

    explicit FrontEndLoadBudget(const asset::DecodeLimits limits) noexcept
        : limits_(limits),
          remaining_input_bytes_(limits.maximum_input_bytes),
          remaining_output_bytes_(limits.maximum_output_bytes),
          remaining_scratch_bytes_(limits.maximum_scratch_bytes),
          remaining_items_(limits.maximum_items)
    {
    }

    asset::DecodeLimits limits_;
    std::uint64_t remaining_input_bytes_ = 0;
    std::uint64_t remaining_output_bytes_ = 0;
    std::uint64_t remaining_scratch_bytes_ = 0;
    std::uint64_t remaining_items_ = 0;
    std::uint64_t retained_scratch_bytes_ = 0;
    // High-water mark of retained workspace plus one transient decoder peak.
    std::uint64_t peak_scratch_bytes_ = 0;
};

[[nodiscard]] asset::DecodeResult<void> PreflightArchiveDirectory(
    const std::span<const std::byte> bytes, LevelDecodeBudget& budget,
    const std::string_view description)
{
    // HOG parsing owns one directory entry per header count. Debit that count before the parser
    // reserves its vectors; malformed short headers are left to the archive parser to classify.
    if (bytes.size() < 0x14U + sizeof(std::uint32_t))
        return {};
    return budget.ConsumeItems(ReadU32(bytes, 4U), description);
}

using ArchiveDirectory = std::unordered_map<std::string, const archive::HogEntry*>;
using SortedArchiveEntries = std::vector<std::pair<std::string, const archive::HogEntry*>>;

[[nodiscard]] asset::DecodeResult<std::uint64_t> LocatorWorkspaceUpperBound(
    const asset::SourceLocator& locator, const asset::DecodeLimits limits)
{
    std::uint64_t component_objects = 0;
    std::uint64_t workspace =
        sizeof(std::string) + sizeof(std::vector<std::string>);
    if (locator.game_path.size() > limits.maximum_string_bytes)
        return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
            "source locator path exceeds the string limit"));
    if (!Multiply(locator.hog_entries.size(), sizeof(std::string), component_objects) ||
        !Add(workspace, component_objects, workspace) ||
        !Add(workspace, locator.game_path.size(), workspace))
        return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
            "source locator workspace size overflows"));

    for (const auto& component : locator.hog_entries)
    {
        if (component.size() > limits.maximum_string_bytes)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "source locator component exceeds the string limit"));
        if (!Add(workspace, component.size(), workspace))
            return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                "source locator workspace size overflows"));
    }
    return workspace;
}

[[nodiscard]] asset::DecodeResult<std::uint64_t> DirectoryWorkspaceUpperBound(
    const archive::HogArchive& archive, const asset::DecodeLimits limits)
{
    // Logical hash storage per entry: the value object, a node link, a bucket link, and one cached
    // hash/metadata word. Spare implementation-selected bucket capacity is deliberately excluded.
    constexpr std::uint64_t entry_objects =
        sizeof(ArchiveDirectory::value_type) + 3U * sizeof(void*);
    std::uint64_t entries = 0;
    std::uint64_t workspace = 0;
    if (!Multiply(archive.entries().size(), entry_objects, entries) ||
        !Add(workspace, entries, workspace))
        return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
            "source locator directory workspace size overflows"));
    for (const auto& entry : archive.entries())
    {
        if (entry.name.size() > limits.maximum_string_bytes)
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "source locator directory name exceeds the string limit"));
        if (!Add(workspace, entry.name.size(), workspace))
            return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                "source locator directory workspace size overflows"));
    }
    return workspace;
}

[[nodiscard]] asset::DecodeResult<std::string> NormalizeArchiveName(
    const std::string_view name, const asset::DecodeLimits limits)
{
    if (name.size() > limits.maximum_string_bytes)
        return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
            "archive name exceeds the decoder string limit"));
    auto normalized = vfs::NormalizeGamePath(name);
    if (!normalized)
        return std::unexpected(AssetError(asset::DecodeErrorCode::InvalidReference,
            "archive contains an unsafe name"));
    if (normalized->size() > limits.maximum_string_bytes)
        return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
            "normalized archive name exceeds the decoder string limit"));
    return std::move(*normalized);
}

[[nodiscard]] asset::DecodeResult<ArchiveDirectory> BuildArchiveDirectory(
    const archive::HogArchive& archive, const asset::DecodeLimits limits)
{
    ArchiveDirectory directory;
    directory.reserve(archive.entries().size());
    for (const auto& entry : archive.entries())
    {
        auto normalized = NormalizeArchiveName(entry.name, limits);
        if (!normalized)
            return std::unexpected(normalized.error());
        if (!directory.emplace(std::move(*normalized), &entry).second)
            return std::unexpected(AssetError(asset::DecodeErrorCode::DuplicateReference,
                "archive contains duplicate normalized names"));
    }
    return directory;
}

[[nodiscard]] asset::DecodeResult<SortedArchiveEntries> BuildSortedHogEntries(
    const std::span<const archive::HogEntry> archive_entries,
    const asset::DecodeLimits limits)
{
    SortedArchiveEntries entries;
    entries.reserve(archive_entries.size());
    for (const auto& entry : archive_entries)
    {
        auto normalized = NormalizeArchiveName(entry.name, limits);
        if (!normalized)
            return std::unexpected(normalized.error());
        entries.emplace_back(std::move(*normalized), &entry);
    }
    std::ranges::sort(entries, [](const auto& left, const auto& right) {
        return left.first < right.first;
    });
    for (std::size_t index = 1U; index < entries.size(); ++index)
    {
        if (entries[index - 1U].first == entries[index].first)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::DuplicateReference,
                "archive contains duplicate normalized names"));
        }
    }
    return entries;
}

[[nodiscard]] asset::DecodeResult<ArchiveDirectory> BuildMeasuredArchiveDirectory(
    const archive::HogArchive& archive, const asset::DecodeLimits limits,
    const std::uint64_t locator_workspace, SourceResolveBudget& budget)
{
    auto directory_workspace = DirectoryWorkspaceUpperBound(archive, limits);
    if (!directory_workspace)
        return std::unexpected(directory_workspace.error());
    std::uint64_t combined_workspace = 0;
    if (!Add(locator_workspace, *directory_workspace, combined_workspace))
        return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
            "source locator resolution workspace size overflows"));
    auto scratch = budget.ObserveScratch(combined_workspace);
    if (!scratch)
        return std::unexpected(scratch.error());
    return BuildArchiveDirectory(archive, limits);
}

[[nodiscard]] asset::DecodeResult<void> CommitFrontEndArchiveInput(
    const std::span<const std::byte> bytes, FrontEndLoadBudget& budget,
    const std::string_view description)
{
    const std::uint64_t directory_items = bytes.size() >= 8U ? ReadU32(bytes, 4U) : 0U;
    return budget.Commit(bytes.size(), directory_items, 0U, 0U, description);
}

[[nodiscard]] asset::DecodeResult<ArchiveDirectory> BuildFrontEndArchiveDirectory(
    const archive::HogArchive& archive, const asset::DecodeLimits limits,
    FrontEndLoadBudget& budget, const std::string_view description)
{
    auto workspace = DirectoryWorkspaceUpperBound(archive, limits);
    if (!workspace)
        return std::unexpected(workspace.error());
    auto committed = budget.CommitRetained(0U, 0U, 0U, *workspace, description);
    if (!committed)
        return std::unexpected(committed.error());
    return BuildArchiveDirectory(archive, limits);
}

[[nodiscard]] asset::DecodeResult<std::string> NormalizeFrontEndDependency(
    const std::string_view reference, const std::string_view required_suffix,
    const bool append_missing_suffix, const asset::DecodeLimits limits)
{
    auto normalized = NormalizeArchiveName(reference, limits);
    if (!normalized)
        return std::unexpected(normalized.error());
    if (normalized->find('/') != std::string::npos)
    {
        return std::unexpected(AssetError(asset::DecodeErrorCode::InvalidReference,
            "front-end dependency is not a leaf archive member"));
    }
    if (normalized->ends_with(required_suffix))
        return normalized;
    if (!append_missing_suffix || normalized->find('.') != std::string::npos)
    {
        return std::unexpected(AssetError(asset::DecodeErrorCode::InvalidReference,
            "front-end dependency has an unsupported member suffix"));
    }
    std::uint64_t extended_size = 0;
    if (!Add(normalized->size(), required_suffix.size(), extended_size))
    {
        return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
            "front-end dependency name size overflows"));
    }
    if (extended_size > limits.maximum_string_bytes)
    {
        return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
            "front-end dependency name exceeds the string limit"));
    }
    normalized->append(required_suffix);
    return normalized;
}

[[nodiscard]] asset::DecodeResult<std::string> NormalizeFrontEndScope(
    const std::string_view scope, const asset::DecodeLimits limits)
{
    auto normalized = NormalizeArchiveName(scope, limits);
    if (!normalized)
        return std::unexpected(normalized.error());
    if (normalized->find('/') != std::string::npos ||
        normalized->find('.') != std::string::npos)
    {
        return std::unexpected(AssetError(asset::DecodeErrorCode::InvalidReference,
            "front-end visual scope is not a leaf archive stem"));
    }
    return normalized;
}

using FrontEndDependencySet = std::set<std::string, std::less<>>;
using FrontEndScopedResourceSet =
    std::map<std::string, FrontEndVisualScope::ResourceSet, std::less<>>;

[[nodiscard]] asset::DecodeResult<void> CollectFrontEndTextureReferences(
    const asset::FrontendVisualNodeIR& node, FrontEndDependencySet& references,
    const asset::DecodeLimits limits)
{
    if (node.texture_member)
    {
        auto normalized = NormalizeFrontEndDependency(
            *node.texture_member, ".TDX", false, limits);
        if (!normalized)
            return std::unexpected(normalized.error());
        references.insert(std::move(*normalized));
    }
    for (const auto& child : node.children)
    {
        auto collected = CollectFrontEndTextureReferences(child, references, limits);
        if (!collected)
            return collected;
    }
    return {};
}

[[nodiscard]] asset::DecodeResult<void> CollectFrontEndFontReferences(
    const asset::FrontendWidgetIR& node, FrontEndDependencySet& references,
    const asset::DecodeLimits limits)
{
    if (node.font_reference)
    {
        if (node.font_reference->empty())
        {
            references.emplace(kDefaultFrontEndFontMember);
        }
        else
        {
            auto normalized = NormalizeFrontEndDependency(
                *node.font_reference, ".FNT", true, limits);
            if (!normalized)
                return std::unexpected(normalized.error());
            references.insert(std::move(*normalized));
        }
    }
    for (const auto& child : node.children)
    {
        auto collected = CollectFrontEndFontReferences(child, references, limits);
        if (!collected)
            return collected;
    }
    return {};
}

[[nodiscard]] asset::DecodeResult<void> CollectFrontEndScopedResources(
    const asset::FrontendWidgetIR& node, const std::string_view primary_scope,
    const bool parentless, FrontEndScopedResourceSet& scopes,
    const asset::DecodeLimits limits)
{
    if (node.binding)
    {
        const std::string_view source_scope = node.binding->scope_reference.empty()
            ? primary_scope
            : std::string_view(node.binding->scope_reference);
        auto normalized_scope = NormalizeFrontEndScope(source_scope, limits);
        if (!normalized_scope)
            return std::unexpected(normalized_scope.error());

        const std::string_view source_resource = node.binding->resource_reference.empty()
            ? std::string_view(node.identifier)
            : std::string_view(node.binding->resource_reference);
        std::uint64_t resource_size = source_resource.size();
        constexpr std::string_view root_suffix = "_root";
        if (parentless && !Add(resource_size, root_suffix.size(), resource_size))
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                "front-end visual resource name size overflows"));
        }
        if (resource_size == 0U)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::InvalidReference,
                "front-end visual resource name is empty"));
        }
        if (resource_size > limits.maximum_string_bytes)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "front-end visual resource name exceeds the string limit"));
        }

        std::string resource(source_resource);
        if (parentless)
            resource.append(root_suffix);
        auto [scope, inserted] = scopes.try_emplace(std::move(*normalized_scope));
        if (inserted && scopes.size() > kFrontEndMaximumVisualScopes)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "front-end visual scopes exceed the fixed cache limit"));
        }
        scope->second.insert(std::move(resource));
    }

    for (const auto& child : node.children)
    {
        auto collected = CollectFrontEndScopedResources(
            child, primary_scope, false, scopes, limits);
        if (!collected)
            return collected;
    }
    return {};
}

[[nodiscard]] const asset::FrontendVisualNodeIR* FindFrontEndVisualResource(
    const asset::FrontendVisualNodeIR& node,
    const std::string_view exact_identifier) noexcept
{
    if (node.identifier == exact_identifier)
        return &node;
    for (const auto& child : node.children)
    {
        if (const auto* match = FindFrontEndVisualResource(child, exact_identifier);
            match != nullptr)
        {
            return match;
        }
    }
    return nullptr;
}

[[nodiscard]] asset::DecodeResult<void> CollectScopedFrontEndTextureReferences(
    const asset::FrontendVisualDocumentIR& document,
    const FrontEndVisualScope::ResourceSet& resources,
    FrontEndDependencySet& references, const asset::DecodeLimits limits)
{
    for (const auto& resource : resources)
    {
        const auto* node = FindFrontEndVisualResource(document.root, resource);
        if (node == nullptr)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::InvalidReference,
                "front-end visual resource does not resolve"));
        }
        auto collected = CollectFrontEndTextureReferences(*node, references, limits);
        if (!collected)
            return collected;
    }
    return {};
}

[[nodiscard]] asset::DecodeResult<void> CommitFrontEndDependencySet(
    const FrontEndDependencySet& references, FrontEndLoadBudget& budget,
    const std::string_view description)
{
    constexpr std::uint64_t node_overhead = sizeof(std::string) + 3U * sizeof(void*);
    std::uint64_t scratch_bytes = sizeof(FrontEndDependencySet);
    for (const auto& reference : references)
    {
        if (!Add(scratch_bytes, node_overhead, scratch_bytes) ||
            !Add(scratch_bytes, reference.size(), scratch_bytes))
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                "front-end dependency workspace size overflows"));
        }
    }
    return budget.CommitRetained(
        0U, references.size(), 0U, scratch_bytes, description);
}

[[nodiscard]] asset::DecodeResult<void> CommitFrontEndScopedResourceSet(
    const FrontEndScopedResourceSet& scopes, FrontEndLoadBudget& budget)
{
    constexpr std::uint64_t map_node_bytes =
        sizeof(FrontEndScopedResourceSet::value_type) + 3U * sizeof(void*);
    constexpr std::uint64_t set_node_bytes =
        sizeof(FrontEndVisualScope::ResourceSet::value_type) + 3U * sizeof(void*);
    std::uint64_t items = 0U;
    std::uint64_t scratch_bytes = sizeof(FrontEndScopedResourceSet);
    for (const auto& [scope, resources] : scopes)
    {
        if (!Add(items, 1U, items) || !Add(items, resources.size(), items) ||
            !Add(scratch_bytes, map_node_bytes, scratch_bytes) ||
            !Add(scratch_bytes, scope.size(), scratch_bytes))
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                "front-end visual-scope workspace size overflows"));
        }
        for (const auto& resource : resources)
        {
            if (!Add(scratch_bytes, set_node_bytes, scratch_bytes) ||
                !Add(scratch_bytes, resource.size(), scratch_bytes))
            {
                return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                    "front-end visual-resource workspace size overflows"));
            }
        }
    }
    return budget.CommitRetained(
        0U, items, 0U, scratch_bytes, "front-end visual-scope references");
}

[[nodiscard]] asset::DecodeResult<std::uint64_t> FrontEndVisualScopeOutputBytes(
    const std::string_view scope,
    const FrontEndVisualScope::ResourceSet& resources)
{
    constexpr std::uint64_t map_node_bytes =
        sizeof(FrontEndScreenBundle::VisualScopeMap::value_type) + 3U * sizeof(void*);
    constexpr std::uint64_t set_node_bytes =
        sizeof(FrontEndVisualScope::ResourceSet::value_type) + 3U * sizeof(void*);
    std::uint64_t output_bytes = map_node_bytes;
    if (!Add(output_bytes, scope.size(), output_bytes))
    {
        return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
            "front-end visual-scope output size overflows"));
    }
    for (const auto& resource : resources)
    {
        if (!Add(output_bytes, set_node_bytes, output_bytes) ||
            !Add(output_bytes, resource.size(), output_bytes))
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                "front-end visual-resource output size overflows"));
        }
    }
    return output_bytes;
}

[[nodiscard]] asset::DecodeResult<const archive::HogEntry*> FindFrontEndDependency(
    const ArchiveDirectory& directory, const std::string& normalized_name)
{
    const auto match = directory.find(normalized_name);
    if (match == directory.end())
    {
        return std::unexpected(AssetError(asset::DecodeErrorCode::InvalidReference,
            "front-end dependency does not resolve"));
    }
    return match->second;
}

[[nodiscard]] asset::DecodeResult<std::uint64_t> FntLogicalOutputBytes(
    const retail::FntV3IR& font)
{
    std::uint64_t glyph_bytes = 0;
    std::uint64_t output_bytes = sizeof(retail::FntV3IR);
    if (!Multiply(font.glyphs.size(), sizeof(retail::FntV3GlyphIR), glyph_bytes) ||
        !Add(output_bytes, glyph_bytes, output_bytes) ||
        !Add(output_bytes, font.atlas_reference.size(), output_bytes))
    {
        return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
            "front-end font output size overflows"));
    }
    return output_bytes;
}

[[nodiscard]] asset::DecodeResult<std::uint64_t> StringTableLogicalOutputBytes(
    const retail::RetailStringTableIR& table)
{
    std::uint64_t entry_bytes = 0;
    std::uint64_t output_bytes = sizeof(retail::RetailStringTableIR);
    if (!Multiply(table.entries.size(), sizeof(retail::RetailStringEntryIR), entry_bytes) ||
        !Add(output_bytes, entry_bytes, output_bytes))
    {
        return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
            "front-end string-table output size overflows"));
    }
    for (const auto& entry : table.entries)
    {
        if (!Add(output_bytes, entry.key.size(), output_bytes) ||
            !Add(output_bytes, entry.value.size(), output_bytes))
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                "front-end string-table output size overflows"));
        }
    }
    return output_bytes;
}

[[nodiscard]] asset::DecodeResult<void> ValidateFrontEndTextReferences(
    const asset::FrontendWidgetIR& node, const retail::RetailStringTableIR& strings)
{
    if (node.text_reference && !node.text_reference->empty() &&
        node.text_reference->front() == '$')
    {
        if (node.text_reference->size() == 1U)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::InvalidReference,
                "front-end localized text reference has an empty key"));
        }
        if ((*node.text_reference)[1U] != '$' &&
            strings.Find(std::string_view(*node.text_reference).substr(1U)) == nullptr)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::InvalidReference,
                "front-end localized text reference does not resolve"));
        }
    }
    for (const auto& child : node.children)
    {
        auto validated = ValidateFrontEndTextReferences(child, strings);
        if (!validated)
            return validated;
    }
    return {};
}

template <typename Map>
[[nodiscard]] asset::DecodeResult<std::uint64_t> FrontEndMapEntryOutputBytes(
    const std::string_view normalized_name)
{
    std::uint64_t output_bytes = sizeof(typename Map::value_type);
    if (!Add(output_bytes, normalized_name.size(), output_bytes))
    {
        return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
            "front-end dependency output size overflows"));
    }
    return output_bytes;
}

[[nodiscard]] asset::DecodeResult<const archive::HogEntry*> FindArchiveEntry(
    const ArchiveDirectory& directory, const std::string_view name,
    const asset::DecodeLimits limits)
{
    auto normalized = NormalizeArchiveName(name, limits);
    if (!normalized)
        return std::unexpected(normalized.error());
    const auto match = directory.find(*normalized);
    if (match == directory.end())
        return std::unexpected(AssetError(asset::DecodeErrorCode::InvalidReference,
            "manifest archive reference does not resolve"));
    return match->second;
}

[[nodiscard]] asset::DecodeResult<const archive::HogEntry*> FindUniqueCol(
    const ArchiveDirectory& directory)
{
    const archive::HogEntry* match = nullptr;
    for (const auto& [name, entry] : directory)
    {
        if (!name.ends_with(".COL"))
            continue;
        if (match != nullptr)
            return std::unexpected(AssetError(asset::DecodeErrorCode::DuplicateReference,
                "cell archive contains more than one COL member"));
        match = entry;
    }
    if (match == nullptr)
        return std::unexpected(AssetError(asset::DecodeErrorCode::InvalidReference,
            "cell archive contains no COL member"));
    return match;
}

[[nodiscard]] asset::DecodeResult<const archive::HogEntry*> FindUniqueVum(
    const ArchiveDirectory& directory)
{
    const archive::HogEntry* match = nullptr;
    for (const auto& [name, entry] : directory)
    {
        if (!name.ends_with(".VUM"))
            continue;
        if (match != nullptr)
            return std::unexpected(AssetError(asset::DecodeErrorCode::DuplicateReference,
                "cell archive contains more than one VUM member"));
        match = entry;
    }
    if (match == nullptr)
        return std::unexpected(AssetError(asset::DecodeErrorCode::InvalidReference,
            "cell archive contains no VUM member"));
    return match;
}

[[nodiscard]] asset::DecodeResult<void> ValidateNestedArchiveSize(
    const std::span<const std::byte> bytes, const std::uint64_t maximum_bytes,
    const std::string_view description)
{
    if (bytes.size() > maximum_bytes)
        return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
            std::string(description) + " exceeds the configured nested-HOG byte limit"));
    return {};
}

[[nodiscard]] std::string_view TrimAsciiWhitespace(std::string_view value) noexcept
{
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
        value.remove_prefix(1);
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t' ||
                                 value.back() == '\r'))
        value.remove_suffix(1);
    return value;
}

[[nodiscard]] bool EqualsAsciiCaseInsensitive(
    const std::string_view left, const std::string_view right) noexcept
{
    if (left.size() != right.size())
        return false;
    for (std::size_t index = 0; index < left.size(); ++index)
    {
        const auto fold = [](const unsigned char value) {
            return value >= static_cast<unsigned char>('a') &&
                    value <= static_cast<unsigned char>('z')
                ? static_cast<unsigned char>(value - ('a' - 'A'))
                : value;
        };
        if (fold(static_cast<unsigned char>(left[index])) !=
            fold(static_cast<unsigned char>(right[index])))
            return false;
    }
    return true;
}

[[nodiscard]] std::expected<void, GameDataError> ValidateSystemConfig(
    const std::span<const std::byte> bytes)
{
    if (bytes.empty())
        return std::unexpected(Error(GameDataErrorCode::UnsupportedBuild,
            "SYSTEM.CNF is empty"));
    for (std::size_t index = 0; index < bytes.size(); ++index)
    {
        const auto value = std::to_integer<unsigned char>(bytes[index]);
        if (value != '\t' && value != '\r' && value != '\n' &&
            (value < 0x20U || value > 0x7EU))
            return std::unexpected(Error(GameDataErrorCode::UnsupportedBuild,
                "SYSTEM.CNF contains non-ASCII data"));
    }

    const auto* first = reinterpret_cast<const char*>(bytes.data());
    const std::string_view text(first, bytes.size());
    std::optional<std::string_view> boot_value;
    std::size_t cursor = 0;
    while (cursor <= text.size())
    {
        const std::size_t line_end = text.find('\n', cursor);
        const std::size_t count = line_end == std::string_view::npos
            ? text.size() - cursor
            : line_end - cursor;
        const std::string_view line = TrimAsciiWhitespace(text.substr(cursor, count));
        const std::size_t equals = line.find('=');
        if (equals != std::string_view::npos &&
            EqualsAsciiCaseInsensitive(TrimAsciiWhitespace(line.substr(0, equals)), "BOOT2"))
        {
            if (boot_value)
                return std::unexpected(Error(GameDataErrorCode::UnsupportedBuild,
                    "SYSTEM.CNF contains duplicate BOOT2 entries"));
            boot_value = TrimAsciiWhitespace(line.substr(equals + 1U));
        }
        if (line_end == std::string_view::npos)
            break;
        cursor = line_end + 1U;
    }

    if (!boot_value)
        return std::unexpected(Error(GameDataErrorCode::UnsupportedBuild,
            "SYSTEM.CNF has no BOOT2 entry"));
    if (!EqualsAsciiCaseInsensitive(*boot_value, kExpectedBootValue))
        return std::unexpected(Error(GameDataErrorCode::UnsupportedBuild,
            "unsupported retail build: expected NTSC-U SCUS-97264"));
    return {};
}

[[nodiscard]] std::expected<std::string, GameDataError> NormalizeLevelCode(
    const std::string_view level_code)
{
    if (level_code.empty() || level_code.size() > kMaximumLevelCodeBytes)
        return std::unexpected(Error(GameDataErrorCode::InvalidLevelCode,
            "level code must contain 1 to 32 ASCII letters or digits"));

    std::string normalized;
    normalized.reserve(level_code.size());
    for (const unsigned char value : level_code)
    {
        const bool is_upper = value >= static_cast<unsigned char>('A') &&
                              value <= static_cast<unsigned char>('Z');
        const bool is_lower = value >= static_cast<unsigned char>('a') &&
                              value <= static_cast<unsigned char>('z');
        const bool is_digit = value >= static_cast<unsigned char>('0') &&
                              value <= static_cast<unsigned char>('9');
        if (!is_upper && !is_lower && !is_digit)
            return std::unexpected(Error(GameDataErrorCode::InvalidLevelCode,
                "level code must contain only ASCII letters or digits"));
        normalized.push_back(static_cast<char>(is_lower ? value - ('a' - 'A') : value));
    }
    return normalized;
}
struct CustomAgentAssemblyOverrides
{
    AgentAppearanceSpec spec{};
    std::string bon_stem;
    std::string face_tdx_stem;
    std::string neck_tdx_stem;
    std::string hand_tdx_stem;
    bool omit_hair = false;
    bool omit_beard = false;
    std::string hair_skm_stem;
    std::string hair_tdx_stem;
    std::string eye_tdx_stem;
    std::string beard_tdx_stem;
    std::string makeup_tdx_stem;
    std::string hat_skm_stem;
    std::string hat_tdx_stem;
    std::string eyewear_skm_stem;
    std::string eyewear_tdx_stem;
    std::string shirt_skm_stem;
    std::string shirt_tdx_stem;
    std::string vest_skm_stem;
    std::string vest_tdx_stem;
    std::string pants_skm_stem;
    std::string pants_tdx_stem;
    std::string boots_skm_stem;
    std::string boots_tdx_stem;
};

[[nodiscard]] bool CompositeRgba8Over(
    OwnedRgba8Texture& destination, const OwnedRgba8Texture& overlay) noexcept
{
    if (destination.width == 0U || destination.height == 0U ||
        overlay.width == 0U || overlay.height == 0U)
    {
        return false;
    }
    const auto checked_rgba_bytes = [](const std::uint32_t w,
                                       const std::uint32_t h) noexcept -> std::optional<std::size_t> {
        const std::uint64_t pixels = static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h);
        if (pixels > std::numeric_limits<std::size_t>::max() / 4U)
            return std::nullopt;
        return static_cast<std::size_t>(pixels * 4ULL);
    };
    const auto dst_expected = checked_rgba_bytes(destination.width, destination.height);
    const auto src_expected = checked_rgba_bytes(overlay.width, overlay.height);
    if (!dst_expected || !src_expected ||
        destination.rgba8_pixels.size() != *dst_expected ||
        overlay.rgba8_pixels.size() != *src_expected)
    {
        return false;
    }

    const bool exact_size =
        (destination.width == overlay.width && destination.height == overlay.height);
    for (std::uint32_t y = 0U; y < destination.height; ++y)
    {
        for (std::uint32_t x = 0U; x < destination.width; ++x)
        {
            float sr = 0.0F;
            float sg = 0.0F;
            float sb = 0.0F;
            float sa = 0.0F;
            if (exact_size)
            {
                const std::size_t soff =
                    (static_cast<std::size_t>(y) * overlay.width + x) * 4U;
                sr = static_cast<float>(overlay.rgba8_pixels[soff + 0U]);
                sg = static_cast<float>(overlay.rgba8_pixels[soff + 1U]);
                sb = static_cast<float>(overlay.rgba8_pixels[soff + 2U]);
                sa = static_cast<float>(overlay.rgba8_pixels[soff + 3U]);
            }
            else
            {
                const float u =
                    (static_cast<float>(x) + 0.5F) *
                        (static_cast<float>(overlay.width) /
                         static_cast<float>(destination.width)) -
                    0.5F;
                const float v =
                    (static_cast<float>(y) + 0.5F) *
                        (static_cast<float>(overlay.height) /
                         static_cast<float>(destination.height)) -
                    0.5F;
                const float cu = std::clamp(u, 0.0F, static_cast<float>(overlay.width - 1U));
                const float cv = std::clamp(v, 0.0F, static_cast<float>(overlay.height - 1U));
                const auto x0 = static_cast<std::uint32_t>(std::floor(cu));
                const auto y0 = static_cast<std::uint32_t>(std::floor(cv));
                const std::uint32_t x1 = (x0 + 1U < overlay.width) ? (x0 + 1U) : (overlay.width - 1U);
                const std::uint32_t y1 = (y0 + 1U < overlay.height) ? (y0 + 1U) : (overlay.height - 1U);
                const float fx = cu - static_cast<float>(x0);
                const float fy = cv - static_cast<float>(y0);

                const std::size_t o00 = (static_cast<std::size_t>(y0) * overlay.width + x0) * 4U;
                const std::size_t o10 = (static_cast<std::size_t>(y0) * overlay.width + x1) * 4U;
                const std::size_t o01 = (static_cast<std::size_t>(y1) * overlay.width + x0) * 4U;
                const std::size_t o11 = (static_cast<std::size_t>(y1) * overlay.width + x1) * 4U;

                const float w00 = (1.0F - fx) * (1.0F - fy);
                const float w10 = fx * (1.0F - fy);
                const float w01 = (1.0F - fx) * fy;
                const float w11 = fx * fy;

                sr = overlay.rgba8_pixels[o00 + 0U] * w00 + overlay.rgba8_pixels[o10 + 0U] * w10 +
                     overlay.rgba8_pixels[o01 + 0U] * w01 + overlay.rgba8_pixels[o11 + 0U] * w11;
                sg = overlay.rgba8_pixels[o00 + 1U] * w00 + overlay.rgba8_pixels[o10 + 1U] * w10 +
                     overlay.rgba8_pixels[o01 + 1U] * w01 + overlay.rgba8_pixels[o11 + 1U] * w11;
                sb = overlay.rgba8_pixels[o00 + 2U] * w00 + overlay.rgba8_pixels[o10 + 2U] * w10 +
                     overlay.rgba8_pixels[o01 + 2U] * w01 + overlay.rgba8_pixels[o11 + 2U] * w11;
                sa = overlay.rgba8_pixels[o00 + 3U] * w00 + overlay.rgba8_pixels[o10 + 3U] * w10 +
                     overlay.rgba8_pixels[o01 + 3U] * w01 + overlay.rgba8_pixels[o11 + 3U] * w11;
            }

            const float alpha = std::clamp(sa / 255.0F, 0.0F, 1.0F);
            if (!(alpha > 0.0F))
                continue;
            const float inv_alpha = 1.0F - alpha;
            const std::size_t doff =
                (static_cast<std::size_t>(y) * destination.width + x) * 4U;
            destination.rgba8_pixels[doff + 0U] = static_cast<std::uint8_t>(std::clamp(
                std::lround(sr * alpha + static_cast<float>(destination.rgba8_pixels[doff + 0U]) *
                                             inv_alpha),
                0L, 255L));
            destination.rgba8_pixels[doff + 1U] = static_cast<std::uint8_t>(std::clamp(
                std::lround(sg * alpha + static_cast<float>(destination.rgba8_pixels[doff + 1U]) *
                                             inv_alpha),
                0L, 255L));
            destination.rgba8_pixels[doff + 2U] = static_cast<std::uint8_t>(std::clamp(
                std::lround(sb * alpha + static_cast<float>(destination.rgba8_pixels[doff + 2U]) *
                                             inv_alpha),
                0L, 255L));
            const float dst_alpha =
                static_cast<float>(destination.rgba8_pixels[doff + 3U]) / 255.0F;
            const float out_alpha = std::clamp(alpha + dst_alpha * inv_alpha, 0.0F, 1.0F);
            destination.rgba8_pixels[doff + 3U] = static_cast<std::uint8_t>(
                std::clamp(std::lround(out_alpha * 255.0F), 0L, 255L));
        }
    }
    return true;
}
} // namespace

struct GameDataService::Impl
{
    [[nodiscard]] std::expected<LoadedSkinnedActorBundle, GameDataError> LoadActorFromScopes(
        const std::string& level, std::string_view model_stem,
        std::uint32_t variant, std::string_view creation_preset,
        ActorClipSource clips = ActorClipSource::Gameplay,
        const CustomAgentAssemblyOverrides* custom_overrides = nullptr) const;

    GameDataIdentity identity;
    vfs::VirtualFileSystem files;
    GameDataServiceConfig config;
    OpeningMovieArchiveState opening_movie_archive_state =
        OpeningMovieArchiveState::Missing;
    std::shared_ptr<const void> source_identity = std::make_shared<SourceIdentityToken>();
};

std::string_view RetailBuildName(const RetailBuild build) noexcept
{
    switch (build)
    {
    case RetailBuild::NtscUScus97264:
        return "NTSC-U SCUS-97264";
    }
    return "unknown";
}

std::string_view GameDataErrorCodeName(const GameDataErrorCode code) noexcept
{
    switch (code)
    {
    case GameDataErrorCode::InvalidConfiguration:
        return "invalid-configuration";
    case GameDataErrorCode::ForeignService:
        return "foreign-service";
    case GameDataErrorCode::MountFailed:
        return "mount-failed";
    case GameDataErrorCode::MissingRequiredFile:
        return "missing-required-file";
    case GameDataErrorCode::UnsupportedBuild:
        return "unsupported-build";
    case GameDataErrorCode::InvalidLevelCode:
        return "invalid-level-code";
    case GameDataErrorCode::ReadFailed:
        return "read-failed";
    case GameDataErrorCode::MalformedArchive:
        return "malformed-archive";
    case GameDataErrorCode::DecodeFailed:
        return "decode-failed";
    }
    return "unknown";
}

std::expected<GameDataService, GameDataError> GameDataService::Open(
    GameDataServiceConfig config)
{
    OMEGA_DEBUG_BREAK_SUBSYSTEM_ENTRY("omega_content");
    if (config.root.empty() || config.maximum_system_config_bytes == 0 ||
        config.maximum_pop_bytes == 0 || config.maximum_data_hog_bytes == 0 ||
        config.maximum_nested_hog_bytes == 0)
        return std::unexpected(Error(GameDataErrorCode::InvalidConfiguration,
            "game-data root and byte limits must be non-empty"));

    auto impl = std::make_unique<Impl>();
    impl->config = std::move(config);
    std::error_code source_error;
    const auto source_status = std::filesystem::status(impl->config.root, source_error);
    if (source_error)
        return std::unexpected(Error(GameDataErrorCode::MountFailed,
            "unable to mount game-data root"));

    std::expected<void, std::string> mounted = std::unexpected("unsupported game-data source");
    if (std::filesystem::is_directory(source_status))
        mounted = impl->files.MountDirectory(impl->config.root);
    else if (std::filesystem::is_regular_file(source_status) && HasIsoExtension(impl->config.root))
        mounted = impl->files.MountIso9660(impl->config.root);
    if (!mounted)
        return std::unexpected(Error(GameDataErrorCode::MountFailed,
            "unable to mount game-data root"));

    const auto opening_movie_archive_mounted = impl->files.MountHogFromGameFile(
        kOpeningMovieArchiveMountRoot, kOpeningMovieArchiveGamePath);
    impl->files.Freeze();
    if (opening_movie_archive_mounted)
    {
        impl->opening_movie_archive_state = OpeningMovieArchiveState::Ready;
    }
    else if (impl->files.Contains(kOpeningMovieArchiveGamePath))
    {
        impl->opening_movie_archive_state = OpeningMovieArchiveState::Unavailable;
    }

    if (!impl->files.Contains("SYSTEM.CNF"))
        return std::unexpected(Error(GameDataErrorCode::MissingRequiredFile,
            "game-data root is missing SYSTEM.CNF"));
    auto system_config = impl->files.Read(
        "SYSTEM.CNF", impl->config.maximum_system_config_bytes);
    if (!system_config)
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "unable to read SYSTEM.CNF"));
    auto validated = ValidateSystemConfig(*system_config);
    if (!validated)
        return std::unexpected(validated.error());

    if (!impl->files.Contains(kExpectedBootExecutable))
        return std::unexpected(Error(GameDataErrorCode::MissingRequiredFile,
            "NTSC-U data root is missing SCUS_972.64"));

    impl->identity = GameDataIdentity{
        .build = RetailBuild::NtscUScus97264,
        .boot_executable = std::string(kExpectedBootExecutable),
    };
    return GameDataService(std::move(impl));
}

GameDataService::GameDataService(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl))
{
}

GameDataService::~GameDataService() = default;
GameDataService::GameDataService(GameDataService&&) noexcept = default;
GameDataService& GameDataService::operator=(GameDataService&&) noexcept = default;

const GameDataIdentity& GameDataService::identity() const noexcept
{
    return impl_->identity;
}

std::expected<std::vector<AvailableLevelInfo>, GameDataError>
GameDataService::ListAvailableLevels() const
{
    if (!impl_)
    {
        return std::unexpected(Error(GameDataErrorCode::ForeignService,
            "game-data service has no mounted source"));
    }

    auto files = impl_->files.ListFiles("GAMEDATA");
    if (!files)
    {
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "unable to enumerate game-data levels"));
    }

    constexpr std::string_view kGameDataPrefix = "GAMEDATA/";
    std::map<std::string, AvailableLevelInfo> levels;
    for (const std::string& path : *files)
    {
        if (!path.starts_with(kGameDataPrefix))
            continue;
        const std::string_view rest = std::string_view(path).substr(kGameDataPrefix.size());
        const std::size_t slash = rest.find('/');
        if (slash == std::string_view::npos)
            continue;
        const std::string_view segment = rest.substr(0U, slash);
        const std::string_view relative = rest.substr(slash + 1U);

        const bool is_pop = relative == "DATA.POP";
        const bool is_data_hog = relative == "DATA.HOG";
        const bool is_tex_hog = relative == "TEX.HOG";
        const bool is_maptex_hog = relative == "MAPTEX.HOG";
        if (!is_pop && !is_data_hog && !is_tex_hog && !is_maptex_hog)
            continue;

        auto normalized_code = NormalizeLevelCode(segment);
        if (!normalized_code)
            continue;

        auto [iterator, inserted] = levels.try_emplace(*normalized_code);
        if (inserted)
        {
            iterator->second.level_code = *normalized_code;
            iterator->second.is_known_retail_level =
                IsRetailLevelCode(iterator->second.level_code);
        }
        if (is_pop)
            iterator->second.has_pop = true;
        else if (is_data_hog)
            iterator->second.has_data_hog = true;
        else if (is_tex_hog)
            iterator->second.has_tex_hog = true;
        else if (is_maptex_hog)
            iterator->second.has_maptex_hog = true;
    }

    std::vector<AvailableLevelInfo> result;
    result.reserve(levels.size());
    for (auto& [code, info] : levels)
    {
        (void)code;
        result.push_back(std::move(info));
    }
    return result;
}

std::expected<std::vector<OpeningMovieMemberInfo>, GameDataError>
GameDataService::ListOpeningMovieMembers() const
{
    if (!impl_)
    {
        return std::unexpected(Error(GameDataErrorCode::ForeignService,
            "game-data service has no mounted source"));
    }
    if (impl_->opening_movie_archive_state == OpeningMovieArchiveState::Missing)
    {
        return std::unexpected(Error(GameDataErrorCode::MissingRequiredFile,
            "opening movie archive is unavailable"));
    }
    if (impl_->opening_movie_archive_state != OpeningMovieArchiveState::Ready)
    {
        return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
            "opening movie archive is unavailable"));
    }

    auto entries = impl_->files.ListFileEntries(kOpeningMovieArchiveMountRoot);
    if (!entries)
    {
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "unable to enumerate opening movie archive"));
    }

    std::string expected_prefix(kOpeningMovieArchiveMountRoot);
    expected_prefix.push_back('/');
    std::vector<OpeningMovieMemberInfo> members;
    members.reserve(entries->size());
    for (const auto& entry : *entries)
    {
        if (!entry.game_path.starts_with(expected_prefix) ||
            entry.game_path.size() <= expected_prefix.size())
        {
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "opening movie archive contains an unexpected entry path"));
        }
        members.push_back(OpeningMovieMemberInfo{
            .member_name = entry.game_path.substr(expected_prefix.size()),
            .byte_size = entry.byte_size,
        });
    }
    std::ranges::sort(members,
        [](const OpeningMovieMemberInfo& left, const OpeningMovieMemberInfo& right) {
            return left.member_name < right.member_name;
        });
    return members;
}

std::expected<asset::OpeningMovieSource, GameDataError>
GameDataService::LoadOpeningMovieSource(const std::string_view member_name) const
{
    asset::DecodeLimits limits;
    limits.maximum_input_bytes = asset::kOpeningMovieMaximumSourceBytes;
    limits.maximum_output_bytes = asset::kOpeningMovieMaximumSourceBytes;
    limits.maximum_nesting_depth = 0U;

    auto resolved = ResolveSourceLocator(source_binding(), asset::SourceLocator{
        .game_path = std::string(kOpeningMovieArchiveGamePath),
        .hog_entries = {std::string(member_name)},
    }, limits);
    if (!resolved)
        return std::unexpected(resolved.error());

    auto source = asset::OpeningMovieSource::Create(
        std::move(resolved->terminal_bytes));
    if (!source)
    {
        return std::unexpected(DecodeFailure("unable to load opening movie source",
            AssetError(asset::DecodeErrorCode::LimitExceeded,
                "opening movie source exceeds the input limit")));
    }
    return std::move(*source);
}

std::expected<FrontEndScreenBundle, GameDataError>
GameDataService::LoadFrontEndScreen(const FrontEndScreenKey key) const
{
    const auto route = RouteFor(key);
    if (!route)
    {
        return std::unexpected(Error(GameDataErrorCode::InvalidConfiguration,
            "unknown front-end screen key"));
    }
    return LoadFrontEndScreenRoute(key, route->scope, route->archive_member,
        route->gui_member, route->visual_member, false, false);
}

std::expected<FrontEndScreenBundle, GameDataError>
GameDataService::LoadRetailUiScreen(const RetailUiScreenKey key) const
{
    const auto route = RouteForUi(key);
    if (!route)
    {
        return std::unexpected(Error(GameDataErrorCode::InvalidConfiguration,
            "unknown retail UI screen key"));
    }
    return LoadFrontEndScreenRoute(FrontEndScreenKey::Title, route->scope,
        route->archive_member, route->gui_member, route->visual_member,
        true, true);
}

std::expected<FrontEndScreenBundle, GameDataError>
GameDataService::LoadFrontEndScreenRoute(const FrontEndScreenKey nominal_key,
    const std::string_view route_scope, const std::string_view route_archive_member,
    const std::string_view route_gui_member, const std::string_view route_visual_member,
    const bool allow_extended_ui_records, const bool retain_all_primary_tdx) const
{
    if (!impl_)
    {
        return std::unexpected(Error(GameDataErrorCode::ForeignService,
            "game-data service has no mounted source"));
    }

    auto created_budget = FrontEndLoadBudget::Create(impl_->config.front_end_decode_limits);
    if (!created_budget)
    {
        return std::unexpected(DecodeFailure(
            "unable to create front-end operation", created_budget.error()));
    }
    FrontEndLoadBudget budget = std::move(*created_budget);

    const auto read_direct = [this, &budget](const std::string_view game_path,
                                 const std::uint64_t family_maximum_bytes)
        -> std::expected<std::vector<std::byte>, GameDataError> {
        auto limits = budget.ChildLimits(0U);
        if (!limits)
        {
            return std::unexpected(DecodeFailure(
                "unable to read canonical front-end data", limits.error()));
        }
        if (!impl_->files.Contains(game_path))
        {
            return std::unexpected(Error(GameDataErrorCode::MissingRequiredFile,
                "canonical front-end data is unavailable"));
        }
        auto file_size = impl_->files.FileSize(game_path);
        if (!file_size)
        {
            return std::unexpected(Error(GameDataErrorCode::ReadFailed,
                "unable to read canonical front-end data"));
        }
        const std::uint64_t maximum_bytes = std::min({family_maximum_bytes,
            impl_->config.maximum_data_hog_bytes, limits->maximum_input_bytes});
        if (*file_size > maximum_bytes)
        {
            return std::unexpected(DecodeFailure("unable to read canonical front-end data",
                AssetError(asset::DecodeErrorCode::LimitExceeded,
                    "canonical front-end file exceeds the operation input limit")));
        }

        auto resolved = ResolveSourceLocator(source_binding(), asset::SourceLocator{
            .game_path = std::string(game_path),
        }, *limits);
        if (!resolved)
            return std::unexpected(resolved.error());
        return std::move(resolved->terminal_bytes);
    };

    struct RetainedFrontEndTextureMetadata final
    {
        asset::IndexedImageEncoding sampling_encoding;
        FrontEndTextureAlphaMode alpha_mode;
    };
    const auto retained_texture_metadata = [](const retail::DecodedFrontEndTdx& decoded)
        -> asset::DecodeResult<RetainedFrontEndTextureMetadata> {
        asset::IndexedImageEncoding sampling_encoding;
        switch (decoded.upload_plan.sampling_format)
        {
        case retail::TdxGsPixelStorageFormat::Psmt4:
            sampling_encoding = asset::IndexedImageEncoding::Indexed4;
            break;
        case retail::TdxGsPixelStorageFormat::Psmt8:
            sampling_encoding = asset::IndexedImageEncoding::Indexed8;
            break;
        case retail::TdxGsPixelStorageFormat::Psmct32:
        default:
            return std::unexpected(AssetError(asset::DecodeErrorCode::UnsupportedVariant,
                "front-end texture has no supported indexed sampling format"));
        }
        if (decoded.image.source_encoding != sampling_encoding)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::Malformed,
                "front-end texture sampling metadata is inconsistent"));
        }
        return RetainedFrontEndTextureMetadata{
            .sampling_encoding = sampling_encoding,
            .alpha_mode = decoded.upload_plan.texture_alpha_enabled
                ? FrontEndTextureAlphaMode::UsesPaletteAlpha
                : FrontEndTextureAlphaMode::IgnoresTextureAlpha,
        };
    };

    auto front_end_bytes = read_direct(
        kFrontEndArchiveGamePath, kFrontEndMaximumAggregateInputBytes);
    if (!front_end_bytes)
        return std::unexpected(front_end_bytes.error());
    auto archive_limits = budget.ChildLimits(0U);
    if (!archive_limits)
    {
        return std::unexpected(DecodeFailure(
            "unable to load front-end archive", archive_limits.error()));
    }
    auto front_end_input = CommitFrontEndArchiveInput(
        *front_end_bytes, budget, "front-end archive");
    if (!front_end_input)
    {
        return std::unexpected(DecodeFailure(
            "unable to load front-end archive", front_end_input.error()));
    }
    auto front_end_archive = archive::HogArchive::FromBytes(std::move(*front_end_bytes));
    if (!front_end_archive)
    {
        return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
            "canonical front-end archive is malformed"));
    }
    auto front_end_directory = BuildFrontEndArchiveDirectory(
        *front_end_archive, *archive_limits, budget, "front-end archive directory");
    if (!front_end_directory)
    {
        return std::unexpected(DecodeFailure(
            "unable to index front-end archive", front_end_directory.error()));
    }

    auto screen_entry = FindArchiveEntry(
        *front_end_directory, route_archive_member, *archive_limits);
    if (!screen_entry)
    {
        return std::unexpected(DecodeFailure(
            "unable to resolve front-end screen archive", screen_entry.error()));
    }
    const auto screen_bytes = front_end_archive->payload(**screen_entry);
    auto screen_size = ValidateNestedArchiveSize(screen_bytes,
        impl_->config.maximum_nested_hog_bytes, "front-end screen archive");
    if (!screen_size)
    {
        return std::unexpected(DecodeFailure(
            "unable to load front-end screen archive", screen_size.error()));
    }
    auto screen_limits = budget.ChildLimits(1U);
    if (!screen_limits)
    {
        return std::unexpected(DecodeFailure(
            "unable to load front-end screen archive", screen_limits.error()));
    }
    auto screen_copy = budget.CommitRetained(
        0U, 0U, 0U, screen_bytes.size(), "front-end screen archive copy");
    if (!screen_copy)
    {
        return std::unexpected(DecodeFailure(
            "unable to load front-end screen archive", screen_copy.error()));
    }
    auto screen_input = CommitFrontEndArchiveInput(
        screen_bytes, budget, "front-end screen archive");
    if (!screen_input)
    {
        return std::unexpected(DecodeFailure(
            "unable to load front-end screen archive", screen_input.error()));
    }
    auto screen_archive = archive::HogArchive::FromSpan(
        screen_bytes, impl_->config.maximum_nested_hog_bytes);
    if (!screen_archive)
    {
        return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
            "canonical front-end screen archive is malformed"));
    }
    auto screen_directory = BuildFrontEndArchiveDirectory(
        *screen_archive, *screen_limits, budget, "front-end screen archive directory");
    if (!screen_directory)
    {
        return std::unexpected(DecodeFailure(
            "unable to index front-end screen archive", screen_directory.error()));
    }
    screen_limits = budget.ChildLimits(1U);
    if (!screen_limits)
    {
        return std::unexpected(DecodeFailure(
            "unable to decode canonical front-end GUI", screen_limits.error()));
    }

    auto gui_entry = FindArchiveEntry(*screen_directory, route_gui_member, *screen_limits);
    auto visual_entry = FindArchiveEntry(
        *screen_directory, route_visual_member, *screen_limits);
    if (!gui_entry || !visual_entry)
    {
        const asset::DecodeError error = !gui_entry ? gui_entry.error() : visual_entry.error();
        return std::unexpected(DecodeFailure(
            "front-end screen document is unavailable", error));
    }

    const auto gui_bytes = screen_archive->payload(**gui_entry);
    auto gui = retail::DecodeGuiFrontendMeasured(
        gui_bytes, *screen_limits, allow_extended_ui_records);
    if (!gui)
    {
        return std::unexpected(DecodeFailure(
            "unable to decode canonical front-end GUI", gui.error()));
    }
    auto gui_commit = budget.Commit(gui_bytes.size(), gui->decoded_items,
        gui->logical_output_bytes, gui->peak_scratch_bytes, "front-end GUI");
    if (!gui_commit)
    {
        return std::unexpected(DecodeFailure(
            "unable to decode canonical front-end GUI", gui_commit.error()));
    }

    screen_limits = budget.ChildLimits(1U);
    if (!screen_limits)
    {
        return std::unexpected(DecodeFailure(
            "unable to decode canonical front-end visual document", screen_limits.error()));
    }
    const auto visual_bytes = screen_archive->payload(**visual_entry);
    auto visual = retail::DecodeIeFrontendMeasured(
        visual_bytes, *screen_limits, allow_extended_ui_records);
    if (!visual)
    {
        return std::unexpected(DecodeFailure(
            "unable to decode canonical front-end visual document", visual.error()));
    }
    auto visual_commit = budget.Commit(visual_bytes.size(), visual->decoded_items,
        visual->logical_output_bytes, visual->peak_scratch_bytes,
        "front-end visual document");
    if (!visual_commit)
    {
        return std::unexpected(DecodeFailure(
            "unable to decode canonical front-end visual document", visual_commit.error()));
    }

    FrontEndDependencySet texture_references;
    FrontEndDependencySet font_references;
    FrontEndScopedResourceSet scoped_resources;
    auto reference_limits = budget.ChildLimits(1U);
    if (!reference_limits)
    {
        return std::unexpected(DecodeFailure(
            "unable to collect front-end dependencies", reference_limits.error()));
    }
    auto primary_scope = NormalizeFrontEndScope(route_scope, *reference_limits);
    if (!primary_scope)
    {
        return std::unexpected(DecodeFailure(
            "unable to collect front-end visual scopes", primary_scope.error()));
    }
    scoped_resources.try_emplace(*primary_scope);
    auto textures_collected = CollectFrontEndTextureReferences(
        visual->document.root, texture_references, *reference_limits);
    auto fonts_collected = CollectFrontEndFontReferences(
        gui->document.root, font_references, *reference_limits);
    if (allow_extended_ui_records && font_references.empty())
        font_references.emplace(kDefaultFrontEndFontMember);
    auto scopes_collected = CollectFrontEndScopedResources(
        gui->document.root, *primary_scope, true, scoped_resources, *reference_limits);
    if (retain_all_primary_tdx)
    {
        std::vector<std::string> sorted_primary_tdx;
        for (const auto& [member_name, entry_ptr] : *screen_directory)
        {
            (void)entry_ptr;
            if (std::string_view(member_name).ends_with(".TDX"))
                sorted_primary_tdx.push_back(member_name);
        }
        std::ranges::sort(sorted_primary_tdx);
        for (auto& tdx_name : sorted_primary_tdx)
            texture_references.insert(std::move(tdx_name));
    }
    if (!textures_collected || !fonts_collected || !scopes_collected)
    {
        const asset::DecodeError error = !textures_collected
            ? textures_collected.error()
            : !fonts_collected ? fonts_collected.error() : scopes_collected.error();
        return std::unexpected(DecodeFailure(
            "unable to collect front-end dependencies", error));
    }
    const auto primary_resources = scoped_resources.find(*primary_scope);
    if (primary_resources == scoped_resources.end())
    {
        return std::unexpected(DecodeFailure("unable to collect front-end visual scopes",
            AssetError(asset::DecodeErrorCode::InvalidReference,
                "front-end primary visual scope is unavailable")));
    }
    auto primary_resources_collected = CollectScopedFrontEndTextureReferences(
        visual->document, primary_resources->second, texture_references, *reference_limits);
    if (!primary_resources_collected)
    {
        return std::unexpected(DecodeFailure(
            "front-end primary visual resource is unavailable",
            primary_resources_collected.error()));
    }
    auto texture_set_commit = CommitFrontEndDependencySet(
        texture_references, budget, "front-end texture references");
    auto font_set_commit = CommitFrontEndDependencySet(
        font_references, budget, "front-end font references");
    auto scope_set_commit = CommitFrontEndScopedResourceSet(scoped_resources, budget);
    if (!texture_set_commit || !font_set_commit || !scope_set_commit)
    {
        const asset::DecodeError error = !texture_set_commit
            ? texture_set_commit.error()
            : !font_set_commit ? font_set_commit.error() : scope_set_commit.error();
        return std::unexpected(DecodeFailure(
            "unable to collect front-end dependencies", error));
    }

    FrontEndScreenBundle::TextureMap screen_textures;
    for (const auto& reference : texture_references)
    {
        auto entry = FindFrontEndDependency(*screen_directory, reference);
        if (!entry)
        {
            return std::unexpected(DecodeFailure(
                "front-end texture is unavailable", entry.error()));
        }
        auto texture_limits = budget.ChildLimits(1U);
        if (!texture_limits)
        {
            return std::unexpected(DecodeFailure(
                "unable to decode front-end texture", texture_limits.error()));
        }
        const auto bytes = screen_archive->payload(**entry);
        auto decoded = retail::DecodeTdxFrontEnd(bytes, *texture_limits);
        if (!decoded && allow_extended_ui_records &&
            decoded.error().code == asset::DecodeErrorCode::UnsupportedVariant)
        {
            decoded = retail::DecodeTdxScopedFrontEnd(bytes, *texture_limits);
        }
        if (!decoded)
        {
            if (allow_extended_ui_records &&
                decoded.error().code == asset::DecodeErrorCode::UnsupportedVariant)
            {
                auto ext = DecodeExtendedFrontEndTdxViaStorage(bytes, *texture_limits);
                if (!ext)
                {
                    return std::unexpected(DecodeFailure(
                        "unable to decode front-end texture", ext.error()));
                }
                std::uint64_t combined_output = ext->logical_output_bytes;
                if (ext->image.has_value())
                {
                    auto entry_output = FrontEndMapEntryOutputBytes<
                        FrontEndScreenBundle::TextureMap>(reference);
                    if (!entry_output)
                    {
                        return std::unexpected(DecodeFailure(
                            "unable to retain front-end texture", entry_output.error()));
                    }
                    if (!Add(ext->logical_output_bytes, *entry_output, combined_output))
                    {
                        return std::unexpected(DecodeFailure("unable to retain front-end texture",
                            AssetError(asset::DecodeErrorCode::Overflow,
                                "front-end texture output size overflows")));
                    }
                }
                auto texture_commit = budget.Commit(bytes.size(), ext->decoded_items,
                    combined_output, ext->peak_scratch_bytes, "front-end texture");
                if (!texture_commit)
                {
                    return std::unexpected(DecodeFailure(
                        "unable to retain front-end texture", texture_commit.error()));
                }
                if (ext->image.has_value())
                {
                    screen_textures.emplace(reference,
                        FrontEndTextureBinding(std::move(*ext->image),
                            asset::IndexedImageEncoding::Indexed8, ext->alpha_mode));
                }
                continue;
            }
            return std::unexpected(DecodeFailure(
                "unable to decode front-end texture", decoded.error()));
        }
        auto retained_metadata = retained_texture_metadata(*decoded);
        if (!retained_metadata)
        {
            return std::unexpected(DecodeFailure(
                "unable to retain front-end texture", retained_metadata.error()));
        }
        auto entry_output = FrontEndMapEntryOutputBytes<
            FrontEndScreenBundle::TextureMap>(reference);
        if (!entry_output)
        {
            return std::unexpected(DecodeFailure(
                "unable to retain front-end texture", entry_output.error()));
        }
        std::uint64_t combined_output = 0;
        if (!Add(decoded->logical_output_bytes, *entry_output, combined_output))
        {
            return std::unexpected(DecodeFailure("unable to retain front-end texture",
                AssetError(asset::DecodeErrorCode::Overflow,
                    "front-end texture output size overflows")));
        }
        auto texture_commit = budget.Commit(bytes.size(), decoded->decoded_items,
            combined_output, decoded->peak_scratch_bytes, "front-end texture");
        if (!texture_commit)
        {
            return std::unexpected(DecodeFailure(
                "unable to retain front-end texture", texture_commit.error()));
        }
        screen_textures.emplace(reference,
            FrontEndTextureBinding(std::move(decoded->image),
                retained_metadata->sampling_encoding, retained_metadata->alpha_mode));
    }

    FrontEndScreenBundle::VisualScopeMap visual_scopes;
    auto primary_scope_output = FrontEndVisualScopeOutputBytes(
        *primary_scope, primary_resources->second);
    if (!primary_scope_output)
    {
        return std::unexpected(DecodeFailure(
            "unable to retain front-end primary visual scope",
            primary_scope_output.error()));
    }
    auto primary_scope_commit = budget.Commit(0U, 0U, *primary_scope_output, 0U,
        "front-end primary visual scope");
    if (!primary_scope_commit)
    {
        return std::unexpected(DecodeFailure(
            "unable to retain front-end primary visual scope",
            primary_scope_commit.error()));
    }
    visual_scopes.emplace(*primary_scope,
        FrontEndVisualScope(std::move(visual->document),
            std::move(primary_resources->second), std::move(screen_textures)));

    for (auto& [scope, resources] : scoped_resources)
    {
        if (scope == *primary_scope)
            continue;

        [[maybe_unused]] auto scope_scratch_checkpoint =
            budget.MakeRetainedScratchCheckpoint();
        auto scope_limits = budget.ChildLimits(1U);
        if (!scope_limits)
        {
            return std::unexpected(DecodeFailure(
                "unable to load front-end visual scope", scope_limits.error()));
        }
        auto scope_archive_name = NormalizeFrontEndDependency(
            scope, ".HOG", true, *scope_limits);
        auto scope_visual_name = NormalizeFrontEndDependency(
            scope, ".IE", true, *scope_limits);
        if (!scope_archive_name || !scope_visual_name)
        {
            const asset::DecodeError error = !scope_archive_name
                ? scope_archive_name.error()
                : scope_visual_name.error();
            return std::unexpected(DecodeFailure(
                "front-end visual scope route is invalid", error));
        }
        auto scope_archive_entry = FindFrontEndDependency(
            *front_end_directory, *scope_archive_name);
        if (!scope_archive_entry)
        {
            return std::unexpected(DecodeFailure(
                "front-end visual scope archive is unavailable",
                scope_archive_entry.error()));
        }
        const auto scope_archive_bytes = front_end_archive->payload(**scope_archive_entry);
        auto scope_archive_size = ValidateNestedArchiveSize(scope_archive_bytes,
            impl_->config.maximum_nested_hog_bytes, "front-end visual scope archive");
        if (!scope_archive_size)
        {
            return std::unexpected(DecodeFailure(
                "unable to load front-end visual scope archive",
                scope_archive_size.error()));
        }
        auto scope_copy = budget.CommitRetained(
            0U, 0U, 0U, scope_archive_bytes.size(), "front-end visual scope archive copy");
        if (!scope_copy)
        {
            return std::unexpected(DecodeFailure(
                "unable to load front-end visual scope archive", scope_copy.error()));
        }
        auto scope_input = CommitFrontEndArchiveInput(
            scope_archive_bytes, budget, "front-end visual scope archive");
        if (!scope_input)
        {
            return std::unexpected(DecodeFailure(
                "unable to load front-end visual scope archive", scope_input.error()));
        }
        auto scope_archive = archive::HogArchive::FromSpan(
            scope_archive_bytes, impl_->config.maximum_nested_hog_bytes);
        if (!scope_archive)
        {
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "canonical front-end visual scope archive is malformed"));
        }
        auto scope_directory = BuildFrontEndArchiveDirectory(*scope_archive,
            *scope_limits, budget, "front-end visual scope archive directory");
        if (!scope_directory)
        {
            return std::unexpected(DecodeFailure(
                "unable to index front-end visual scope archive",
                scope_directory.error()));
        }
        auto scope_visual_entry = FindFrontEndDependency(
            *scope_directory, *scope_visual_name);
        if (!scope_visual_entry)
        {
            return std::unexpected(DecodeFailure(
                "front-end scoped visual document is unavailable",
                scope_visual_entry.error()));
        }

        scope_limits = budget.ChildLimits(1U);
        if (!scope_limits)
        {
            return std::unexpected(DecodeFailure(
                "unable to decode front-end scoped visual document",
                scope_limits.error()));
        }
        const auto scope_visual_bytes = scope_archive->payload(**scope_visual_entry);
        auto scope_visual = retail::DecodeIeFrontendMeasured(
            scope_visual_bytes, *scope_limits, allow_extended_ui_records);
        if (!scope_visual)
        {
            return std::unexpected(DecodeFailure(
                "unable to decode canonical front-end scoped visual document",
                scope_visual.error()));
        }
        auto scope_visual_commit = budget.Commit(scope_visual_bytes.size(),
            scope_visual->decoded_items, scope_visual->logical_output_bytes,
            scope_visual->peak_scratch_bytes, "front-end scoped visual document");
        if (!scope_visual_commit)
        {
            return std::unexpected(DecodeFailure(
                "unable to decode canonical front-end scoped visual document",
                scope_visual_commit.error()));
        }

        FrontEndDependencySet scoped_texture_references;
        auto scoped_textures_collected = CollectScopedFrontEndTextureReferences(
            scope_visual->document, resources, scoped_texture_references, *scope_limits);
        if (!scoped_textures_collected)
        {
            return std::unexpected(DecodeFailure(
                "front-end scoped visual resource is unavailable",
                scoped_textures_collected.error()));
        }
        auto scoped_texture_set_commit = CommitFrontEndDependencySet(
            scoped_texture_references, budget, "front-end scoped texture references");
        if (!scoped_texture_set_commit)
        {
            return std::unexpected(DecodeFailure(
                "unable to collect front-end scoped textures",
                scoped_texture_set_commit.error()));
        }

        FrontEndVisualScope::TextureMap scoped_textures;
        for (const auto& reference : scoped_texture_references)
        {
            auto entry = FindFrontEndDependency(*scope_directory, reference);
            if (!entry)
            {
                return std::unexpected(DecodeFailure(
                    "front-end scoped texture is unavailable", entry.error()));
            }
            auto texture_limits = budget.ChildLimits(1U);
            if (!texture_limits)
            {
                return std::unexpected(DecodeFailure(
                    "unable to decode front-end scoped texture",
                    texture_limits.error()));
            }
            const auto bytes = scope_archive->payload(**entry);
            auto decoded = retail::DecodeTdxScopedFrontEnd(bytes, *texture_limits);
            if (!decoded)
            {
                if (allow_extended_ui_records &&
                    decoded.error().code == asset::DecodeErrorCode::UnsupportedVariant)
                {
                    auto ext = DecodeExtendedFrontEndTdxViaStorage(bytes, *texture_limits);
                    if (!ext)
                    {
                        return std::unexpected(DecodeFailure(
                            "unable to decode front-end scoped texture", ext.error()));
                    }
                    std::uint64_t combined_output = ext->logical_output_bytes;
                    if (ext->image.has_value())
                    {
                        auto entry_output = FrontEndMapEntryOutputBytes<
                            FrontEndVisualScope::TextureMap>(reference);
                        if (!entry_output)
                        {
                            return std::unexpected(DecodeFailure(
                                "unable to retain front-end scoped texture",
                                entry_output.error()));
                        }
                        if (!Add(ext->logical_output_bytes, *entry_output, combined_output))
                        {
                            return std::unexpected(DecodeFailure(
                                "unable to retain front-end scoped texture",
                                AssetError(asset::DecodeErrorCode::Overflow,
                                    "front-end scoped texture output size overflows")));
                        }
                    }
                    auto texture_commit = budget.Commit(bytes.size(), ext->decoded_items,
                        combined_output, ext->peak_scratch_bytes,
                        "front-end scoped texture");
                    if (!texture_commit)
                    {
                        return std::unexpected(DecodeFailure(
                            "unable to retain front-end scoped texture",
                            texture_commit.error()));
                    }
                    if (ext->image.has_value())
                    {
                        scoped_textures.emplace(reference,
                            FrontEndTextureBinding(std::move(*ext->image),
                                asset::IndexedImageEncoding::Indexed8, ext->alpha_mode));
                    }
                    continue;
                }
                return std::unexpected(DecodeFailure(
                    "unable to decode front-end scoped texture", decoded.error()));
            }
            auto retained_metadata = retained_texture_metadata(*decoded);
            if (!retained_metadata)
            {
                return std::unexpected(DecodeFailure(
                    "unable to retain front-end scoped texture",
                    retained_metadata.error()));
            }
            auto entry_output = FrontEndMapEntryOutputBytes<
                FrontEndVisualScope::TextureMap>(reference);
            if (!entry_output)
            {
                return std::unexpected(DecodeFailure(
                    "unable to retain front-end scoped texture",
                    entry_output.error()));
            }
            std::uint64_t combined_output = 0U;
            if (!Add(decoded->logical_output_bytes, *entry_output, combined_output))
            {
                return std::unexpected(DecodeFailure(
                    "unable to retain front-end scoped texture",
                    AssetError(asset::DecodeErrorCode::Overflow,
                        "front-end scoped texture output size overflows")));
            }
            auto texture_commit = budget.Commit(bytes.size(), decoded->decoded_items,
                combined_output, decoded->peak_scratch_bytes,
                "front-end scoped texture");
            if (!texture_commit)
            {
                return std::unexpected(DecodeFailure(
                    "unable to retain front-end scoped texture",
                    texture_commit.error()));
            }
            scoped_textures.emplace(reference,
                FrontEndTextureBinding(std::move(decoded->image),
                    retained_metadata->sampling_encoding,
                    retained_metadata->alpha_mode));
        }

        auto scope_output = FrontEndVisualScopeOutputBytes(scope, resources);
        if (!scope_output)
        {
            return std::unexpected(DecodeFailure(
                "unable to retain front-end visual scope", scope_output.error()));
        }
        auto scope_commit = budget.Commit(
            0U, 0U, *scope_output, 0U, "front-end visual scope");
        if (!scope_commit)
        {
            return std::unexpected(DecodeFailure(
                "unable to retain front-end visual scope", scope_commit.error()));
        }
        visual_scopes.emplace(scope,
            FrontEndVisualScope(std::move(scope_visual->document),
                std::move(resources), std::move(scoped_textures)));
    }

    FrontEndScreenBundle::FontMap fonts;
    FrontEndScreenBundle::TextureMap font_atlases;
    if (!font_references.empty())
    {
        [[maybe_unused]] auto font_scratch_checkpoint =
            budget.MakeRetainedScratchCheckpoint();
        FrontEndDependencySet atlas_references;
        auto font_archive_bytes = read_direct(
            kFontArchiveGamePath, kFrontEndMaximumAggregateInputBytes);
        if (!font_archive_bytes)
            return std::unexpected(font_archive_bytes.error());
        auto font_limits = budget.ChildLimits(0U);
        if (!font_limits)
        {
            return std::unexpected(DecodeFailure(
                "unable to load front-end font archive", font_limits.error()));
        }
        auto font_archive_input = CommitFrontEndArchiveInput(
            *font_archive_bytes, budget, "front-end font archive");
        if (!font_archive_input)
        {
            return std::unexpected(DecodeFailure(
                "unable to load front-end font archive", font_archive_input.error()));
        }
        auto font_archive = archive::HogArchive::FromBytes(std::move(*font_archive_bytes));
        if (!font_archive)
        {
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "canonical front-end font archive is malformed"));
        }
        auto font_directory = BuildFrontEndArchiveDirectory(
            *font_archive, *font_limits, budget, "front-end font archive directory");
        if (!font_directory)
        {
            return std::unexpected(DecodeFailure(
                "unable to index front-end font archive", font_directory.error()));
        }

        for (const auto& reference : font_references)
        {
            auto entry = FindFrontEndDependency(*font_directory, reference);
            if (!entry)
            {
                return std::unexpected(DecodeFailure(
                    "front-end font is unavailable", entry.error()));
            }
            auto decoder_limits = budget.ChildLimits(0U);
            if (!decoder_limits)
            {
                return std::unexpected(DecodeFailure(
                    "unable to decode front-end font", decoder_limits.error()));
            }
            const auto bytes = font_archive->payload(**entry);
            auto decoded = retail::DecodeFntV3(bytes, *decoder_limits);
            if (!decoded)
            {
                return std::unexpected(DecodeFailure(
                    "unable to decode front-end font", decoded.error()));
            }
            auto atlas_name = NormalizeFrontEndDependency(
                decoded->atlas_reference, ".TDX", false, *decoder_limits);
            if (!atlas_name)
            {
                return std::unexpected(DecodeFailure(
                    "front-end font atlas reference is invalid", atlas_name.error()));
            }
            atlas_references.insert(std::move(*atlas_name));

            auto font_output = FntLogicalOutputBytes(*decoded);
            auto entry_output = FrontEndMapEntryOutputBytes<
                FrontEndScreenBundle::FontMap>(reference);
            if (!font_output || !entry_output)
            {
                const asset::DecodeError error = !font_output
                    ? font_output.error()
                    : entry_output.error();
                return std::unexpected(DecodeFailure(
                    "unable to retain front-end font", error));
            }
            std::uint64_t combined_output = 0;
            if (!Add(*font_output, *entry_output, combined_output))
            {
                return std::unexpected(DecodeFailure("unable to retain front-end font",
                    AssetError(asset::DecodeErrorCode::Overflow,
                        "front-end font output size overflows")));
            }
            auto font_commit = budget.Commit(bytes.size(),
                1U + decoded->glyphs.size(), combined_output, 0U, "front-end font");
            if (!font_commit)
            {
                return std::unexpected(DecodeFailure(
                    "unable to retain front-end font", font_commit.error()));
            }
            fonts.emplace(reference, std::move(*decoded));
        }

        auto atlas_set_commit = CommitFrontEndDependencySet(
            atlas_references, budget, "front-end font atlas references");
        if (!atlas_set_commit)
        {
            return std::unexpected(DecodeFailure(
                "unable to collect front-end font atlases", atlas_set_commit.error()));
        }
        for (const auto& reference : atlas_references)
        {
            auto entry = FindFrontEndDependency(*font_directory, reference);
            if (!entry)
            {
                return std::unexpected(DecodeFailure(
                    "front-end font atlas is unavailable", entry.error()));
            }
            auto decoder_limits = budget.ChildLimits(0U);
            if (!decoder_limits)
            {
                return std::unexpected(DecodeFailure(
                    "unable to decode front-end font atlas", decoder_limits.error()));
            }
            const auto bytes = font_archive->payload(**entry);
            auto decoded = retail::DecodeTdxFrontEnd(bytes, *decoder_limits);
            if (!decoded)
            {
                return std::unexpected(DecodeFailure(
                    "unable to decode front-end font atlas", decoded.error()));
            }
            auto retained_metadata = retained_texture_metadata(*decoded);
            if (!retained_metadata)
            {
                return std::unexpected(DecodeFailure(
                    "unable to retain front-end font atlas",
                    retained_metadata.error()));
            }
            auto entry_output = FrontEndMapEntryOutputBytes<
                FrontEndScreenBundle::TextureMap>(reference);
            if (!entry_output)
            {
                return std::unexpected(DecodeFailure(
                    "unable to retain front-end font atlas", entry_output.error()));
            }
            std::uint64_t combined_output = 0;
            if (!Add(decoded->logical_output_bytes, *entry_output, combined_output))
            {
                return std::unexpected(DecodeFailure(
                    "unable to retain front-end font atlas",
                    AssetError(asset::DecodeErrorCode::Overflow,
                        "front-end font-atlas output size overflows")));
            }
            auto atlas_commit = budget.Commit(bytes.size(), decoded->decoded_items,
                combined_output, decoded->peak_scratch_bytes, "front-end font atlas");
            if (!atlas_commit)
            {
                return std::unexpected(DecodeFailure(
                    "unable to retain front-end font atlas", atlas_commit.error()));
            }
            font_atlases.emplace(reference,
                FrontEndTextureBinding(std::move(decoded->image),
                    retained_metadata->sampling_encoding,
                    retained_metadata->alpha_mode));
        }
    }

    auto string_bytes = read_direct(
        kStringTableGamePath, retail::kRetailStringTableMaximumInputBytes);
    if (!string_bytes)
        return std::unexpected(string_bytes.error());
    auto string_limits = budget.ChildLimits(0U);
    if (!string_limits)
    {
        return std::unexpected(DecodeFailure(
            "unable to decode front-end string table", string_limits.error()));
    }
    auto strings = retail::ParseRetailStringTable(*string_bytes, *string_limits);
    if (!strings)
    {
        return std::unexpected(DecodeFailure(
            "unable to decode front-end string table", strings.error()));
    }
    auto text_references = ValidateFrontEndTextReferences(gui->document.root, *strings);
    if (!text_references)
    {
        return std::unexpected(DecodeFailure(
            "front-end localized text is unavailable", text_references.error()));
    }
    auto string_output = StringTableLogicalOutputBytes(*strings);
    std::uint64_t string_scratch = 0;
    if (!Multiply(strings->entries.size(), 5U * sizeof(std::uint64_t), string_scratch))
    {
        return std::unexpected(DecodeFailure("unable to retain front-end string table",
            AssetError(asset::DecodeErrorCode::Overflow,
                "front-end string-table scratch size overflows")));
    }
    if (!string_output)
    {
        return std::unexpected(DecodeFailure(
            "unable to retain front-end string table", string_output.error()));
    }
    auto string_commit = budget.Commit(string_bytes->size(),
        1U + strings->entries.size(), *string_output, string_scratch,
        "front-end string table");
    if (!string_commit)
    {
        return std::unexpected(DecodeFailure(
            "unable to retain front-end string table", string_commit.error()));
    }

    RetailFrontEndPresentationCapability capability{
        RetailFrontEndPresentationCapability::ConstructionKey{}};
    return FrontEndScreenBundle(nominal_key, std::move(gui->document),
        std::move(*primary_scope), std::move(visual_scopes), std::move(fonts),
        std::move(font_atlases), std::move(*strings), std::move(capability));
}

std::expected<RetailArcadeHudBundle, GameDataError>
GameDataService::LoadRetailArcadeHudBundle() const
{
    if (!impl_)
    {
        return std::unexpected(Error(GameDataErrorCode::ForeignService,
            "game-data service has no mounted source"));
    }

    auto created_budget = FrontEndLoadBudget::Create(impl_->config.front_end_decode_limits);
    if (!created_budget)
    {
        return std::unexpected(DecodeFailure(
            "unable to create arcade HUD operation", created_budget.error()));
    }
    FrontEndLoadBudget budget = std::move(*created_budget);

    auto limits = budget.ChildLimits(0U);
    if (!limits)
    {
        return std::unexpected(DecodeFailure(
            "unable to read canonical arcade HUD data", limits.error()));
    }
    if (!impl_->files.Contains(kArcadeHudArchiveGamePath))
    {
        return std::unexpected(Error(GameDataErrorCode::MissingRequiredFile,
            "canonical arcade HUD archive is unavailable"));
    }
    auto file_size = impl_->files.FileSize(kArcadeHudArchiveGamePath);
    if (!file_size)
    {
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "unable to read canonical arcade HUD archive"));
    }
    const std::uint64_t maximum_bytes = std::min({
        kFrontEndMaximumAggregateInputBytes,
        impl_->config.maximum_data_hog_bytes,
        limits->maximum_input_bytes,
    });
    if (*file_size > maximum_bytes)
    {
        return std::unexpected(DecodeFailure("unable to read canonical arcade HUD archive",
            AssetError(asset::DecodeErrorCode::LimitExceeded,
                "canonical arcade HUD archive exceeds the operation input limit")));
    }

    auto resolved = ResolveSourceLocator(source_binding(), asset::SourceLocator{
        .game_path = std::string(kArcadeHudArchiveGamePath),
    }, *limits);
    if (!resolved)
        return std::unexpected(resolved.error());

    auto archive_input = CommitFrontEndArchiveInput(
        resolved->terminal_bytes, budget, "arcade HUD archive");
    if (!archive_input)
    {
        return std::unexpected(DecodeFailure(
            "unable to load arcade HUD archive", archive_input.error()));
    }
    auto hud_archive = archive::HogArchive::FromBytes(std::move(resolved->terminal_bytes));
    if (!hud_archive)
    {
        return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
            "canonical arcade HUD archive is malformed"));
    }
    auto hud_limits = budget.ChildLimits(0U);
    if (!hud_limits)
    {
        return std::unexpected(DecodeFailure(
            "unable to index arcade HUD archive", hud_limits.error()));
    }
    auto hud_entries = BuildSortedHogEntries(hud_archive->entries(), *hud_limits);
    if (!hud_entries)
    {
        return std::unexpected(DecodeFailure(
            "unable to index arcade HUD archive", hud_entries.error()));
    }

    const archive::HogEntry* gui_entry = nullptr;
    const archive::HogEntry* visual_entry = nullptr;
    for (const auto& [name, entry] : *hud_entries)
    {
        if (name == "IARCADEN.GUI")
            gui_entry = entry;
        else if (name == "IARCADEN.IE")
            visual_entry = entry;
    }
    if (gui_entry == nullptr || visual_entry == nullptr)
    {
        return std::unexpected(DecodeFailure("arcade HUD document is unavailable",
            AssetError(asset::DecodeErrorCode::InvalidReference,
                "arcade HUD archive is missing GUI or IE document")));
    }

    hud_limits = budget.ChildLimits(0U);
    if (!hud_limits)
    {
        return std::unexpected(DecodeFailure(
            "unable to decode canonical arcade HUD GUI", hud_limits.error()));
    }
    const auto gui_bytes = hud_archive->payload(*gui_entry);
    auto gui = retail::DecodeGuiFrontendMeasured(gui_bytes, *hud_limits, true);
    if (!gui)
    {
        return std::unexpected(DecodeFailure(
            "unable to decode canonical arcade HUD GUI", gui.error()));
    }
    auto gui_commit = budget.Commit(gui_bytes.size(), gui->decoded_items,
        gui->logical_output_bytes, gui->peak_scratch_bytes, "arcade HUD GUI");
    if (!gui_commit)
    {
        return std::unexpected(DecodeFailure(
            "unable to decode canonical arcade HUD GUI", gui_commit.error()));
    }

    hud_limits = budget.ChildLimits(0U);
    if (!hud_limits)
    {
        return std::unexpected(DecodeFailure(
            "unable to decode canonical arcade HUD IE", hud_limits.error()));
    }
    const auto visual_bytes = hud_archive->payload(*visual_entry);
    auto visual = retail::DecodeIeFrontendMeasured(visual_bytes, *hud_limits, true);
    if (!visual)
    {
        return std::unexpected(DecodeFailure(
            "unable to decode canonical arcade HUD IE", visual.error()));
    }
    auto visual_commit = budget.Commit(visual_bytes.size(), visual->decoded_items,
        visual->logical_output_bytes, visual->peak_scratch_bytes, "arcade HUD IE");
    if (!visual_commit)
    {
        return std::unexpected(DecodeFailure(
            "unable to decode canonical arcade HUD IE", visual_commit.error()));
    }

    RetailArcadeHudBundle result{
        .widgets = std::move(gui->document),
        .visuals = std::move(visual->document),
        .textures = {},
    };
    for (const auto& [name, entry] : *hud_entries)
    {
        if (!std::string_view(name).ends_with(".TDX"))
            continue;
        auto tex_limits = budget.ChildLimits(0U);
        if (!tex_limits)
        {
            return std::unexpected(DecodeFailure(
                "unable to decode arcade HUD texture", tex_limits.error()));
        }
        const auto bytes = hud_archive->payload(*entry);
        auto decoded = retail::DecodeTdxFrontEnd(bytes, *tex_limits);
        if (!decoded)
        {
            if (decoded.error().code == asset::DecodeErrorCode::UnsupportedVariant)
                continue;
            return std::unexpected(DecodeFailure(
                "unable to decode arcade HUD texture", decoded.error()));
        }
        asset::IndexedImageEncoding sampling_encoding{};
        switch (decoded->upload_plan.sampling_format)
        {
        case retail::TdxGsPixelStorageFormat::Psmt4:
            sampling_encoding = asset::IndexedImageEncoding::Indexed4;
            break;
        case retail::TdxGsPixelStorageFormat::Psmt8:
            sampling_encoding = asset::IndexedImageEncoding::Indexed8;
            break;
        case retail::TdxGsPixelStorageFormat::Psmct32:
        default:
            continue;
        }
        if (decoded->image.source_encoding != sampling_encoding)
        {
            return std::unexpected(DecodeFailure("unable to retain arcade HUD texture",
                AssetError(asset::DecodeErrorCode::Malformed,
                    "arcade HUD texture sampling metadata is inconsistent")));
        }
        auto entry_output = FrontEndMapEntryOutputBytes<
            FrontEndScreenBundle::TextureMap>(name);
        if (!entry_output)
        {
            return std::unexpected(DecodeFailure(
                "unable to retain arcade HUD texture", entry_output.error()));
        }
        std::uint64_t combined_output = 0U;
        if (!Add(decoded->logical_output_bytes, *entry_output, combined_output))
        {
            return std::unexpected(DecodeFailure("unable to retain arcade HUD texture",
                AssetError(asset::DecodeErrorCode::Overflow,
                    "arcade HUD texture output size overflows")));
        }
        auto tex_commit = budget.Commit(bytes.size(), decoded->decoded_items,
            combined_output, decoded->peak_scratch_bytes, "arcade HUD texture");
        if (!tex_commit)
        {
            return std::unexpected(DecodeFailure(
                "unable to retain arcade HUD texture", tex_commit.error()));
        }
        const FrontEndTextureAlphaMode alpha_mode =
            decoded->upload_plan.texture_alpha_enabled
                ? FrontEndTextureAlphaMode::UsesPaletteAlpha
                : FrontEndTextureAlphaMode::IgnoresTextureAlpha;
        result.textures.emplace(name,
            FrontEndTextureBinding(std::move(decoded->image),
                sampling_encoding, alpha_mode));
    }
    return result;
}

GameDataService::SourceBinding GameDataService::source_binding() const noexcept
{
    return SourceBinding{.identity = impl_
            ? std::weak_ptr<const void>{impl_->source_identity}
            : std::weak_ptr<const void>{}};
}

std::expected<GameDataService::ResolvedSourceLocator, GameDataError>
GameDataService::ResolveSourceLocator(const SourceBinding& expected_source,
    const asset::SourceLocator& locator, const asset::DecodeLimits caller_limits) const
{
    const auto expected_identity = expected_source.identity.lock();
    if (!impl_ || !expected_identity || expected_identity != impl_->source_identity)
        return std::unexpected(Error(GameDataErrorCode::ForeignService,
            "source binding does not belong to this game-data service"));

    const std::uint64_t component_count = locator.hog_entries.size();
    const std::uint64_t maximum_components =
        static_cast<std::uint64_t>(caller_limits.maximum_nesting_depth) + 1U;
    const std::uint64_t maximum_representable_components =
        static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max()) + 1U;
    if (component_count > maximum_components ||
        component_count > maximum_representable_components)
        return std::unexpected(DecodeFailure("invalid source locator",
            AssetError(asset::DecodeErrorCode::LimitExceeded,
                "source locator exceeds the nesting-depth limit")));
    const std::uint32_t archive_depth = component_count == 0U
        ? 0U
        : static_cast<std::uint32_t>(component_count - 1U);

    SourceResolveBudget budget(caller_limits);
    auto locator_workspace = LocatorWorkspaceUpperBound(locator, caller_limits);
    if (!locator_workspace)
        return std::unexpected(DecodeFailure(
            "invalid source locator", locator_workspace.error()));
    auto locator_scratch = budget.ObserveScratch(*locator_workspace);
    if (!locator_scratch)
        return std::unexpected(DecodeFailure(
            "unable to resolve source locator", locator_scratch.error()));

    auto normalized_game_path = NormalizeArchiveName(locator.game_path, caller_limits);
    if (!normalized_game_path)
        return std::unexpected(DecodeFailure(
            "invalid source locator", normalized_game_path.error()));

    std::vector<std::string> normalized_components;
    normalized_components.reserve(locator.hog_entries.size());
    for (const auto& component : locator.hog_entries)
    {
        auto normalized = NormalizeArchiveName(component, caller_limits);
        if (!normalized)
            return std::unexpected(DecodeFailure(
                "invalid source locator", normalized.error()));
        normalized_components.push_back(std::move(*normalized));
    }

    if (*normalized_game_path == kOpeningMovieArchiveGamePath &&
        normalized_components.size() == 1U)
    {
        if (impl_->opening_movie_archive_state == OpeningMovieArchiveState::Missing)
        {
            return std::unexpected(Error(GameDataErrorCode::MissingRequiredFile,
                "opening movie archive is unavailable"));
        }
        if (impl_->opening_movie_archive_state != OpeningMovieArchiveState::Ready)
        {
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "opening movie archive is unavailable"));
        }

        std::uint64_t mounted_path_workspace = 0U;
        if (!Add(kOpeningMovieArchiveMountRoot.size() + 1U,
                normalized_components.front().size(), mounted_path_workspace) ||
            !Add(*locator_workspace, mounted_path_workspace, mounted_path_workspace))
        {
            return std::unexpected(DecodeFailure("unable to load opening movie source",
                AssetError(asset::DecodeErrorCode::Overflow,
                    "opening movie member workspace size overflows")));
        }
        auto mounted_path_scratch = budget.ObserveScratch(mounted_path_workspace);
        if (!mounted_path_scratch)
        {
            return std::unexpected(DecodeFailure(
                "unable to load opening movie source", mounted_path_scratch.error()));
        }

        std::string mounted_member_path(kOpeningMovieArchiveMountRoot);
        mounted_member_path.push_back('/');
        mounted_member_path += normalized_components.front();
        if (!impl_->files.Contains(mounted_member_path))
        {
            return std::unexpected(DecodeFailure("unable to load opening movie source",
                AssetError(asset::DecodeErrorCode::InvalidReference,
                    "opening movie member does not resolve")));
        }
        auto selected_size = impl_->files.FileSize(mounted_member_path);
        if (!selected_size)
        {
            return std::unexpected(Error(GameDataErrorCode::ReadFailed,
                "unable to read opening movie member"));
        }
        auto terminal_limit = budget.CheckTerminal(*selected_size);
        if (!terminal_limit)
        {
            return std::unexpected(DecodeFailure(
                "unable to load opening movie source", terminal_limit.error()));
        }
        auto source_bytes = impl_->files.Read(
            mounted_member_path, asset::kOpeningMovieMaximumSourceBytes);
        if (!source_bytes || source_bytes->size() != *selected_size)
        {
            return std::unexpected(Error(GameDataErrorCode::ReadFailed,
                "unable to read opening movie member"));
        }
        return ResolvedSourceLocator{
            .terminal_bytes = std::move(*source_bytes),
            .ancestor_input_bytes = 0U,
            .ancestor_directory_items = 0U,
            .archive_depth = 0U,
            .peak_scratch_bytes = budget.peak_scratch_bytes(),
        };
    }

    if (!impl_->files.Contains(*normalized_game_path))
        return std::unexpected(Error(GameDataErrorCode::MissingRequiredFile,
            "source locator game path is unavailable"));
    auto source_bytes = impl_->files.Read(
        *normalized_game_path, impl_->config.maximum_data_hog_bytes);
    if (!source_bytes)
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "unable to read source locator game path"));

    if (normalized_components.empty())
    {
        auto terminal_limit = budget.CheckTerminal(source_bytes->size());
        if (!terminal_limit)
            return std::unexpected(DecodeFailure(
                "unable to resolve source locator", terminal_limit.error()));
        return ResolvedSourceLocator{
            .terminal_bytes = std::move(*source_bytes),
            .ancestor_input_bytes = 0,
            .ancestor_directory_items = 0,
            .archive_depth = 0,
            .peak_scratch_bytes = budget.peak_scratch_bytes(),
        };
    }

    auto source_budget = budget.ConsumeAncestorArchive(*source_bytes);
    if (!source_budget)
        return std::unexpected(DecodeFailure(
            "unable to resolve source locator", source_budget.error()));
    auto current_archive = archive::HogArchive::FromBytes(std::move(*source_bytes));
    if (!current_archive)
        return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
            "source locator ancestor archive is malformed"));
    auto current_directory = BuildMeasuredArchiveDirectory(
        *current_archive, caller_limits, *locator_workspace, budget);
    if (!current_directory)
        return std::unexpected(DecodeFailure(
            "unable to resolve source locator", current_directory.error()));

    for (std::size_t index = 0; index < normalized_components.size(); ++index)
    {
        const auto match = current_directory->find(normalized_components[index]);
        if (match == current_directory->end())
            return std::unexpected(DecodeFailure(
                "unable to resolve source locator",
                AssetError(asset::DecodeErrorCode::InvalidReference,
                    "manifest archive reference does not resolve")));
        const auto member_bytes = current_archive->payload(*match->second);
        const bool terminal = index + 1U == normalized_components.size();
        if (terminal)
        {
            if (normalized_components[index].ends_with(".HOG"))
            {
                auto terminal_container_size = ValidateNestedArchiveSize(member_bytes,
                    impl_->config.maximum_nested_hog_bytes,
                    "source locator terminal container");
                if (!terminal_container_size)
                    return std::unexpected(DecodeFailure(
                        "unable to resolve source locator", terminal_container_size.error()));
            }
            auto terminal_limit = budget.CheckTerminal(member_bytes.size());
            if (!terminal_limit)
                return std::unexpected(DecodeFailure(
                    "unable to resolve source locator", terminal_limit.error()));
            return ResolvedSourceLocator{
                .terminal_bytes = std::vector<std::byte>(
                    member_bytes.begin(), member_bytes.end()),
                .ancestor_input_bytes = budget.input_bytes(),
                .ancestor_directory_items = budget.directory_items(),
                .archive_depth = archive_depth,
                .peak_scratch_bytes = budget.peak_scratch_bytes(),
            };
        }

        auto nested_size = ValidateNestedArchiveSize(member_bytes,
            impl_->config.maximum_nested_hog_bytes, "source locator ancestor archive");
        if (!nested_size)
            return std::unexpected(DecodeFailure(
                "unable to resolve source locator", nested_size.error()));
        auto nested_budget = budget.ConsumeAncestorArchive(member_bytes);
        if (!nested_budget)
            return std::unexpected(DecodeFailure(
                "unable to resolve source locator", nested_budget.error()));
        // The member span remains backed by current_archive, so the normalized directory can be
        // released before the next parser/directory workspace is created.
        *current_directory = ArchiveDirectory{};
        auto nested_archive = archive::HogArchive::FromSpan(
            member_bytes, impl_->config.maximum_nested_hog_bytes);
        if (!nested_archive)
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "source locator ancestor archive is malformed"));
        *current_archive = std::move(*nested_archive);
        current_directory = BuildMeasuredArchiveDirectory(
            *current_archive, caller_limits, *locator_workspace, budget);
        if (!current_directory)
            return std::unexpected(DecodeFailure(
                "unable to resolve source locator", current_directory.error()));
    }

    return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
        "source locator resolution ended unexpectedly"));
}

std::expected<asset::LevelManifestIR, GameDataError> GameDataService::LoadLevelManifest(
    const std::string_view level_code) const
{
    auto normalized_level = NormalizeLevelCode(level_code);
    if (!normalized_level)
        return std::unexpected(normalized_level.error());

    const std::string level_root = "GAMEDATA/" + *normalized_level;
    const std::string pop_path = level_root + "/DATA.POP";
    const std::string data_hog_path = level_root + "/DATA.HOG";
    std::array<std::string, 2> texture_paths{
        level_root + "/TEX.HOG",
        level_root + "/MAPTEX.HOG",
    };
    if (!impl_->files.Contains(pop_path))
        return std::unexpected(Error(GameDataErrorCode::MissingRequiredFile,
            "level is missing DATA.POP: " + *normalized_level));
    if (!impl_->files.Contains(data_hog_path))
        return std::unexpected(Error(GameDataErrorCode::MissingRequiredFile,
            "level is missing DATA.HOG: " + *normalized_level));
    if (!impl_->files.Contains(texture_paths[0]))
        return std::unexpected(Error(GameDataErrorCode::MissingRequiredFile,
            "level is missing required primary texture container"));
    if (!impl_->files.Contains(texture_paths[1]))
        return std::unexpected(Error(GameDataErrorCode::MissingRequiredFile,
            "level is missing required map texture container"));

    // DecodePopLevelManifest accounts sizeof(LevelManifestIR), including the empty vector object.
    // Reserve only the two appended SourceLocator elements, their owned path bytes, and two items.
    const auto decode_limits = impl_->config.decode_limits;
    std::uint64_t texture_source_output_bytes = 0;
    if (!Multiply(texture_paths.size(), sizeof(asset::SourceLocator),
            texture_source_output_bytes))
        return std::unexpected(DecodeFailure("unable to decode level manifest",
            AssetError(asset::DecodeErrorCode::Overflow,
                "level texture source output size overflows")));
    for (const auto& path : texture_paths)
    {
        if (path.size() > decode_limits.maximum_string_bytes)
            return std::unexpected(DecodeFailure("unable to decode level manifest",
                AssetError(asset::DecodeErrorCode::LimitExceeded,
                    "level texture source path exceeds decoder string limit")));
        if (!Add(texture_source_output_bytes, path.size(), texture_source_output_bytes))
            return std::unexpected(DecodeFailure("unable to decode level manifest",
                AssetError(asset::DecodeErrorCode::Overflow,
                    "level texture source output size overflows")));
    }
    if (texture_paths.size() > decode_limits.maximum_items ||
        texture_source_output_bytes > decode_limits.maximum_output_bytes)
        return std::unexpected(DecodeFailure("unable to decode level manifest",
            AssetError(asset::DecodeErrorCode::LimitExceeded,
                "level texture sources exceed decoder limits")));

    auto manifest_limits = decode_limits;
    manifest_limits.maximum_items -= texture_paths.size();
    manifest_limits.maximum_output_bytes -= texture_source_output_bytes;

    auto pop_bytes = impl_->files.Read(pop_path, impl_->config.maximum_pop_bytes);
    if (!pop_bytes)
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "unable to read level DATA.POP"));
    auto data_hog_bytes = impl_->files.Read(
        data_hog_path, impl_->config.maximum_data_hog_bytes);
    if (!data_hog_bytes)
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "unable to read level DATA.HOG"));

    auto data_hog = archive::HogArchive::FromBytes(std::move(*data_hog_bytes));
    if (!data_hog)
        return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
            "invalid level DATA.HOG: " + data_hog.error()));

    auto manifest = retail::DecodePopLevelManifest(*pop_bytes, data_hog->entries(),
        asset::SourceLocator{.game_path = data_hog_path, .hog_entries = {}},
        manifest_limits);
    if (!manifest)
    {
        return std::unexpected(GameDataError{
            .code = GameDataErrorCode::DecodeFailed,
            .message = "unable to decode level manifest: " + manifest.error().message,
            .decode_error = std::move(manifest.error()),
        });
    }
    manifest->texture_sources.reserve(texture_paths.size());
    for (auto& path : texture_paths)
    {
        manifest->texture_sources.push_back(
            asset::SourceLocator{.game_path = std::move(path), .hog_entries = {}});
    }
    return std::move(*manifest);
}

std::expected<asset::LevelSpatialIR, GameDataError> GameDataService::LoadLevelSpatial(
    const asset::LevelManifestIR& manifest) const
{
    const asset::DecodeLimits limits = impl_->config.decode_limits;
    auto budget_result = LevelDecodeBudget::Create(manifest, limits);
    if (!budget_result)
        return std::unexpected(DecodeFailure(
            "unable to initialize level spatial decode", budget_result.error()));
    LevelDecodeBudget budget = std::move(*budget_result);

    auto source_path = NormalizeArchiveName(manifest.data_hog_source.game_path, limits);
    if (!source_path)
        return std::unexpected(DecodeFailure(
            "invalid level archive source", source_path.error()));
    auto source_bytes = impl_->files.Read(*source_path, impl_->config.maximum_data_hog_bytes);
    if (!source_bytes)
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "unable to read level archive source"));
    auto source_input = budget.ConsumeInput(source_bytes->size(), "level archive source");
    if (!source_input)
        return std::unexpected(DecodeFailure(
            "unable to load level spatial data", source_input.error()));
    auto source_items = PreflightArchiveDirectory(
        *source_bytes, budget, "level archive directory");
    if (!source_items)
        return std::unexpected(DecodeFailure(
            "unable to index level archive source", source_items.error()));

    auto source_archive = archive::HogArchive::FromBytes(std::move(*source_bytes));
    if (!source_archive)
        return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
            "invalid level archive source: " + source_archive.error()));
    auto source_directory = BuildArchiveDirectory(*source_archive, limits);
    if (!source_directory)
        return std::unexpected(DecodeFailure(
            "unable to index level archive source", source_directory.error()));

    for (const auto& component : manifest.data_hog_source.hog_entries)
    {
        auto entry = FindArchiveEntry(*source_directory, component, limits);
        if (!entry)
            return std::unexpected(DecodeFailure(
                "unable to resolve nested level archive", entry.error()));
        const auto nested_bytes = source_archive->payload(**entry);
        auto nested_input = budget.ConsumeInput(nested_bytes.size(), "nested level archive");
        if (!nested_input)
            return std::unexpected(DecodeFailure(
                "unable to load nested level archive", nested_input.error()));
        auto nested_size = ValidateNestedArchiveSize(nested_bytes,
            impl_->config.maximum_nested_hog_bytes, "nested level archive");
        if (!nested_size)
            return std::unexpected(DecodeFailure(
                "unable to load nested level archive", nested_size.error()));
        auto nested_items = PreflightArchiveDirectory(
            nested_bytes, budget, "nested level archive directory");
        if (!nested_items)
            return std::unexpected(DecodeFailure(
                "unable to index nested level archive", nested_items.error()));
        auto nested = archive::HogArchive::FromSpan(
            nested_bytes, impl_->config.maximum_nested_hog_bytes);
        if (!nested)
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "invalid nested level archive: " + nested.error()));
        *source_archive = std::move(*nested);
        source_directory = BuildArchiveDirectory(*source_archive, limits);
        if (!source_directory)
            return std::unexpected(DecodeFailure(
                "unable to index nested level archive", source_directory.error()));
    }

    asset::LevelSpatialIR result;
    result.terrain_cells.reserve(manifest.terrain_cells.size());
    const std::uint32_t archive_depth = static_cast<std::uint32_t>(
        manifest.data_hog_source.hog_entries.size() + 1U);
    for (std::size_t cell_index = 0; cell_index < manifest.terrain_cells.size(); ++cell_index)
    {
        const auto& cell = manifest.terrain_cells[cell_index];
        const std::string cell_context = "level cell " + std::to_string(cell_index);
        auto cell_entry = FindArchiveEntry(*source_directory, cell.data_hog_entry, limits);
        if (!cell_entry)
            return std::unexpected(DecodeFailure(
                "unable to resolve " + cell_context, cell_entry.error()));
        const auto cell_bytes = source_archive->payload(**cell_entry);
        auto cell_input = budget.ConsumeInput(cell_bytes.size(), "cell archive");
        if (!cell_input)
            return std::unexpected(DecodeFailure(
                "unable to load " + cell_context, cell_input.error()));
        auto cell_size = ValidateNestedArchiveSize(
            cell_bytes, impl_->config.maximum_nested_hog_bytes, "cell archive");
        if (!cell_size)
            return std::unexpected(DecodeFailure(
                "unable to load " + cell_context, cell_size.error()));
        auto cell_items = PreflightArchiveDirectory(
            cell_bytes, budget, "cell archive directory");
        if (!cell_items)
            return std::unexpected(DecodeFailure(
                "unable to index " + cell_context, cell_items.error()));
        auto cell_archive = archive::HogArchive::FromSpan(
            cell_bytes, impl_->config.maximum_nested_hog_bytes);
        if (!cell_archive)
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "invalid " + cell_context + " archive: " + cell_archive.error()));
        auto cell_directory = BuildArchiveDirectory(*cell_archive, limits);
        if (!cell_directory)
            return std::unexpected(DecodeFailure(
                "unable to index " + cell_context, cell_directory.error()));
        auto col_entry = FindUniqueCol(*cell_directory);
        if (!col_entry)
            return std::unexpected(DecodeFailure(
                "unable to resolve " + cell_context + " spatial member", col_entry.error()));
        const auto col_bytes = cell_archive->payload(**col_entry);
        auto mesh = retail::DecodeColSpatialMesh(
            col_bytes, budget.ChildLimits(archive_depth));
        if (!mesh)
            return std::unexpected(DecodeFailure(
                "unable to decode " + cell_context + " spatial mesh", mesh.error()));
        auto committed = budget.CommitMesh(*mesh, col_bytes.size());
        if (!committed)
            return std::unexpected(DecodeFailure(
                "unable to commit " + cell_context + " spatial mesh", committed.error()));
        result.terrain_cells.push_back(std::move(*mesh));
    }
    return result;
}

std::expected<asset::LevelMaterialCatalogsIR, GameDataError>
GameDataService::LoadLevelMaterialCatalogs(const asset::LevelManifestIR& manifest) const
{
    const asset::DecodeLimits limits = impl_->config.decode_limits;
    auto budget_result = LevelDecodeBudget::CreateMaterialCatalogs(manifest, limits);
    if (!budget_result)
        return std::unexpected(DecodeFailure(
            "unable to initialize level material-catalog decode", budget_result.error()));
    LevelDecodeBudget budget = std::move(*budget_result);

    auto source_path = NormalizeArchiveName(manifest.data_hog_source.game_path, limits);
    if (!source_path)
        return std::unexpected(DecodeFailure(
            "invalid level archive source", source_path.error()));
    auto source_bytes = impl_->files.Read(*source_path, impl_->config.maximum_data_hog_bytes);
    if (!source_bytes)
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "unable to read level archive source"));
    auto source_input = budget.ConsumeInput(source_bytes->size(), "level archive source");
    if (!source_input)
        return std::unexpected(DecodeFailure(
            "unable to load level material catalogs", source_input.error()));
    auto source_items = PreflightArchiveDirectory(
        *source_bytes, budget, "level archive directory");
    if (!source_items)
        return std::unexpected(DecodeFailure(
            "unable to index level archive source", source_items.error()));

    auto source_archive = archive::HogArchive::FromBytes(std::move(*source_bytes));
    if (!source_archive)
        return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
            "invalid level archive source: " + source_archive.error()));
    auto source_directory = BuildArchiveDirectory(*source_archive, limits);
    if (!source_directory)
        return std::unexpected(DecodeFailure(
            "unable to index level archive source", source_directory.error()));

    for (const auto& component : manifest.data_hog_source.hog_entries)
    {
        auto entry = FindArchiveEntry(*source_directory, component, limits);
        if (!entry)
            return std::unexpected(DecodeFailure(
                "unable to resolve nested level archive", entry.error()));
        const auto nested_bytes = source_archive->payload(**entry);
        auto nested_input = budget.ConsumeInput(nested_bytes.size(), "nested level archive");
        if (!nested_input)
            return std::unexpected(DecodeFailure(
                "unable to load nested level archive", nested_input.error()));
        auto nested_size = ValidateNestedArchiveSize(nested_bytes,
            impl_->config.maximum_nested_hog_bytes, "nested level archive");
        if (!nested_size)
            return std::unexpected(DecodeFailure(
                "unable to load nested level archive", nested_size.error()));
        auto nested_items = PreflightArchiveDirectory(
            nested_bytes, budget, "nested level archive directory");
        if (!nested_items)
            return std::unexpected(DecodeFailure(
                "unable to index nested level archive", nested_items.error()));
        auto nested = archive::HogArchive::FromSpan(
            nested_bytes, impl_->config.maximum_nested_hog_bytes);
        if (!nested)
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "invalid nested level archive: " + nested.error()));
        *source_archive = std::move(*nested);
        source_directory = BuildArchiveDirectory(*source_archive, limits);
        if (!source_directory)
            return std::unexpected(DecodeFailure(
                "unable to index nested level archive", source_directory.error()));
    }

    asset::LevelMaterialCatalogsIR result;
    result.terrain_cells.reserve(manifest.terrain_cells.size());
    const std::uint32_t archive_depth = static_cast<std::uint32_t>(
        manifest.data_hog_source.hog_entries.size() + 1U);
    for (std::size_t cell_index = 0; cell_index < manifest.terrain_cells.size(); ++cell_index)
    {
        const auto& cell = manifest.terrain_cells[cell_index];
        const std::string cell_context = "level cell " + std::to_string(cell_index);
        auto cell_entry = FindArchiveEntry(*source_directory, cell.data_hog_entry, limits);
        if (!cell_entry)
            return std::unexpected(DecodeFailure(
                "unable to resolve " + cell_context, cell_entry.error()));
        const auto cell_bytes = source_archive->payload(**cell_entry);
        auto cell_input = budget.ConsumeInput(cell_bytes.size(), "cell archive");
        if (!cell_input)
            return std::unexpected(DecodeFailure(
                "unable to load " + cell_context, cell_input.error()));
        auto cell_size = ValidateNestedArchiveSize(
            cell_bytes, impl_->config.maximum_nested_hog_bytes, "cell archive");
        if (!cell_size)
            return std::unexpected(DecodeFailure(
                "unable to load " + cell_context, cell_size.error()));
        auto cell_items = PreflightArchiveDirectory(
            cell_bytes, budget, "cell archive directory");
        if (!cell_items)
            return std::unexpected(DecodeFailure(
                "unable to index " + cell_context, cell_items.error()));
        auto cell_archive = archive::HogArchive::FromSpan(
            cell_bytes, impl_->config.maximum_nested_hog_bytes);
        if (!cell_archive)
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "invalid " + cell_context + " archive: " + cell_archive.error()));
        auto cell_directory = BuildArchiveDirectory(*cell_archive, limits);
        if (!cell_directory)
            return std::unexpected(DecodeFailure(
                "unable to index " + cell_context, cell_directory.error()));
        auto vum_entry = FindUniqueVum(*cell_directory);
        if (!vum_entry)
            return std::unexpected(DecodeFailure(
                "unable to resolve " + cell_context + " material member", vum_entry.error()));
        const auto vum_bytes = cell_archive->payload(**vum_entry);
        auto decoded = retail::DecodeVumMaterialCatalogMeasured(
            vum_bytes, budget.ChildLimits(archive_depth));
        if (!decoded)
            return std::unexpected(DecodeFailure(
                "unable to decode " + cell_context + " material catalog", decoded.error()));
        auto committed = budget.CommitCatalog(*decoded, vum_bytes.size());
        if (!committed)
            return std::unexpected(DecodeFailure(
                "unable to commit " + cell_context + " material catalog", committed.error()));
        result.terrain_cells.push_back(std::move(decoded->catalog));
    }
    return result;
}

std::expected<asset::LevelContentIR, GameDataError> GameDataService::LoadLevelContent(
    const asset::LevelManifestIR& manifest) const
{
    const asset::DecodeLimits limits = impl_->config.decode_limits;
    auto budget_result = LevelDecodeBudget::CreateContent(manifest, limits);
    if (!budget_result)
        return std::unexpected(DecodeFailure(
            "unable to initialize level content decode", budget_result.error()));
    LevelDecodeBudget budget = std::move(*budget_result);

    auto source_path = NormalizeArchiveName(manifest.data_hog_source.game_path, limits);
    if (!source_path)
        return std::unexpected(DecodeFailure(
            "invalid level archive source", source_path.error()));
    auto source_bytes = impl_->files.Read(*source_path, impl_->config.maximum_data_hog_bytes);
    if (!source_bytes)
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "unable to read level archive source"));
    auto source_input = budget.ConsumeInput(source_bytes->size(), "level archive source");
    if (!source_input)
        return std::unexpected(DecodeFailure(
            "unable to load level content", source_input.error()));
    auto source_items = PreflightArchiveDirectory(
        *source_bytes, budget, "level archive directory");
    if (!source_items)
        return std::unexpected(DecodeFailure(
            "unable to index level archive source", source_items.error()));

    auto source_archive = archive::HogArchive::FromBytes(std::move(*source_bytes));
    if (!source_archive)
        return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
            "invalid level archive source: " + source_archive.error()));
    auto source_directory = BuildArchiveDirectory(*source_archive, limits);
    if (!source_directory)
        return std::unexpected(DecodeFailure(
            "unable to index level archive source", source_directory.error()));

    for (const auto& component : manifest.data_hog_source.hog_entries)
    {
        auto entry = FindArchiveEntry(*source_directory, component, limits);
        if (!entry)
            return std::unexpected(DecodeFailure(
                "unable to resolve nested level archive", entry.error()));
        const auto nested_bytes = source_archive->payload(**entry);
        auto nested_input = budget.ConsumeInput(nested_bytes.size(), "nested level archive");
        if (!nested_input)
            return std::unexpected(DecodeFailure(
                "unable to load nested level archive", nested_input.error()));
        auto nested_size = ValidateNestedArchiveSize(nested_bytes,
            impl_->config.maximum_nested_hog_bytes, "nested level archive");
        if (!nested_size)
            return std::unexpected(DecodeFailure(
                "unable to load nested level archive", nested_size.error()));
        auto nested_items = PreflightArchiveDirectory(
            nested_bytes, budget, "nested level archive directory");
        if (!nested_items)
            return std::unexpected(DecodeFailure(
                "unable to index nested level archive", nested_items.error()));
        auto nested = archive::HogArchive::FromSpan(
            nested_bytes, impl_->config.maximum_nested_hog_bytes);
        if (!nested)
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "invalid nested level archive: " + nested.error()));
        *source_archive = std::move(*nested);
        source_directory = BuildArchiveDirectory(*source_archive, limits);
        if (!source_directory)
            return std::unexpected(DecodeFailure(
                "unable to index nested level archive", source_directory.error()));
    }

    asset::LevelContentIR result;
    result.spatial.terrain_cells.reserve(manifest.terrain_cells.size());
    result.material_catalogs.terrain_cells.reserve(manifest.terrain_cells.size());
    const std::uint32_t archive_depth = static_cast<std::uint32_t>(
        manifest.data_hog_source.hog_entries.size() + 1U);
    for (std::size_t cell_index = 0; cell_index < manifest.terrain_cells.size(); ++cell_index)
    {
        const auto& cell = manifest.terrain_cells[cell_index];
        const std::string cell_context = "level cell " + std::to_string(cell_index);
        auto cell_entry = FindArchiveEntry(*source_directory, cell.data_hog_entry, limits);
        if (!cell_entry)
            return std::unexpected(DecodeFailure(
                "unable to resolve " + cell_context, cell_entry.error()));
        const auto cell_bytes = source_archive->payload(**cell_entry);
        auto cell_input = budget.ConsumeInput(cell_bytes.size(), "cell archive");
        if (!cell_input)
            return std::unexpected(DecodeFailure(
                "unable to load " + cell_context, cell_input.error()));
        auto cell_size = ValidateNestedArchiveSize(
            cell_bytes, impl_->config.maximum_nested_hog_bytes, "cell archive");
        if (!cell_size)
            return std::unexpected(DecodeFailure(
                "unable to load " + cell_context, cell_size.error()));
        auto cell_items = PreflightArchiveDirectory(
            cell_bytes, budget, "cell archive directory");
        if (!cell_items)
            return std::unexpected(DecodeFailure(
                "unable to index " + cell_context, cell_items.error()));
        auto cell_archive = archive::HogArchive::FromSpan(
            cell_bytes, impl_->config.maximum_nested_hog_bytes);
        if (!cell_archive)
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "invalid " + cell_context + " archive: " + cell_archive.error()));
        auto cell_directory = BuildArchiveDirectory(*cell_archive, limits);
        if (!cell_directory)
            return std::unexpected(DecodeFailure(
                "unable to index " + cell_context, cell_directory.error()));

        auto col_entry = FindUniqueCol(*cell_directory);
        if (!col_entry)
            return std::unexpected(DecodeFailure(
                "unable to resolve " + cell_context + " spatial member", col_entry.error()));
        auto vum_entry = FindUniqueVum(*cell_directory);
        if (!vum_entry)
            return std::unexpected(DecodeFailure(
                "unable to resolve " + cell_context + " material member", vum_entry.error()));

        const auto col_bytes = cell_archive->payload(**col_entry);
        auto mesh = retail::DecodeColSpatialMesh(
            col_bytes, budget.ChildLimits(archive_depth));
        if (!mesh)
            return std::unexpected(DecodeFailure(
                "unable to decode " + cell_context + " spatial mesh", mesh.error()));
        auto committed_mesh = budget.CommitMesh(*mesh, col_bytes.size());
        if (!committed_mesh)
            return std::unexpected(DecodeFailure(
                "unable to commit " + cell_context + " spatial mesh", committed_mesh.error()));

        const auto vum_bytes = cell_archive->payload(**vum_entry);
        auto catalog = retail::DecodeVumMaterialCatalogMeasured(
            vum_bytes, budget.ChildLimits(archive_depth));
        if (!catalog)
            return std::unexpected(DecodeFailure(
                "unable to decode " + cell_context + " material catalog", catalog.error()));
        auto committed_catalog = budget.CommitCatalog(*catalog, vum_bytes.size());
        if (!committed_catalog)
            return std::unexpected(DecodeFailure(
                "unable to commit " + cell_context + " material catalog",
                committed_catalog.error()));

        result.spatial.terrain_cells.push_back(std::move(*mesh));
        result.material_catalogs.terrain_cells.push_back(std::move(catalog->catalog));
    }
    return result;
}

std::expected<retail::PopGameObjectsIR, GameDataError>
GameDataService::LoadLevelGameObjects(const std::string_view level_code) const
{
    if (!impl_)
    {
        return std::unexpected(Error(GameDataErrorCode::ForeignService,
            "game-data service has no mounted source"));
    }

    auto normalized_level = NormalizeLevelCode(level_code);
    if (!normalized_level)
        return std::unexpected(normalized_level.error());

    const std::string pop_path = "GAMEDATA/" + *normalized_level + "/DATA.POP";
    if (!impl_->files.Contains(pop_path))
    {
        return std::unexpected(Error(GameDataErrorCode::MissingRequiredFile,
            "level is missing DATA.POP: " + *normalized_level));
    }
    auto pop_bytes = impl_->files.Read(pop_path, impl_->config.maximum_pop_bytes);
    if (!pop_bytes)
    {
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "unable to read level DATA.POP"));
    }

    const asset::DecodeLimits limits = impl_->config.decode_limits;
    if (pop_bytes->size() > limits.maximum_input_bytes)
    {
        return std::unexpected(DecodeFailure("unable to decode level game objects",
            AssetError(asset::DecodeErrorCode::LimitExceeded,
                "POP input exceeds decoder byte limit")));
    }

    asset::PopTerrainParseLimits pop_limits{};
    pop_limits.maximum_records = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(limits.maximum_items, pop_limits.maximum_records));
    pop_limits.maximum_name_bytes = std::min<std::size_t>(
        limits.maximum_string_bytes, pop_limits.maximum_name_bytes);
    pop_limits.maximum_owned_name_bytes = static_cast<std::size_t>(
        std::min<std::uint64_t>({limits.maximum_scratch_bytes,
            pop_limits.maximum_owned_name_bytes,
            std::numeric_limits<std::size_t>::max()}));
    auto terrain = asset::PopTerrainIndex::Parse(*pop_bytes, pop_limits);
    if (!terrain)
    {
        asset::DecodeErrorCode code = asset::DecodeErrorCode::Malformed;
        switch (terrain.error().code)
        {
        case asset::PopTerrainParseErrorCode::Truncated:
            code = asset::DecodeErrorCode::Truncated;
            break;
        case asset::PopTerrainParseErrorCode::Malformed:
            code = asset::DecodeErrorCode::Malformed;
            break;
        case asset::PopTerrainParseErrorCode::Overflow:
            code = asset::DecodeErrorCode::Overflow;
            break;
        case asset::PopTerrainParseErrorCode::LimitExceeded:
            code = asset::DecodeErrorCode::LimitExceeded;
            break;
        }
        return std::unexpected(DecodeFailure("unable to decode level game objects",
            asset::DecodeError{
                .code = code,
                .byte_offset = terrain.error().byte_offset,
                .message = std::move(terrain.error().message),
            }));
    }

    const std::size_t next_offset = terrain->next_section_offset();
    if (next_offset > pop_bytes->size() || next_offset > limits.maximum_input_bytes)
    {
        return std::unexpected(DecodeFailure("unable to decode level game objects",
            AssetError(asset::DecodeErrorCode::Malformed,
                "POP terrain section offset extends past input")));
    }

    asset::DecodeLimits remaining_limits = limits;
    remaining_limits.maximum_input_bytes = limits.maximum_input_bytes - next_offset;
    if (terrain->records().size() > remaining_limits.maximum_items)
    {
        return std::unexpected(DecodeFailure("unable to decode level game objects",
            AssetError(asset::DecodeErrorCode::LimitExceeded,
                "POP terrain records exceed the shared item limit")));
    }
    remaining_limits.maximum_items -= terrain->records().size();

    auto objects = retail::DecodePopGameObjects(
        std::span<const std::byte>(*pop_bytes).subspan(next_offset), remaining_limits);
    if (!objects)
    {
        return std::unexpected(DecodeFailure(
            "unable to decode level game objects", std::move(objects.error())));
    }
    return std::move(*objects);
}

std::expected<LevelVisualGeometryIR, GameDataError>
GameDataService::LoadLevelVisualGeometry(const asset::LevelManifestIR& manifest) const
{
    if (!impl_)
    {
        return std::unexpected(Error(GameDataErrorCode::ForeignService,
            "game-data service has no mounted source"));
    }

    const asset::DecodeLimits limits = impl_->config.decode_limits;
    auto budget_result = LevelDecodeBudget::CreateVisualGeometry(manifest, limits);
    if (!budget_result)
    {
        return std::unexpected(DecodeFailure(
            "unable to initialize level visual-geometry decode", budget_result.error()));
    }
    LevelDecodeBudget budget = std::move(*budget_result);

    auto source_path = NormalizeArchiveName(manifest.data_hog_source.game_path, limits);
    if (!source_path)
    {
        return std::unexpected(DecodeFailure(
            "invalid level archive source", source_path.error()));
    }
    auto source_bytes = impl_->files.Read(*source_path, impl_->config.maximum_data_hog_bytes);
    if (!source_bytes)
    {
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "unable to read level archive source"));
    }
    auto source_input = budget.ConsumeInput(source_bytes->size(), "level archive source");
    if (!source_input)
    {
        return std::unexpected(DecodeFailure(
            "unable to load level visual geometry", source_input.error()));
    }
    auto source_items = PreflightArchiveDirectory(
        *source_bytes, budget, "level archive directory");
    if (!source_items)
    {
        return std::unexpected(DecodeFailure(
            "unable to index level archive source", source_items.error()));
    }

    auto source_archive = archive::HogArchive::FromBytes(std::move(*source_bytes));
    if (!source_archive)
    {
        return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
            "invalid level archive source: " + source_archive.error()));
    }
    auto source_directory = BuildArchiveDirectory(*source_archive, limits);
    if (!source_directory)
    {
        return std::unexpected(DecodeFailure(
            "unable to index level archive source", source_directory.error()));
    }

    for (const auto& component : manifest.data_hog_source.hog_entries)
    {
        auto entry = FindArchiveEntry(*source_directory, component, limits);
        if (!entry)
        {
            return std::unexpected(DecodeFailure(
                "unable to resolve nested level archive", entry.error()));
        }
        const auto nested_bytes = source_archive->payload(**entry);
        auto nested_input = budget.ConsumeInput(nested_bytes.size(), "nested level archive");
        if (!nested_input)
        {
            return std::unexpected(DecodeFailure(
                "unable to load nested level archive", nested_input.error()));
        }
        auto nested_size = ValidateNestedArchiveSize(nested_bytes,
            impl_->config.maximum_nested_hog_bytes, "nested level archive");
        if (!nested_size)
        {
            return std::unexpected(DecodeFailure(
                "unable to load nested level archive", nested_size.error()));
        }
        auto nested_items = PreflightArchiveDirectory(
            nested_bytes, budget, "nested level archive directory");
        if (!nested_items)
        {
            return std::unexpected(DecodeFailure(
                "unable to index nested level archive", nested_items.error()));
        }
        auto nested = archive::HogArchive::FromSpan(
            nested_bytes, impl_->config.maximum_nested_hog_bytes);
        if (!nested)
        {
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "invalid nested level archive: " + nested.error()));
        }
        *source_archive = std::move(*nested);
        source_directory = BuildArchiveDirectory(*source_archive, limits);
        if (!source_directory)
        {
            return std::unexpected(DecodeFailure(
                "unable to index nested level archive", source_directory.error()));
        }
    }

    LevelVisualGeometryIR result;
    result.terrain_cells.reserve(manifest.terrain_cells.size());
    const std::uint32_t archive_depth = static_cast<std::uint32_t>(
        manifest.data_hog_source.hog_entries.size() + 1U);
    for (std::size_t cell_index = 0; cell_index < manifest.terrain_cells.size(); ++cell_index)
    {
        const auto& cell = manifest.terrain_cells[cell_index];
        const std::string cell_context = "level cell " + std::to_string(cell_index);
        auto cell_entry = FindArchiveEntry(*source_directory, cell.data_hog_entry, limits);
        if (!cell_entry)
        {
            return std::unexpected(DecodeFailure(
                "unable to resolve " + cell_context, cell_entry.error()));
        }
        const auto cell_bytes = source_archive->payload(**cell_entry);
        auto cell_input = budget.ConsumeInput(cell_bytes.size(), "cell archive");
        if (!cell_input)
        {
            return std::unexpected(DecodeFailure(
                "unable to load " + cell_context, cell_input.error()));
        }
        auto cell_size = ValidateNestedArchiveSize(
            cell_bytes, impl_->config.maximum_nested_hog_bytes, "cell archive");
        if (!cell_size)
        {
            return std::unexpected(DecodeFailure(
                "unable to load " + cell_context, cell_size.error()));
        }
        auto cell_items = PreflightArchiveDirectory(
            cell_bytes, budget, "cell archive directory");
        if (!cell_items)
        {
            return std::unexpected(DecodeFailure(
                "unable to index " + cell_context, cell_items.error()));
        }
        auto cell_archive = archive::HogArchive::FromSpan(
            cell_bytes, impl_->config.maximum_nested_hog_bytes);
        if (!cell_archive)
        {
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "invalid " + cell_context + " archive: " + cell_archive.error()));
        }
        auto cell_directory = BuildArchiveDirectory(*cell_archive, limits);
        if (!cell_directory)
        {
            return std::unexpected(DecodeFailure(
                "unable to index " + cell_context, cell_directory.error()));
        }
        auto vum_entry = FindUniqueVum(*cell_directory);
        if (!vum_entry)
        {
            return std::unexpected(DecodeFailure(
                "unable to resolve " + cell_context + " visual geometry member",
                vum_entry.error()));
        }
        const auto vum_bytes = cell_archive->payload(**vum_entry);
        auto decoded = retail::DecodeVumVisualGeometry(
            vum_bytes, budget.ChildLimits(archive_depth));
        if (!decoded)
        {
            return std::unexpected(DecodeFailure(
                "unable to decode " + cell_context + " visual geometry", decoded.error()));
        }
        auto committed = budget.CommitVisualGeometry(*decoded, vum_bytes.size());
        if (!committed)
        {
            return std::unexpected(DecodeFailure(
                "unable to commit " + cell_context + " visual geometry", committed.error()));
        }
        result.terrain_cells.push_back(std::move(*decoded));
    }
    return result;
}

std::expected<LevelVisualGeometryDiagnosticReport, GameDataError>
GameDataService::LoadLevelVisualGeometryDiagnostic(
    const asset::LevelManifestIR& manifest, const std::size_t max_cells) const
{
    if (!impl_)
    {
        return std::unexpected(Error(GameDataErrorCode::ForeignService,
            "game-data service has no mounted source"));
    }
    if (static_cast<std::uint64_t>(manifest.terrain_cells.size()) >
        std::numeric_limits<std::uint32_t>::max())
    {
        return std::unexpected(DecodeFailure(
            "unable to initialize level visual-geometry diagnostic decode",
            AssetError(asset::DecodeErrorCode::Overflow,
                "level terrain cell count exceeds diagnostic counter range")));
    }

    asset::DecodeLimits limits = impl_->config.decode_limits;
    // Whole-level diagnostic visual-geometry scans aggregate hundreds of independently bounded
    // cells. When the caller did not explicitly tighten maximum_items below the standalone
    // DecodeLimits default, widen only the cumulative diagnostic item budget while keeping all
    // byte/scratch/caller-tightened limits intact; per-cell DecodeVumVisualGeometry still clamps
    // each individual cell to the standalone 1M ceiling.
    constexpr std::uint64_t kDiagnosticVisualMaximumItems = 8ULL * 1024ULL * 1024ULL;
    if (limits.maximum_items == asset::DecodeLimits{}.maximum_items)
        limits.maximum_items = kDiagnosticVisualMaximumItems;
    auto budget_result = LevelDecodeBudget::CreateVisualGeometry(manifest, limits);
    if (!budget_result)
    {
        return std::unexpected(DecodeFailure(
            "unable to initialize level visual-geometry diagnostic decode",
            budget_result.error()));
    }
    LevelDecodeBudget budget = std::move(*budget_result);

    auto source_path = NormalizeArchiveName(manifest.data_hog_source.game_path, limits);
    if (!source_path)
    {
        return std::unexpected(DecodeFailure(
            "invalid level archive source", source_path.error()));
    }
    auto source_bytes = impl_->files.Read(*source_path, impl_->config.maximum_data_hog_bytes);
    if (!source_bytes)
    {
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "unable to read level archive source"));
    }
    auto source_input = budget.ConsumeInput(source_bytes->size(), "level archive source");
    if (!source_input)
    {
        return std::unexpected(DecodeFailure(
            "unable to load level visual geometry", source_input.error()));
    }
    auto source_items = PreflightArchiveDirectory(
        *source_bytes, budget, "level archive directory");
    if (!source_items)
    {
        return std::unexpected(DecodeFailure(
            "unable to index level archive source", source_items.error()));
    }

    auto source_archive = archive::HogArchive::FromBytes(std::move(*source_bytes));
    if (!source_archive)
    {
        return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
            "invalid level archive source: " + source_archive.error()));
    }
    auto source_directory = BuildArchiveDirectory(*source_archive, limits);
    if (!source_directory)
    {
        return std::unexpected(DecodeFailure(
            "unable to index level archive source", source_directory.error()));
    }

    for (const auto& component : manifest.data_hog_source.hog_entries)
    {
        auto entry = FindArchiveEntry(*source_directory, component, limits);
        if (!entry)
        {
            return std::unexpected(DecodeFailure(
                "unable to resolve nested level archive", entry.error()));
        }
        const auto nested_bytes = source_archive->payload(**entry);
        auto nested_input = budget.ConsumeInput(nested_bytes.size(), "nested level archive");
        if (!nested_input)
        {
            return std::unexpected(DecodeFailure(
                "unable to load nested level archive", nested_input.error()));
        }
        auto nested_size = ValidateNestedArchiveSize(nested_bytes,
            impl_->config.maximum_nested_hog_bytes, "nested level archive");
        if (!nested_size)
        {
            return std::unexpected(DecodeFailure(
                "unable to load nested level archive", nested_size.error()));
        }
        auto nested_items = PreflightArchiveDirectory(
            nested_bytes, budget, "nested level archive directory");
        if (!nested_items)
        {
            return std::unexpected(DecodeFailure(
                "unable to index nested level archive", nested_items.error()));
        }
        auto nested = archive::HogArchive::FromSpan(
            nested_bytes, impl_->config.maximum_nested_hog_bytes);
        if (!nested)
        {
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "invalid nested level archive: " + nested.error()));
        }
        *source_archive = std::move(*nested);
        source_directory = BuildArchiveDirectory(*source_archive, limits);
        if (!source_directory)
        {
            return std::unexpected(DecodeFailure(
                "unable to index nested level archive", source_directory.error()));
        }
    }

    LevelVisualGeometryDiagnosticReport report;
    report.total_manifest_cells = static_cast<std::uint32_t>(manifest.terrain_cells.size());
    const std::size_t cell_cap =
        (max_cells == 0U || max_cells > manifest.terrain_cells.size())
            ? manifest.terrain_cells.size()
            : max_cells;
    report.geometry.terrain_cells.reserve(cell_cap);
    report.decoded_cell_indices.reserve(cell_cap);

    const std::uint32_t archive_depth = static_cast<std::uint32_t>(
        manifest.data_hog_source.hog_entries.size() +
        (manifest.terrain_cells.empty() ? 0U : 1U));
    for (std::size_t cell_index = 0U; cell_index < cell_cap; ++cell_index)
    {
        ++report.cells_attempted;
        const auto& cell = manifest.terrain_cells[cell_index];
        const std::string cell_context = "level cell " + std::to_string(cell_index);
        auto cell_entry = FindArchiveEntry(*source_directory, cell.data_hog_entry, limits);
        if (!cell_entry)
        {
            return std::unexpected(DecodeFailure(
                "unable to resolve " + cell_context, cell_entry.error()));
        }

        const auto cell_bytes = source_archive->payload(**cell_entry);
        auto cell_preflight = budget.ConsumeArchivePreflight(
            cell_bytes, impl_->config.maximum_nested_hog_bytes, "cell archive");
        if (!cell_preflight)
        {
            ++report.limit_skipped_cells;
            report.truncated_by_budget = true;
            continue;
        }

        auto cell_archive = archive::HogArchive::FromSpan(
            cell_bytes, impl_->config.maximum_nested_hog_bytes);
        if (!cell_archive)
        {
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "invalid " + cell_context + " archive: " + cell_archive.error()));
        }
        auto cell_directory = BuildArchiveDirectory(*cell_archive, limits);
        if (!cell_directory)
        {
            return std::unexpected(DecodeFailure(
                "unable to index " + cell_context, cell_directory.error()));
        }
        auto vum_entry = FindUniqueVum(*cell_directory);
        if (!vum_entry)
        {
            return std::unexpected(DecodeFailure(
                "unable to resolve " + cell_context + " visual geometry member",
                vum_entry.error()));
        }

        const auto vum_bytes = cell_archive->payload(**vum_entry);
        auto decoded = retail::DecodeVumVisualGeometry(
            vum_bytes, budget.ChildLimits(archive_depth));
        if (!decoded)
        {
            if (decoded.error().code == asset::DecodeErrorCode::UnsupportedVariant)
            {
                ++report.unsupported_variant_cells;
            }
            else if (decoded.error().code == asset::DecodeErrorCode::LimitExceeded)
            {
                ++report.limit_skipped_cells;
                report.truncated_by_budget = true;
            }
            else
            {
                ++report.malformed_cells;
            }
            continue;
        }

        auto committed = budget.CommitVisualGeometry(*decoded, vum_bytes.size());
        if (!committed)
        {
            if (committed.error().code == asset::DecodeErrorCode::LimitExceeded)
            {
                ++report.limit_skipped_cells;
                report.truncated_by_budget = true;
            }
            else
            {
                ++report.malformed_cells;
            }
            continue;
        }

        report.geometry.terrain_cells.push_back(std::move(*decoded));
        report.decoded_cell_indices.push_back(static_cast<std::uint32_t>(cell_index));
        ++report.decoded_cells;
    }

    if (cell_cap < manifest.terrain_cells.size())
    {
        report.limit_skipped_cells +=
            static_cast<std::uint32_t>(manifest.terrain_cells.size() - cell_cap);
        report.truncated_by_budget = true;
    }

    return report;
}

namespace
{
[[nodiscard]] ModelMemberDiscoveryLimits ModelInspectionLimits(
    const GameDataServiceConfig& config) noexcept
{
    ModelMemberDiscoveryLimits limits;
    const auto& decode = config.decode_limits;
    limits.maximum_total_read_bytes = std::min(limits.maximum_total_read_bytes, decode.maximum_input_bytes);
    limits.maximum_total_output_bytes = std::min(limits.maximum_total_output_bytes, decode.maximum_output_bytes);
    limits.maximum_total_items = std::min(limits.maximum_total_items, decode.maximum_items);
    limits.maximum_read_bytes_per_candidate =
        std::min(limits.maximum_read_bytes_per_candidate, decode.maximum_input_bytes);
    limits.maximum_hog_directory_bytes = config.maximum_data_hog_bytes;
    limits.maximum_nested_hog_bytes = config.maximum_nested_hog_bytes;
    limits.decoder_limits = decode;
    // Match the existing asset inventory policy. At the generic string
    // default use each format's ordinary ceiling. SKAS alone needs a larger
    // envelope, and TightenedDecoderLimits still clamps all other formats.
    // Non-default caller limits remain explicit, including smaller ones.
    if (decode.maximum_string_bytes == asset::DecodeLimits{}.maximum_string_bytes)
    {
        limits.decoder_limits->maximum_string_bytes =
            retail::DefaultSkasDecodeLimits().maximum_string_bytes;
    }
    return limits;
}
} // namespace

std::expected<MountedModelInventory, GameDataError> GameDataService::InspectLevelModels(
    const std::string_view level_code) const
{
    if (!impl_)
        return std::unexpected(Error(GameDataErrorCode::ForeignService,
            "game-data service has no mounted source"));
    auto normalized = NormalizeLevelCode(level_code);
    if (!normalized)
        return std::unexpected(normalized.error());
    const std::string root = "GAMEDATA/" + *normalized;
    if (!impl_->files.Contains(root + "/DATA.POP") && !impl_->files.Contains(root + "/DATA.HOG") &&
        !impl_->files.Contains(root + "/TEX.HOG") && !impl_->files.Contains(root + "/MAPTEX.HOG"))
        return std::unexpected(Error(GameDataErrorCode::MissingRequiredFile,
            "level is unavailable for model inspection"));
    auto inventory = InspectMountedModels(impl_->files, root, ModelInspectionLimits(impl_->config));
    if (!inventory)
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "unable to inspect mounted level model containers"));
    return *inventory;
}

ModelNameResult GameDataService::InspectModelNameCoverage() const
{
    if (!impl_)
        return std::unexpected(ModelNameError::Unavailable);
    return InspectMountedModelNames(impl_->files, ModelInspectionLimits(impl_->config));
}

ModelStreamResult GameDataService::InspectModelStreamCoverage() const
{
    if (!impl_)
        return std::unexpected(ModelCoverageError::Unavailable);
    return InspectMountedModelStreams(impl_->files, ModelInspectionLimits(impl_->config));
}

ModelArrayResult GameDataService::InspectModelArrayCoverage() const
{
    if (!impl_)
        return std::unexpected(ModelCoverageError::Unavailable);
    return InspectMountedModelArrays(impl_->files, ModelInspectionLimits(impl_->config));
}

std::expected<MountedModelInventory, GameDataError> GameDataService::InspectCommonModels() const
{
    if (!impl_)
        return std::unexpected(Error(GameDataErrorCode::ForeignService,
            "game-data service has no mounted source"));
    constexpr std::string_view prefix = "GAMEDATA/COMMON/";
    {
        const auto entries = impl_->files.ListFileEntries("GAMEDATA/COMMON", 4096U);
        if (!entries)
            return std::unexpected(Error(GameDataErrorCode::ReadFailed,
                "unable to enumerate common model scope"));
        if (!std::ranges::any_of(*entries, [prefix](const vfs::VfsFileEntry& entry) {
                return entry.game_path.starts_with(prefix) && entry.game_path.size() > prefix.size();
            }))
            return std::unexpected(Error(GameDataErrorCode::MissingRequiredFile,
                "common model scope is unavailable"));
    }
    const auto inventory = InspectMountedModels(
        impl_->files, "GAMEDATA/COMMON", ModelInspectionLimits(impl_->config));
    if (!inventory)
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "unable to inspect mounted common model containers"));
    return *inventory;
}

bool IsShortLevelAudioCue(const asset::MonoPcm16IR& clip) noexcept
{
    // At most 0.45 seconds. The sample-rate product fits in 64 bits.
    const auto rate = static_cast<std::uint64_t>(clip.sample_rate_hz);
    return !clip.samples.empty() && clip.samples.size() <= rate * 9U / 20U;
}

// One request owns the decoder results and the state of the last successfully
// completed window. No persistent cache or borrowed archive storage.
struct GameDataService::CueSearch
{
    static constexpr std::size_t kRetain = 8U;
    static constexpr std::size_t kLast = 128U;
    static_assert(kRetain < kDefaultMaximumLevelAudioClips &&
        kDefaultMaximumLevelAudioClips < kLast && kLast <= kHardMaximumLevelAudioClips);
    LevelAudioCues value;
    bool previews = false;
    std::uint32_t prior_examined = 0;
    std::uint32_t prior_eligible = 0;

    void Accept(asset::MonoPcm16IR&& pcm)
    {
        ++value.examined;
        const bool short_clip = IsShortLevelAudioCue(pcm);
        value.eligible += short_clip;
        if (previews)
        {
            if (short_clip && value.clips.size() < kDefaultMaximumLevelAudioClips)
                value.clips.push_back(std::move(pcm));
            return;
        }
        // Preserve the first eight clips in a small or all-long catalog.
        // Once a wider window has a candidate, only short clips can survive.
        if (value.examined > kRetain && value.eligible != 0U)
        {
            if (value.examined == kRetain + 1U || (short_clip && value.eligible == 1U))
                std::erase_if(value.clips, [](const auto& clip) { return !IsShortLevelAudioCue(clip); });
            if (!short_clip)
                return;
        }
        if (value.clips.size() < kRetain)
            value.clips.push_back(std::move(pcm));
    }

    [[nodiscard]] bool Widen(std::size_t& limit) noexcept
    {
        if (value.eligible >= 2U || limit == kLast)
            return false;
        prior_examined = value.examined;
        prior_eligible = value.eligible;
        limit = limit == kRetain ? kDefaultMaximumLevelAudioClips : kLast;
        return true;
    }

    void Rollback()
    {
        // Widening was permitted only with zero or one eligible predecessor.
        // Stable order means that prefix is still available even after a
        // successful extra decode followed by a malformed member.
        std::erase_if(value.clips, [](const auto& clip) { return !IsShortLevelAudioCue(clip); });
        value.clips.resize(prior_eligible);
        value.examined = prior_examined;
        value.eligible = prior_eligible;
        value.truncated = true;
        value.read_failed = true;
    }
};

std::expected<LevelAudioCues, GameDataError> GameDataService::LoadLevelAudioCues(
    const std::string_view level_code) const
{
    return DiscoverLevelAudio(level_code, false);
}

std::expected<LevelAudioCues, GameDataError> GameDataService::LoadLevelAudioPreviews(
    const std::string_view level_code) const
{
    return DiscoverLevelAudio(level_code, true);
}

std::expected<LevelAudioCues, GameDataError> GameDataService::DiscoverLevelAudio(
    const std::string_view level_code, const bool previews) const
{
    CueSearch search;
    search.previews = previews;
    const auto catalog = ScanLevelAudio(level_code, CueSearch::kRetain, &search);
    if (!catalog)
    {
        if (search.prior_examined == 0U)
            return std::unexpected(catalog.error());
        search.Rollback();
    }
    else
        search.value.truncated = catalog->truncated_by_max_clips;
    return std::move(search.value);
}

std::expected<LevelAudioCatalogIR, GameDataError> GameDataService::LoadLevelAudioClips(
    const std::string_view level_code, const std::size_t max_clips) const
{
    return ScanLevelAudio(level_code, max_clips, nullptr);
}

std::expected<LevelAudioIndex, GameDataError> GameDataService::IndexLevelAudio(
    const std::string_view level_code, const std::size_t max_clips) const
{
    LevelAudioIndex index;
    auto scan = ScanLevelAudio(level_code, max_clips, nullptr, &index);
    if (!scan)
        return std::unexpected(scan.error());
    index.source_ = impl_->source_identity;
    return index;
}

std::expected<asset::MonoPcm16IR, GameDataError> GameDataService::LoadIndexedLevelAudio(
    const LevelAudioIndex& index, const std::size_t ordinal) const
{
    if (!impl_ || index.source_.lock() != impl_->source_identity)
        return std::unexpected(Error(GameDataErrorCode::ForeignService,
            "audio index belongs to a different source"));
    if (ordinal >= index.clips_.size())
        return std::unexpected(Error(GameDataErrorCode::InvalidConfiguration,
            "audio selection is outside the index"));
    const auto& clip = index.clips_[ordinal];
    auto limits = impl_->config.decode_limits;
    if (clip.bytes > kMaximumVagPreflightBytes || clip.bytes > limits.maximum_input_bytes ||
        clip.bytes > limits.maximum_scratch_bytes || clip.depth > limits.maximum_nesting_depth ||
        (clip.depth == 0U && clip.bytes > impl_->config.maximum_data_hog_bytes))
        return std::unexpected(DecodeFailure("unable to read indexed level audio",
            AssetError(asset::DecodeErrorCode::LimitExceeded, "selected clip exceeds the read limit")));
    limits.maximum_nesting_depth -= clip.depth;
    limits.maximum_scratch_bytes -= clip.bytes;
    std::vector<std::byte> bytes(static_cast<std::size_t>(clip.bytes));
    if (!impl_->files.ReadRange(clip.path, clip.offset, bytes))
        return std::unexpected(Error(GameDataErrorCode::ReadFailed, "unable to read selected audio"));
    auto pcm = retail::DecodeVagAdpcm(bytes, limits);
    if (!pcm)
        return std::unexpected(DecodeFailure("unable to decode selected audio", std::move(pcm.error())));
    return std::move(*pcm);
}

std::expected<LevelAudioCatalogIR, GameDataError> GameDataService::ScanLevelAudio(
    const std::string_view level_code, std::size_t max_clips, CueSearch* const search,
    LevelAudioIndex* const index) const
{
    if (!impl_)
    {
        return std::unexpected(Error(GameDataErrorCode::ForeignService,
            "game-data service has no mounted source"));
    }
    if (max_clips == 0U || max_clips > kHardMaximumLevelAudioClips)
    {
        return std::unexpected(Error(GameDataErrorCode::InvalidConfiguration,
            "level audio clip limit must be between 1 and 512"));
    }

    auto normalized_level = NormalizeLevelCode(level_code);
    if (!normalized_level)
        return std::unexpected(normalized_level.error());

    const std::string level_root = "GAMEDATA/" + *normalized_level;
    const std::string level_prefix = level_root + "/";
    // Index and eager scans share one listing limit so a level that the eager
    // catalog can open never fails to index on listing size alone. Index mode
    // still charges each listed entry to the scratch budget below.
    auto entries = impl_->files.ListFileEntries(level_root, vfs::kDefaultMaximumListEntries);
    if (!entries)
    {
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "unable to enumerate level audio files"));
    }
    const bool has_level_files = std::ranges::any_of(*entries,
        [&level_prefix](const vfs::VfsFileEntry& entry) {
            return entry.game_path.starts_with(level_prefix) &&
                   entry.game_path.size() > level_prefix.size();
        });
    if (!has_level_files)
    {
        return std::unexpected(Error(GameDataErrorCode::MissingRequiredFile,
            "level directory is unavailable: " + *normalized_level));
    }

    const asset::DecodeLimits limits = impl_->config.decode_limits;
    std::uint64_t total_input_bytes = 0U;
    std::uint64_t total_output_bytes = index ? sizeof(LevelAudioIndex) : sizeof(LevelAudioCatalogIR);
    std::uint64_t total_items = 0U;
    if (total_output_bytes > limits.maximum_output_bytes)
    {
        return std::unexpected(DecodeFailure("unable to initialize level audio load",
            AssetError(asset::DecodeErrorCode::LimitExceeded,
                "level audio catalog exceeds the shared output limit")));
    }

    const auto consume_input = [&](const std::uint64_t bytes,
                                   const std::string_view description)
        -> std::expected<void, GameDataError> {
        std::uint64_t next_input = 0U;
        if (!Add(total_input_bytes, bytes, next_input))
        {
            return std::unexpected(DecodeFailure("unable to load level audio clips",
                AssetError(asset::DecodeErrorCode::Overflow,
                    std::string(description) + " input size overflows")));
        }
        if (next_input > limits.maximum_input_bytes)
        {
            return std::unexpected(DecodeFailure("unable to load level audio clips",
                AssetError(asset::DecodeErrorCode::LimitExceeded,
                    std::string(description) + " exceeds the shared input limit")));
        }
        total_input_bytes = next_input;
        return {};
    };

    const auto consume_items = [&](const std::uint64_t items,
                                   const std::string_view description)
        -> std::expected<void, GameDataError> {
        std::uint64_t next_items = 0U;
        if (!Add(total_items, items, next_items))
        {
            return std::unexpected(DecodeFailure("unable to load level audio clips",
                AssetError(asset::DecodeErrorCode::Overflow,
                    std::string(description) + " item count overflows")));
        }
        if (next_items > limits.maximum_items)
        {
            return std::unexpected(DecodeFailure("unable to load level audio clips",
                AssetError(asset::DecodeErrorCode::LimitExceeded,
                    std::string(description) + " exceeds the shared item limit")));
        }
        total_items = next_items;
        return {};
    };

    // Existing lookahead stops on its first candidate. Indexing walks the
    // same sorted sequence, stopping on the first candidate beyond capacity.
    const auto found_clip = [&](const vfs::VfsFileEntry& file, const std::uint64_t offset,
                                const std::uint64_t bytes, const std::uint32_t depth,
                                const std::size_t name_size) -> std::expected<bool, GameDataError> {
        if (!index)
            return true;
        if (index->clips_.size() == max_clips)
        {
            index->truncated_ = true;
            return true;
        }
        if (offset > file.byte_size || bytes > file.byte_size - offset)
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "indexed audio range is outside its source"));
        const auto cost = sizeof(LevelAudioIndex::Clip) + file.game_path.size();
        if (name_size > limits.maximum_string_bytes || file.game_path.size() > limits.maximum_string_bytes ||
            cost > limits.maximum_output_bytes - total_output_bytes)
            return std::unexpected(DecodeFailure("unable to index level audio",
                AssetError(asset::DecodeErrorCode::LimitExceeded, "audio index exceeds the output limit")));
        total_output_bytes += cost;
        index->clips_.push_back({file.game_path, offset, bytes, depth});
        return false;
    };

    const auto preflight_span_hog_items = [&](const std::span<const std::byte> bytes,
                                              const std::string_view description)
        -> std::expected<void, GameDataError> {
        if (bytes.size() < 0x14U + sizeof(std::uint32_t))
            return {};
        return consume_items(ReadU32(bytes, 4U), description);
    };

    std::uint64_t directory_budget = limits.maximum_scratch_bytes;
    if (index)
    {
        for (const auto& entry : *entries)
        {
            const auto bytes = sizeof(vfs::VfsFileEntry) + entry.game_path.size();
            if (bytes > directory_budget)
                return std::unexpected(DecodeFailure("unable to index level audio",
                    AssetError(asset::DecodeErrorCode::LimitExceeded, "audio listing exceeds scratch limit")));
            directory_budget -= bytes;
        }
    }
    const auto preflight_vfs_hog_header = [&](const std::string_view game_path,
                                              const std::uint64_t offset,
                                              const std::uint64_t size,
                                              const std::uint64_t max_directory_bytes,
                                              const std::string_view description)
        -> std::expected<void, GameDataError> {
        if (size < 0x14U + sizeof(std::uint32_t))
            return {};
        std::array<std::byte, 0x14U> header{};
        if (index)
        {
            if (auto paid = consume_input(header.size(), description); !paid)
                return paid;
        }
        if (!impl_->files.ReadRange(game_path, offset, header))
        {
            return std::unexpected(Error(GameDataErrorCode::ReadFailed,
                "unable to read level audio archive"));
        }
        const std::uint32_t data_offset = ReadU32(header, 0x10U);
        if (index && data_offset <= size)
        {
            // Conservative bound for the input directory, normalized names,
            // sorted entries and parser tables. Charge all visited directories.
            const auto count = static_cast<std::uint64_t>(ReadU32(header, 4U));
            const auto scratch = 4ULL * data_offset + count *
                (sizeof(archive::HogEntry) + sizeof(SortedArchiveEntries::value_type) + 64U);
            if (scratch > directory_budget || data_offset > limits.maximum_input_bytes - total_input_bytes)
                return std::unexpected(DecodeFailure("unable to index level audio",
                    AssetError(asset::DecodeErrorCode::LimitExceeded, "audio directory exceeds the read budget")));
            directory_budget -= scratch;
        }
        if (data_offset <= size && data_offset > max_directory_bytes)
        {
            return std::unexpected(DecodeFailure("unable to load level audio archive",
                AssetError(asset::DecodeErrorCode::LimitExceeded,
                    std::string(description) + " exceeds the configured byte limit")));
        }
        return consume_items(ReadU32(header, 4U), description);
    };

    const auto probe_top_level_hog_for_vag = [&](const vfs::VfsFileEntry& entry)
        -> std::expected<bool, GameDataError> {
        if (index && entry.byte_size > impl_->config.maximum_data_hog_bytes)
            return std::unexpected(DecodeFailure("unable to index level audio",
                AssetError(asset::DecodeErrorCode::LimitExceeded, "audio archive exceeds size limit")));
        if (limits.maximum_nesting_depth < 1U)
        {
            return std::unexpected(DecodeFailure("unable to load level audio archive",
                AssetError(asset::DecodeErrorCode::LimitExceeded,
                    "level audio archive exceeds the nesting-depth limit")));
        }
        auto header_ok = preflight_vfs_hog_header(entry.game_path, 0U, entry.byte_size,
            impl_->config.maximum_data_hog_bytes, "level audio archive directory");
        if (!header_ok)
            return std::unexpected(header_ok.error());

        struct VfsReadContext
        {
            const vfs::VirtualFileSystem* files = nullptr;
            std::string_view game_path;
            bool read_failed = false;
            std::uint64_t* consumed = nullptr;
            std::uint64_t ceiling = 0U;
            bool limited = false;
        };
        VfsReadContext context{
            .files = &impl_->files,
            .game_path = entry.game_path,
            .read_failed = false,
            .consumed = index ? &total_input_bytes : nullptr,
            .ceiling = limits.maximum_input_bytes,
        };
        const archive::HogReadSource read_source{
            .size = entry.byte_size,
            .context = &context,
            .read_exact = [](void* raw_context, const std::uint64_t offset,
                             const std::span<std::byte> output)
                -> std::expected<void, std::string> {
                auto* ctx = static_cast<VfsReadContext*>(raw_context);
                if (ctx == nullptr || ctx->files == nullptr)
                    return std::unexpected("audio archive read context is unavailable");
                if (ctx->consumed)
                {
                    if (output.size() > ctx->ceiling - *ctx->consumed)
                    {
                        ctx->limited = true;
                        return std::unexpected("audio index input limit");
                    }
                    *ctx->consumed += output.size();
                }
                auto read = ctx->files->ReadRange(ctx->game_path, offset, output);
                if (!read)
                    ctx->read_failed = true;
                return read;
            },
        };

        auto hog_index = archive::HogIndex::Open(read_source);
        if (!hog_index)
        {
            if (context.limited)
                return std::unexpected(DecodeFailure("unable to index level audio",
                    AssetError(asset::DecodeErrorCode::LimitExceeded, "audio directory input limit")));
            if (context.read_failed)
            {
                return std::unexpected(Error(GameDataErrorCode::ReadFailed,
                    "unable to read level audio archive"));
            }
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "invalid level audio archive: " + hog_index.error()));
        }
        auto sorted_entries = BuildSortedHogEntries(hog_index->entries(), limits);
        if (!sorted_entries)
        {
            return std::unexpected(DecodeFailure(
                "unable to index level audio archive", sorted_entries.error()));
        }

        for (const auto& [entry_name, hog_entry] : *sorted_entries)
        {
            if (entry_name.ends_with(".VAG"))
            {
                const auto found = found_clip(entry, hog_entry->offset, hog_entry->size, 1U,
                    entry.game_path.size() - level_prefix.size() + 1U + entry_name.size());
                if (!found || *found)
                    return found;
                continue;
            }
            if (!entry_name.ends_with(".HOG"))
                continue;

            if (limits.maximum_nesting_depth < 2U)
            {
                return std::unexpected(DecodeFailure(
                    "unable to load nested level audio archive",
                    AssetError(asset::DecodeErrorCode::LimitExceeded,
                        "nested level audio archive exceeds the nesting-depth limit")));
            }
            if (hog_entry->size > impl_->config.maximum_nested_hog_bytes)
            {
                return std::unexpected(DecodeFailure(
                    "unable to load nested level audio archive",
                    AssetError(asset::DecodeErrorCode::LimitExceeded,
                        "nested level audio archive exceeds the configured nested-HOG byte limit")));
            }
            auto nested_header_ok = preflight_vfs_hog_header(entry.game_path, hog_entry->offset,
                hog_entry->size, impl_->config.maximum_nested_hog_bytes,
                "nested level audio archive directory");
            if (!nested_header_ok)
                return std::unexpected(nested_header_ok.error());

            context.read_failed = false;
            auto nested_index = archive::HogIndex::OpenRange(read_source,
                archive::HogFileRange{.offset = hog_entry->offset, .size = hog_entry->size},
                impl_->config.maximum_nested_hog_bytes);
            if (!nested_index)
            {
                if (context.limited)
                    return std::unexpected(DecodeFailure("unable to index nested level audio",
                        AssetError(asset::DecodeErrorCode::LimitExceeded, "audio directory input limit")));
                if (context.read_failed)
                {
                    return std::unexpected(Error(GameDataErrorCode::ReadFailed,
                        "unable to read nested level audio archive"));
                }
                return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                    "invalid nested level audio archive: " + nested_index.error()));
            }
            auto nested_entries = BuildSortedHogEntries(nested_index->entries(), limits);
            if (!nested_entries)
            {
                return std::unexpected(DecodeFailure(
                    "unable to index nested level audio archive", nested_entries.error()));
            }
            for (const auto& [nested_name, nested_entry] : *nested_entries)
            {
                if (nested_name.ends_with(".VAG"))
                {
                    std::uint64_t offset = 0U;
                    if (!Add(hog_entry->offset, nested_entry->offset, offset))
                        return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                            "nested audio offset overflow"));
                    const auto found = found_clip(entry, offset, nested_entry->size, 2U,
                        entry.game_path.size() - level_prefix.size() + 2U +
                        entry_name.size() + nested_name.size());
                    if (!found || *found)
                        return found;
                }
            }
        }
        return false;
    };

    const auto probe_span_nested_hog_for_vag = [&](const std::span<const std::byte> nested_bytes)
        -> std::expected<bool, GameDataError> {
        if (limits.maximum_nesting_depth < 2U)
        {
            return std::unexpected(DecodeFailure(
                "unable to load nested level audio archive",
                AssetError(asset::DecodeErrorCode::LimitExceeded,
                    "nested level audio archive exceeds the nesting-depth limit")));
        }
        auto nested_size = ValidateNestedArchiveSize(nested_bytes,
            impl_->config.maximum_nested_hog_bytes, "nested level audio archive");
        if (!nested_size)
        {
            return std::unexpected(DecodeFailure(
                "unable to load nested level audio archive", nested_size.error()));
        }
        auto nested_items = preflight_span_hog_items(
            nested_bytes, "nested level audio archive directory");
        if (!nested_items)
            return std::unexpected(nested_items.error());

        struct SpanReadContext
        {
            std::span<const std::byte> bytes;
        };
        SpanReadContext context{.bytes = nested_bytes};
        const archive::HogReadSource read_source{
            .size = nested_bytes.size(),
            .context = &context,
            .read_exact = [](void* raw_context, const std::uint64_t offset,
                             const std::span<std::byte> output)
                -> std::expected<void, std::string> {
                const auto* ctx = static_cast<const SpanReadContext*>(raw_context);
                if (ctx == nullptr || offset > ctx->bytes.size() ||
                    output.size() > ctx->bytes.size() - offset)
                    return std::unexpected("nested archive range extends past span");
                std::ranges::copy(
                    ctx->bytes.subspan(static_cast<std::size_t>(offset), output.size()),
                    output.begin());
                return {};
            },
        };
        auto nested_index = archive::HogIndex::OpenRange(read_source,
            archive::HogFileRange{.offset = 0U, .size = nested_bytes.size()},
            impl_->config.maximum_nested_hog_bytes);
        if (!nested_index)
        {
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "invalid nested level audio archive: " + nested_index.error()));
        }
        auto nested_entries = BuildSortedHogEntries(nested_index->entries(), limits);
        if (!nested_entries)
        {
            return std::unexpected(DecodeFailure(
                "unable to index nested level audio archive", nested_entries.error()));
        }
        for (const auto& [nested_name, nested_entry] : *nested_entries)
        {
            (void)nested_entry;
            if (nested_name.ends_with(".VAG"))
                return true;
        }
        return false;
    };

    LevelAudioCatalogIR result;
    const auto decode_vag_clip = [&](const std::span<const std::byte> vag_bytes,
                                     std::string member_name,
                                     const std::uint32_t container_depth)
        -> std::expected<void, GameDataError> {
        if (member_name.size() > limits.maximum_string_bytes)
        {
            return std::unexpected(DecodeFailure("unable to load level audio clip",
                AssetError(asset::DecodeErrorCode::LimitExceeded,
                    "level audio clip name exceeds the decoder string limit")));
        }
        const std::uint64_t remaining_input = limits.maximum_input_bytes - total_input_bytes;
        const std::uint64_t remaining_output = limits.maximum_output_bytes - total_output_bytes;
        const std::uint64_t remaining_items = limits.maximum_items - total_items;

        asset::DecodeLimits child_limits = limits;
        child_limits.maximum_input_bytes = remaining_input;
        child_limits.maximum_output_bytes = remaining_output;
        child_limits.maximum_items = remaining_items;
        child_limits.maximum_nesting_depth = container_depth > limits.maximum_nesting_depth
            ? 0U
            : limits.maximum_nesting_depth - container_depth;

        auto pcm = retail::DecodeVagAdpcm(vag_bytes, child_limits);
        if (!pcm)
        {
            return std::unexpected(DecodeFailure(
                "unable to decode level audio clip", std::move(pcm.error())));
        }
        if (search)
            ++search->value.decoded;

        auto input_ok = consume_input(vag_bytes.size(), "level audio clip");
        if (!input_ok)
            return std::unexpected(input_ok.error());

        std::uint64_t clip_items = 0U;
        if (!Add(1U, pcm->source_frames.size(), clip_items))
        {
            return std::unexpected(DecodeFailure("unable to commit level audio clip",
                AssetError(asset::DecodeErrorCode::Overflow,
                    "level audio clip item count overflows")));
        }
        auto items_ok = consume_items(clip_items, "level audio clip");
        if (!items_ok)
            return std::unexpected(items_ok.error());

        std::uint64_t sample_bytes = 0U;
        std::uint64_t frame_bytes = 0U;
        std::uint64_t clip_output_bytes = sizeof(LevelAudioClipEntry);
        std::uint64_t next_output = 0U;
        if (!Multiply(pcm->samples.size(), sizeof(std::int16_t), sample_bytes) ||
            !Multiply(pcm->source_frames.size(), sizeof(asset::AudioSourceFrameIR),
                frame_bytes) ||
            !Add(clip_output_bytes, member_name.size(), clip_output_bytes) ||
            !Add(clip_output_bytes, sample_bytes, clip_output_bytes) ||
            !Add(clip_output_bytes, frame_bytes, clip_output_bytes) ||
            !Add(total_output_bytes, clip_output_bytes, next_output))
        {
            return std::unexpected(DecodeFailure("unable to commit level audio clip",
                AssetError(asset::DecodeErrorCode::Overflow,
                    "level audio clip output size overflows")));
        }
        if (next_output > limits.maximum_output_bytes)
        {
            return std::unexpected(DecodeFailure("unable to commit level audio clip",
                AssetError(asset::DecodeErrorCode::LimitExceeded,
                    "level audio clips exceed the shared output limit")));
        }

        total_output_bytes = next_output;
        if (search)
        {
            search->Accept(std::move(*pcm));
            return {};
        }
        result.clips.push_back(LevelAudioClipEntry{
            .normalized_member_name = std::move(member_name),
            .pcm = std::move(*pcm),
        });
        return {};
    };

    const auto at_limit = [&]() noexcept {
        return (search ? search->value.examined : result.clips.size()) == max_clips;
    };
    const auto audio_archive = [](const std::string_view path) noexcept {
        return path.ends_with(".HOG") && path != "TEX.HOG" &&
            path != "MAPTEX.HOG" && path != "NPCTEX.HOG";
    };
    using Tail = std::span<const SortedArchiveEntries::value_type>;
    // Probe only the unvisited suffix. A capped catalog has to establish
    // truncation (or a probe error) even when the caller needs no more PCM.
    const auto more_clips = [&](const std::size_t first_file,
                                const archive::HogArchive* parent, const Tail members)
        -> std::expected<bool, GameDataError> {
        if (parent)
        {
            for (const auto& [name, member] : members)
            {
                if (name.ends_with(".VAG"))
                    return true;
                if (!name.ends_with(".HOG"))
                    continue;
                const auto more = probe_span_nested_hog_for_vag(parent->payload(*member));
                if (!more || *more)
                    return more;
            }
        }
        for (std::size_t i = first_file; i < entries->size(); ++i)
        {
            const auto& entry = (*entries)[i];
            if (!entry.game_path.starts_with(level_prefix) ||
                entry.game_path.size() <= level_prefix.size())
                continue;
            if (auto item = consume_items(1U, "level audio directory entry"); !item)
                return std::unexpected(item.error());
            const auto path = std::string_view{entry.game_path}.substr(level_prefix.size());
            if (path.ends_with(".VAG"))
            {
                const auto found = found_clip(entry, 0U, entry.byte_size, 0U, path.size());
                if (!found || *found)
                    return found;
                continue;
            }
            if (!audio_archive(path))
                continue;
            const auto more = probe_top_level_hog_for_vag(entry);
            if (!more || *more)
                return more;
        }
        return false;
    };
    if (index)
    {
        const auto indexed = more_clips(0U, nullptr, {});
        if (!indexed)
            return std::unexpected(indexed.error());
        return result;
    }

    const auto finish_window = [&](const std::size_t first_file,
                                   const archive::HogArchive* parent, const Tail members)
        -> std::expected<bool, GameDataError> {
        // Lookahead has its own item charges. On expansion the main walk
        // now visits and charges those exact directory entries in order.
        // Never refund any actual decode, archive or path work in the prefix.
        const auto before_probe = total_items;
        const auto more = more_clips(first_file, parent, members);
        if (!more)
            return std::unexpected(more.error());
        if (*more && search && search->Widen(max_clips))
        {
            total_items = before_probe;
            return false;
        }
        result.truncated_by_max_clips = *more;
        return true;
    };

    for (std::size_t file = 0; file < entries->size(); ++file)
    {
        if (at_limit())
        {
            const auto done = finish_window(file, nullptr, {});
            if (!done)
                return std::unexpected(done.error());
            if (*done)
                return result;
        }
        const auto& entry = (*entries)[file];
        if (!entry.game_path.starts_with(level_prefix) ||
            entry.game_path.size() <= level_prefix.size())
            continue;
        auto entry_item_ok = consume_items(1U, "level audio directory entry");
        if (!entry_item_ok)
            return std::unexpected(entry_item_ok.error());
        const std::string relative_path = entry.game_path.substr(level_prefix.size());

        if (relative_path.ends_with(".VAG"))
        {
            const std::uint64_t remaining_input =
                limits.maximum_input_bytes - total_input_bytes;
            const std::uint64_t vag_read_cap = std::min({
                impl_->config.maximum_data_hog_bytes,
                remaining_input,
                kMaximumVagPreflightBytes,
            });
            if (entry.byte_size > vag_read_cap)
            {
                return std::unexpected(DecodeFailure("unable to load level audio clip",
                    AssetError(asset::DecodeErrorCode::LimitExceeded,
                        "level audio clip exceeds the input limit")));
            }
            auto vag_bytes = impl_->files.Read(entry.game_path, vag_read_cap);
            if (!vag_bytes)
            {
                return std::unexpected(Error(GameDataErrorCode::ReadFailed,
                    "unable to read level audio clip"));
            }
            auto decoded = decode_vag_clip(*vag_bytes, relative_path, 0U);
            if (!decoded)
                return std::unexpected(decoded.error());
            continue;
        }

        if (!audio_archive(relative_path))
            continue;

        if (limits.maximum_nesting_depth < 1U)
        {
            return std::unexpected(DecodeFailure("unable to load level audio archive",
                AssetError(asset::DecodeErrorCode::LimitExceeded,
                    "level audio archive exceeds the nesting-depth limit")));
        }

        if (entry.byte_size > impl_->config.maximum_data_hog_bytes)
        {
            return std::unexpected(Error(GameDataErrorCode::ReadFailed,
                "unable to read level audio archive"));
        }
        const std::uint64_t remaining_input = limits.maximum_input_bytes - total_input_bytes;
        if (entry.byte_size > remaining_input)
        {
            return std::unexpected(DecodeFailure("unable to load level audio archive",
                AssetError(asset::DecodeErrorCode::LimitExceeded,
                    "level audio archive exceeds the shared input limit")));
        }
        auto hog_bytes = impl_->files.Read(
            entry.game_path, std::min(impl_->config.maximum_data_hog_bytes, remaining_input));
        if (!hog_bytes)
        {
            return std::unexpected(Error(GameDataErrorCode::ReadFailed,
                "unable to read level audio archive"));
        }
        auto hog_input = consume_input(hog_bytes->size(), "level audio archive");
        if (!hog_input)
            return std::unexpected(hog_input.error());
        auto hog_items = preflight_span_hog_items(*hog_bytes, "level audio archive directory");
        if (!hog_items)
            return std::unexpected(hog_items.error());

        auto hog = archive::HogArchive::FromBytes(std::move(*hog_bytes));
        if (!hog)
        {
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "invalid level audio archive: " + hog.error()));
        }
        auto sorted_entries = BuildSortedHogEntries(hog->entries(), limits);
        if (!sorted_entries)
        {
            return std::unexpected(DecodeFailure(
                "unable to index level audio archive", sorted_entries.error()));
        }

        for (std::size_t i = 0; i < sorted_entries->size(); ++i)
        {
            if (at_limit())
            {
                const auto done = finish_window(file + 1U, &*hog, Tail{*sorted_entries}.subspan(i));
                if (!done)
                    return std::unexpected(done.error());
                if (*done)
                    return result;
            }
            const auto& [entry_name, hog_entry] = (*sorted_entries)[i];
            if (entry_name.ends_with(".VAG"))
            {
                auto decoded = decode_vag_clip(
                    hog->payload(*hog_entry), relative_path + "/" + entry_name, 1U);
                if (!decoded)
                    return std::unexpected(decoded.error());
                continue;
            }
            if (!entry_name.ends_with(".HOG"))
                continue;

            const auto nested_bytes = hog->payload(*hog_entry);

            if (limits.maximum_nesting_depth < 2U)
            {
                return std::unexpected(DecodeFailure(
                    "unable to load nested level audio archive",
                    AssetError(asset::DecodeErrorCode::LimitExceeded,
                        "nested level audio archive exceeds the nesting-depth limit")));
            }
            auto nested_size = ValidateNestedArchiveSize(nested_bytes,
                impl_->config.maximum_nested_hog_bytes, "nested level audio archive");
            if (!nested_size)
            {
                return std::unexpected(DecodeFailure(
                    "unable to load nested level audio archive", nested_size.error()));
            }
            auto nested_input = consume_input(
                nested_bytes.size(), "nested level audio archive");
            if (!nested_input)
                return std::unexpected(nested_input.error());
            auto nested_items = preflight_span_hog_items(
                nested_bytes, "nested level audio archive directory");
            if (!nested_items)
                return std::unexpected(nested_items.error());

            auto nested_hog = archive::HogArchive::FromSpan(
                nested_bytes, impl_->config.maximum_nested_hog_bytes);
            if (!nested_hog)
            {
                return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                    "invalid nested level audio archive: " + nested_hog.error()));
            }
            auto nested_entries = BuildSortedHogEntries(nested_hog->entries(), limits);
            if (!nested_entries)
            {
                return std::unexpected(DecodeFailure(
                    "unable to index nested level audio archive", nested_entries.error()));
            }

            for (const auto& [nested_name, nested_entry] : *nested_entries)
            {
                if (!nested_name.ends_with(".VAG"))
                    continue;
                // The next VAG itself proves the previous window truncated.
                if (at_limit() && (!search || !search->Widen(max_clips)))
                {
                    result.truncated_by_max_clips = true;
                    return result;
                }
                auto decoded = decode_vag_clip(nested_hog->payload(*nested_entry),
                    relative_path + "/" + entry_name + "/" + nested_name, 2U);
                if (!decoded)
                    return std::unexpected(decoded.error());
            }
        }
    }

    return result;
}

std::expected<LoadedSkinnedActorBundle, GameDataError> GameDataService::LoadSkinnedActorBundle(
    const std::string_view level_code, const std::string_view model_stem,
    const std::uint32_t agent_variant_index, const ActorClipSource clip_source) const
{
    if (!impl_)
    {
        return std::unexpected(Error(GameDataErrorCode::ForeignService,
            "game-data service has no mounted source"));
    }

    auto normalized_level = NormalizeLevelCode(level_code);
    if (!normalized_level)
        return std::unexpected(normalized_level.error());

    // Use the complete starting outfits for both automatic creation bodies.
    // Named actors and other bodies retain the shared catalog.
    const auto body = UnpackAgentBodyVariant(agent_variant_index);
    const auto head = UnpackAgentHeadVariant(agent_variant_index);
    if (model_stem.empty() && body <= 1U && head < kMaxAgentHeadVariants &&
        agent_variant_index == PackAgentVariant(body, head))
    {
        const auto preset = body == 0U ? "MALE" : "FEMALE";
        auto actor = impl_->LoadActorFromScopes(
            *normalized_level, model_stem, agent_variant_index, preset, clip_source);
        if (actor || actor.error().code != GameDataErrorCode::MissingRequiredFile)
            return actor;
    }
    return impl_->LoadActorFromScopes(
        *normalized_level, model_stem, agent_variant_index, {}, clip_source);
}

std::expected<LoadedSkinnedActorBundle, GameDataError> GameDataService::Impl::LoadActorFromScopes(
    const std::string& level, const std::string_view model_stem,
    const std::uint32_t agent_variant_index, const std::string_view creation_preset,
    const ActorClipSource clip_source,
    const CustomAgentAssemblyOverrides* const custom_overrides) const
{
    constexpr std::uint32_t kMaxHogDepth = 3U;
    constexpr std::size_t kMaxScopeFiles = 8192U;
    constexpr std::size_t kMaxIndexedMembers = 32768U;
    constexpr std::uint64_t kMaxMemberReadBytes = 16ULL * 1024ULL * 1024ULL;
    constexpr std::size_t kMaxActorParts = 32U;
    constexpr std::size_t kMaxActorVertices = 65536U;
    constexpr std::size_t kMaxActorTriangles = 131072U;
    constexpr std::size_t kMaxActorClips = 8U;
    constexpr std::size_t kMaxActorPartTextures = 24U;

    auto to_upper_ascii = [](const std::string_view s) {
        std::string out;
        out.reserve(s.size());
        for (const char ch : s)
        {
            if (ch >= 'a' && ch <= 'z')
                out.push_back(static_cast<char>(ch - 'a' + 'A'));
            else
                out.push_back(ch);
        }
        return out;
    };
    auto extract_stem_and_ext = [&](const std::string_view raw_path,
                                    std::string& out_stem,
                                    std::string& out_ext) {
        std::string upper = to_upper_ascii(raw_path);
        const std::size_t slash = upper.find_last_of("/\\");
        if (slash != std::string::npos)
            upper.erase(0U, slash + 1U);
        const std::size_t dot = upper.rfind('.');
        if (dot == std::string::npos || dot == 0U)
        {
            out_stem = std::move(upper);
            out_ext.clear();
        }
        else
        {
            out_stem = upper.substr(0U, dot);
            out_ext = upper.substr(dot);
        }
    };

    struct MemberRef final
    {
        std::string vfs_path;
        std::uint64_t offset = 0U;
        std::uint64_t size = 0U;
        std::string stem;
        std::string ext;
        bool from_shared_scope = false;
    };

    struct VfsReadContext final
    {
        const vfs::VirtualFileSystem* files = nullptr;
        std::string path;
    };
    auto read_exact_cb = [](void* ctx, const std::uint64_t off,
                            const std::span<std::byte> out) -> std::expected<void, std::string> {
        const auto& c = *static_cast<const VfsReadContext*>(ctx);
        return c.files->ReadRange(c.path, off, out);
    };

    std::vector<MemberRef> skl_refs;
    std::vector<MemberRef> skm_refs;
    std::vector<MemberRef> skel_refs;
    std::vector<MemberRef> bon_refs;
    std::vector<MemberRef> tdx_refs;
    std::vector<MemberRef> ska_refs;
    std::unordered_map<std::string, std::size_t> skm_by_stem;
    std::unordered_map<std::string, std::size_t> skel_by_stem;
    std::unordered_map<std::string, std::size_t> bon_by_stem;
    std::unordered_map<std::string, std::size_t> tdx_by_stem;
    std::size_t total_indexed = 0U;

    bool reading_creation = !creation_preset.empty();
    auto record_member = [&](const std::string& vfs_path, const std::uint64_t off,
                             const std::uint64_t sz, const std::string_view member_name,
                             const bool from_shared_scope) {
        if (total_indexed >= kMaxIndexedMembers || sz == 0U || sz > kMaxMemberReadBytes)
            return;
        std::string stem;
        std::string ext;
        extract_stem_and_ext(member_name, stem, ext);
        if (stem.empty())
            return;
        if (!creation_preset.empty())
        {
            // The turntable may use a dedicated idle. Keep it out of gameplay
            // and never fill missing creation parts from a level member.
            if (reading_creation && ext == ".SKA" &&
                (clip_source != ActorClipSource::CreationPreview || !stem.ends_with("IDLE")))
                return;
            if (!reading_creation && ext != ".SKA")
                return;
            if (ext == ".SKL" && (stem != creation_preset || vfs_path != member_name))
                return;
            if (ext == ".SKEL" && stem != creation_preset)
                return;
        }
        if (ext == ".SKL")
        {
            skl_refs.push_back(MemberRef{
                vfs_path, off, sz, std::move(stem), std::move(ext), from_shared_scope});
            ++total_indexed;
        }
        else if (ext == ".SKM")
        {
            const std::size_t idx = skm_refs.size();
            skm_by_stem.try_emplace(stem, idx);
            skm_refs.push_back(MemberRef{
                vfs_path, off, sz, std::move(stem), std::move(ext), from_shared_scope});
            ++total_indexed;
        }
        else if (ext == ".SKEL")
        {
            const std::size_t idx = skel_refs.size();
            skel_by_stem.try_emplace(stem, idx);
            skel_refs.push_back(MemberRef{
                vfs_path, off, sz, std::move(stem), std::move(ext), from_shared_scope});
            ++total_indexed;
        }
        else if (ext == ".BON")
        {
            const std::size_t idx = bon_refs.size();
            bon_by_stem.try_emplace(stem, idx);
            bon_refs.push_back(MemberRef{
                vfs_path, off, sz, std::move(stem), std::move(ext), from_shared_scope});
            ++total_indexed;
        }
        else if (ext == ".TDX")
        {
            const std::size_t idx = tdx_refs.size();
            tdx_by_stem.try_emplace(stem, idx);
            tdx_refs.push_back(MemberRef{
                vfs_path, off, sz, std::move(stem), std::move(ext), from_shared_scope});
            ++total_indexed;
        }
        else if (ext == ".SKA")
        {
            ska_refs.push_back(MemberRef{
                vfs_path, off, sz, std::move(stem), std::move(ext), from_shared_scope});
            ++total_indexed;
        }
    };

    auto scan_hog_recursive = [&](auto&& self, VfsReadContext& ctx, const std::uint64_t root_size,
                                  const std::uint64_t base_off, const std::uint64_t span_size,
                                  const std::uint32_t depth,
                                  const bool from_shared_scope) -> void {
        if (depth >= kMaxHogDepth || total_indexed >= kMaxIndexedMembers)
            return;
        const archive::HogReadSource read_src{
            .size = root_size,
            .context = &ctx,
            .read_exact = read_exact_cb,
        };
        auto idx = (depth == 0U)
                       ? archive::HogIndex::Open(read_src)
                       : archive::HogIndex::OpenRange(
                             read_src, archive::HogFileRange{.offset = base_off, .size = span_size});
        if (!idx)
            return;
        for (const archive::HogEntry& entry : idx->entries())
        {
            if (total_indexed >= kMaxIndexedMembers)
                break;
            if (entry.offset > span_size || entry.size > span_size - entry.offset)
                continue;
            const std::uint64_t child_off = base_off + entry.offset;
            std::string estem;
            std::string eext;
            extract_stem_and_ext(entry.name, estem, eext);
            if (eext == ".HOG")
            {
                self(self, ctx, root_size, child_off, entry.size, depth + 1U, from_shared_scope);
            }
            else
            {
                record_member(ctx.path, child_off, entry.size, entry.name, from_shared_scope);
            }
        }
    };

    auto scan_scope = [&](const std::string& scope_prefix, const bool from_shared_scope) {
        const auto listed = files.ListFileEntries(scope_prefix, kMaxScopeFiles);
        if (!listed)
            return;
        for (const vfs::VfsFileEntry& entry : *listed)
        {
            if (total_indexed >= kMaxIndexedMembers)
                break;
            if (entry.game_path.size() <= scope_prefix.size() ||
                entry.game_path[scope_prefix.size()] != '/')
            {
                continue;
            }
            std::string estem;
            std::string eext;
            extract_stem_and_ext(entry.game_path, estem, eext);
            if (eext == ".HOG")
            {
                // MORPH.HOG contains base head/neck/hand/eye/mouth/beard .SKM meshes; only skip
                // non-actor UI and sound archives when assembling a custom front-end agent.
                if (reading_creation && custom_overrides != nullptr &&
                    (estem == "NTSC" || estem == "SND" || estem == "SNDVAG"))
                {
                    continue;
                }
                VfsReadContext ctx{.files = &files, .path = entry.game_path};
                scan_hog_recursive(scan_hog_recursive, ctx, entry.byte_size, 0U, entry.byte_size,
                    0U, from_shared_scope);
            }
            else
            {
                record_member(
                    entry.game_path, 0U, entry.byte_size, entry.game_path, from_shared_scope);
            }
        }
    };

    try
    {
        if (reading_creation)
        {
            scan_scope("GAMEDATA/FRONTEND", true);
            reading_creation = false;
            if (skl_refs.size() != 1U || skel_refs.size() != 1U)
                return std::unexpected(Error(GameDataErrorCode::MissingRequiredFile,
                    "no unique front-end preset and skeleton"));
        }
        // Do not guess between ambiguous menu clips. Ordinary gameplay clips
        // remain available if the unique idle is missing or incompatible.
        if (ska_refs.size() > 1U)
            ska_refs.clear();
        const bool has_creation_idle = !ska_refs.empty();
        // Level scope first (highest precedence for explicit model_stem overrides), then shared
        // scopes (COMMON on retail disc, SHARED for synthetic fixtures).
        scan_scope("GAMEDATA/" + level, false);
        scan_scope("GAMEDATA/COMMON", true);
        scan_scope("GAMEDATA/SHARED", true);

        auto read_ref = [&](const MemberRef& ref) -> std::optional<std::vector<std::byte>> {
            if (ref.size == 0U || ref.size > kMaxMemberReadBytes)
                return std::nullopt;
            std::vector<std::byte> buf(static_cast<std::size_t>(ref.size));
            if (!files.ReadRange(ref.vfs_path, ref.offset, buf))
                return std::nullopt;
            return buf;
        };

        std::string target_stem;
        if (!model_stem.empty())
        {
            std::string ignored_ext;
            extract_stem_and_ext(model_stem, target_stem, ignored_ext);
        }

        const asset::DecodeLimits decode_limits = config.decode_limits;

        auto try_decode_tdx = [&](const std::string_view raw_tdx_name)
            -> std::optional<OwnedRgba8Texture> {
            std::string tstem;
            std::string text;
            extract_stem_and_ext(raw_tdx_name, tstem, text);
            const auto it = tdx_by_stem.find(tstem);
            if (it == tdx_by_stem.end())
                return std::nullopt;
            const auto bytes = read_ref(tdx_refs[it->second]);
            if (!bytes)
                return std::nullopt;
            const auto storage = retail::DecodeTdxTextureStorage(*bytes, decode_limits);
            if (!storage)
                return std::nullopt;
            DiagnosticProjectionPolicy policy{};
            policy.block_index = 0U;
            policy.plane_index = 0U;
            policy.packed24_rgb_order = DiagnosticRgbOrder::Rgb;
            policy.indexed_channel_order = DiagnosticChannelOrder::Rgba;
            policy.indexed_alpha_scale = DiagnosticAlphaScale::Ps2GsDoubleClamped;
            policy.indexed8_palette_order = DiagnosticPaletteOrder::Ps2Csm1BlockSwap;
            policy.indexed4_nibble_order = DiagnosticNibbleOrder::LowNibbleFirst;
            policy.packed32_channel_order = DiagnosticChannelOrder::Rgba;
            policy.packed32_alpha_scale = DiagnosticAlphaScale::Ps2GsDoubleClamped;
            policy.indexed_packed32_swizzle = DiagnosticSwizzleOrder::Ps2GsPsmct32;
            const auto expanded = ExpandTextureStorageToRgba8(*storage, policy);
            if (!expanded)
                return std::nullopt;
            return *expanded;
        };

        auto load_skeleton_by_name = [&](const std::string_view skel_name)
            -> std::optional<asset::SkeletonIR> {
            std::string sstem;
            std::string sext;
            extract_stem_and_ext(skel_name, sstem, sext);
            if (const auto it = skel_by_stem.find(sstem); it != skel_by_stem.end())
            {
                if (const auto bytes = read_ref(skel_refs[it->second]))
                {
                    if (const auto dec = retail::DecodeSkelSkeleton(*bytes, decode_limits))
                        return dec->skeleton;
                }
            }
            for (const MemberRef& sref : skel_refs)
            {
                if (const auto bytes = read_ref(sref))
                {
                    if (const auto dec = retail::DecodeSkelSkeleton(*bytes, decode_limits))
                        return dec->skeleton;
                }
            }
            return std::nullopt;
        };

        auto assemble_from_skm_list = [&](const std::vector<std::string>& skm_names,
                                          const std::vector<std::string>& tdx_names,
                                          const std::optional<asset::SkeletonIR>& skeleton,
                                          const std::string_view bon_stem,
                                          std::vector<std::string>* out_assembled_skm_stems = nullptr)
            -> std::optional<LoadedSkinnedActorBundle> {
            std::optional<retail::BonScaleTable> bon_scales;
            if (!bon_stem.empty())
            {
                std::string bstem;
                std::string bext;
                extract_stem_and_ext(bon_stem, bstem, bext);
                if (const auto it = bon_by_stem.find(bstem); it != bon_by_stem.end())
                {
                    if (const auto bbytes = read_ref(bon_refs[it->second]))
                    {
                        if (auto decoded_bon = retail::DecodeBonScales(*bbytes, decode_limits))
                            bon_scales = std::move(*decoded_bon);
                    }
                }
            }

            LoadedSkinnedActorBundle bundle{};
            if (skeleton.has_value() && !skeleton->joints.empty())
            {
                bundle.model.skeleton = *skeleton;
                if (bon_scales.has_value())
                {
                    const std::size_t scale_count = std::min(
                        bundle.model.skeleton->joints.size(), bon_scales->bone_scales.size());
                    for (std::size_t j = 0U; j < scale_count; ++j)
                    {
                        const auto& s = bon_scales->bone_scales[j];
                        auto& m = bundle.model.skeleton->joints[j].local_bind_transform.row_major;
                        if (std::isfinite(s[0]) && s[0] > 0.0F)
                            m[3] *= std::clamp(s[0], 0.25F, 4.0F);
                        if (std::isfinite(s[1]) && s[1] > 0.0F)
                            m[7] *= std::clamp(s[1], 0.25F, 4.0F);
                        if (std::isfinite(s[2]) && s[2] > 0.0F)
                            m[11] *= std::clamp(s[2], 0.25F, 4.0F);
                    }
                }
                bundle.model.skin_influences.emplace();
                bundle.has_skeleton = true;
            }

            constexpr std::size_t kNoTextureIndex = static_cast<std::size_t>(-1);
            std::unordered_map<std::string, std::size_t> part_tex_by_stem;
            auto resolve_part_texture = [&](const std::string_view raw_tdx_name) -> std::size_t {
                if (raw_tdx_name.empty())
                    return kNoTextureIndex;
                std::string tstem;
                std::string text;
                extract_stem_and_ext(raw_tdx_name, tstem, text);
                if (tstem.empty())
                    return kNoTextureIndex;
                if (const auto cached = part_tex_by_stem.find(tstem);
                    cached != part_tex_by_stem.end())
                {
                    return cached->second;
                }
                if (bundle.part_textures.size() >= kMaxActorPartTextures)
                    return kNoTextureIndex;
                auto decoded_tex = try_decode_tdx(raw_tdx_name);
                if (!decoded_tex)
                {
                    part_tex_by_stem.emplace(std::move(tstem), kNoTextureIndex);
                    return kNoTextureIndex;
                }
                const std::size_t tex_idx = bundle.part_textures.size();
                bundle.part_textures.push_back(std::move(*decoded_tex));
                part_tex_by_stem.emplace(std::move(tstem), tex_idx);
                return tex_idx;
            };

            bool any_part_has_normals = false;
            auto sanitize_part_normal = [](const asset::Float3IR& n) noexcept -> asset::Float3IR {
                if (!std::isfinite(n.x) || !std::isfinite(n.y) || !std::isfinite(n.z))
                    return asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.0F};
                return n;
            };

            for (std::size_t pi = 0U; pi < skm_names.size() && bundle.decoded_part_count < kMaxActorParts;
                 ++pi)
            {
                std::string mstem;
                std::string mext;
                extract_stem_and_ext(skm_names[pi], mstem, mext);
                const auto it = skm_by_stem.find(mstem);
                if (it == skm_by_stem.end())
                    continue;
                const auto bytes = read_ref(skm_refs[it->second]);
                if (!bytes)
                    continue;
                const auto skm = retail::DecodeSkmVisualMesh(*bytes, decode_limits);
                if (!skm || skm->vertex_count == 0U || skm->triangle_count == 0U)
                    continue;
                if (bundle.model.mesh.positions.size() + skm->positions.size() > kMaxActorVertices ||
                    bundle.total_triangles + skm->triangle_count > kMaxActorTriangles)
                {
                    break;
                }

                const asset::ModelIR part_model = retail::BuildModelIrFromSkm(*skm, skeleton);
                const auto base_vertex =
                    static_cast<std::uint32_t>(bundle.model.mesh.positions.size());
                const std::size_t first_index = bundle.model.mesh.triangle_indices.size();
                bundle.model.mesh.positions.insert(bundle.model.mesh.positions.end(),
                    part_model.mesh.positions.begin(), part_model.mesh.positions.end());
                if (skm->uvs.size() == part_model.mesh.positions.size())
                {
                    bundle.part_uvs.insert(
                        bundle.part_uvs.end(), skm->uvs.begin(), skm->uvs.end());
                }
                else
                {
                    bundle.part_uvs.insert(bundle.part_uvs.end(),
                        part_model.mesh.positions.size(), std::array<float, 2>{0.0F, 0.0F});
                }
                if (skm->normals.size() == part_model.mesh.positions.size())
                {
                    for (const asset::Float3IR& n : skm->normals)
                        bundle.part_normals.push_back(sanitize_part_normal(n));
                    if (!skm->normals.empty())
                        any_part_has_normals = true;
                }
                else
                {
                    bundle.part_normals.insert(bundle.part_normals.end(),
                        part_model.mesh.positions.size(),
                        asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.0F});
                }
                for (const std::uint32_t idx : part_model.mesh.triangle_indices)
                    bundle.model.mesh.triangle_indices.push_back(base_vertex + idx);
                if (bundle.has_skeleton && part_model.skin_influences.has_value())
                {
                    bundle.model.skin_influences->insert(bundle.model.skin_influences->end(),
                        part_model.skin_influences->begin(), part_model.skin_influences->end());
                }
                std::size_t part_tex_index = kNoTextureIndex;
                if (pi < tdx_names.size() && !tdx_names[pi].empty())
                    part_tex_index = resolve_part_texture(tdx_names[pi]);
                bundle.part_ranges.push_back(LoadedActorPartRange{
                    .first_index = first_index,
                    .index_count = part_model.mesh.triangle_indices.size(),
                    .texture_index = part_tex_index,
                });
                if (out_assembled_skm_stems != nullptr)
                    out_assembled_skm_stems->push_back(mstem);
                ++bundle.decoded_part_count;
                bundle.total_triangles += skm->triangle_count;
            }

            if (bundle.decoded_part_count == 0U || bundle.model.mesh.positions.empty() ||
                bundle.model.mesh.triangle_indices.empty())
            {
                return std::nullopt;
            }
            if (!any_part_has_normals)
                bundle.part_normals.clear();

            if (bundle.part_textures.empty())
            {
                for (const std::string& tname : tdx_names)
                {
                    if (tname.empty())
                        continue;
                    if (resolve_part_texture(tname) != kNoTextureIndex)
                        break;
                }
            }
            if (!bundle.part_textures.empty())
                bundle.texture = bundle.part_textures.front();

            const std::uint32_t clip_joint_count =
                bundle.has_skeleton
                    ? static_cast<std::uint32_t>(bundle.model.skeleton->joints.size())
                    : retail::kBonExpectedBoneCount;

            auto to_lower_ascii = [](const std::string_view s) {
                std::string out;
                out.reserve(s.size());
                for (const char ch : s)
                {
                    if (ch >= 'A' && ch <= 'Z')
                        out.push_back(static_cast<char>(ch - 'A' + 'a'));
                    else
                        out.push_back(ch);
                }
                return out;
            };
            auto has_any_substr = [](const std::string_view hay,
                                     const std::initializer_list<std::string_view> needles) {
                for (const std::string_view n : needles)
                {
                    if (hay.find(n) != std::string_view::npos)
                        return true;
                }
                return false;
            };
            // Pure kinematic frame-0 FK posture check (zero filename dependence): ensures
            // standing locomotion clips (idle/walk/aim) have an upright head-to-foot span
            // and standing pelvis height rather than kneeling/crouched poses.
            auto is_upright_standing_pose = [](const retail::SkaAnimationIR& ska,
                                               const asset::SkeletonIR& skel) -> bool {
                const std::size_t jc = skel.joints.size();
                if (jc < 4U || ska.frames.empty())
                    return true;
                const retail::SkaFrameIR& f0 = ska.frames.front();
                std::vector<std::array<float, 4>> local_q(jc, std::array<float, 4>{0.0F, 0.0F, 0.0F, 1.0F});
                for (std::size_t ch = 0U;
                     ch < ska.active_bone_indices.size() && ch < f0.bone_rotations_xyzw.size();
                     ++ch)
                {
                    const std::uint32_t j = ska.active_bone_indices[ch];
                    if (j < jc)
                        local_q[j] = f0.bone_rotations_xyzw[ch];
                }

                std::vector<std::array<float, 16>> world(jc);
                float min_z = std::numeric_limits<float>::infinity();
                float max_z = -std::numeric_limits<float>::infinity();
                for (std::size_t j = 0U; j < jc; ++j)
                {
                    const auto& q = local_q[j];
                    const float xx = q[0] * q[0];
                    const float yy = q[1] * q[1];
                    const float zz = q[2] * q[2];
                    const float xy = q[0] * q[1];
                    const float xz = q[0] * q[2];
                    const float yz = q[1] * q[2];
                    const float wx = q[3] * q[0];
                    const float wy = q[3] * q[1];
                    const float wz = q[3] * q[2];

                    const auto& bind = skel.joints[j].local_bind_transform.row_major;
                    const float tx = (j == 0U) ? f0.root_translation.x : bind[3];
                    const float ty = (j == 0U) ? f0.root_translation.y : bind[7];
                    const float tz = (j == 0U) ? f0.root_translation.z : bind[11];

                    const std::array<float, 16> local{
                        1.0F - 2.0F * (yy + zz), 2.0F * (xy - wz), 2.0F * (xz + wy), tx,
                        2.0F * (xy + wz), 1.0F - 2.0F * (xx + zz), 2.0F * (yz - wx), ty,
                        2.0F * (xz - wy), 2.0F * (yz + wx), 1.0F - 2.0F * (xx + yy), tz,
                        0.0F, 0.0F, 0.0F, 1.0F,
                    };

                    const std::optional<std::uint32_t> parent = skel.joints[j].parent_index;
                    if (parent.has_value() && static_cast<std::size_t>(*parent) < j)
                    {
                        const auto& p = world[static_cast<std::size_t>(*parent)];
                        auto& w = world[j];
                        for (std::size_t r = 0U; r < 4U; ++r)
                        {
                            for (std::size_t c = 0U; c < 4U; ++c)
                            {
                                w[r * 4U + c] =
                                    p[r * 4U + 0U] * local[0U * 4U + c] +
                                    p[r * 4U + 1U] * local[1U * 4U + c] +
                                    p[r * 4U + 2U] * local[2U * 4U + c] +
                                    p[r * 4U + 3U] * local[3U * 4U + c];
                            }
                        }
                    }
                    else
                    {
                        world[j] = local;
                    }

                    const float jz = world[j][11];
                    if (!std::isfinite(jz))
                        return false;
                    min_z = std::min(min_z, jz);
                    max_z = std::max(max_z, jz);
                }

                const float pelvis_z = world[0][11];
                return std::isfinite(min_z) && std::isfinite(max_z) && std::isfinite(pelvis_z) &&
                       (max_z - min_z) >= 4.4F && pelvis_z >= 2.5F && min_z >= -1.0F;
            };

            auto classify_locomotion_role = [&](const std::string_view raw_stem) -> std::size_t {
                const std::string lower = to_lower_ascii(raw_stem);
                if (has_any_substr(lower, {"dead", "death", "die", "fall"}))
                    return 4U;
                const bool avoid_prone = has_any_substr(lower, {"prone", "crawl", "hurt", "hit"});
                if (!avoid_prone &&
                    has_any_substr(lower, {"crouch", "duck", "kneel"}))
                    return 2U;
                const bool avoid_non_standing = avoid_prone ||
                    has_any_substr(lower, {"low", "sneak", "cover", "sit", "hang", "ledge",
                                           "climb", "swim", "roll", "dive", "stair", "ladder"});
                if (!avoid_non_standing &&
                    has_any_substr(lower, {"aim", "fire", "shoot", "combat", "gun", "rifle",
                                           "pistol", "weapon", "ready"}))
                    return 3U;
                if (!avoid_non_standing && has_any_substr(lower, {"walk", "run", "jog", "move"}))
                    return 1U;
                if (!avoid_non_standing && has_any_substr(lower, {"stand", "idle", "wait"}))
                    return 0U;
                return 5U;
            };

            std::array<std::vector<std::size_t>, 6U> role_buckets;
            std::vector<std::size_t> idle_secondary;
            for (std::size_t si = 0U; si < ska_refs.size(); ++si)
            {
                const std::size_t role = classify_locomotion_role(ska_refs[si].stem);
                if (role == 0U)
                {
                    // Prefer explicit "stand" clips ahead of generic "idle"/"wait" clips.
                    const std::string lower = to_lower_ascii(ska_refs[si].stem);
                    if (lower.find("stand") != std::string::npos)
                        role_buckets[0U].push_back(si);
                    else
                        idle_secondary.push_back(si);
                }
                else
                {
                    role_buckets[role].push_back(si);
                }
            }
            role_buckets[0U].insert(
                role_buckets[0U].end(), idle_secondary.begin(), idle_secondary.end());

            std::vector<std::uint8_t> ska_selected(ska_refs.size(), std::uint8_t{0U});
            std::vector<std::uint8_t> ska_invalid(ska_refs.size(), std::uint8_t{0U});
            auto try_load_ska_index = [&](const std::size_t si,
                                          const bool require_upright,
                                          const bool crouch_stride = false,
                                          const bool directional = false) -> bool {
                const auto limit = directional ? PlayerClipSlots::count :
                    kMaxActorClips + (crouch_stride ? 1U : 0U);
                if (bundle.clips.size() >= limit || si >= ska_refs.size() ||
                    ska_selected[si] != 0U || ska_invalid[si] != 0U)
                {
                    return false;
                }
                const MemberRef& sref = ska_refs[si];
                const auto sbytes = read_ref(sref);
                if (!sbytes)
                {
                    ska_invalid[si] = 1U;
                    return false;
                }
                const auto ska = retail::DecodeSkaAnimation(*sbytes, decode_limits);
                if (!ska || ska->frames.empty())
                {
                    ska_invalid[si] = 1U;
                    return false;
                }
                for (const std::uint32_t bone : ska->active_bone_indices)
                {
                    if (bone >= clip_joint_count)
                    {
                        ska_invalid[si] = 1U;
                        return false;
                    }
                }
                if (require_upright && bundle.has_skeleton && bundle.model.skeleton.has_value() &&
                    !is_upright_standing_pose(*ska, *bundle.model.skeleton))
                {
                    return false;
                }
                if (directional && (clip_joint_count != 21U ||
                        ska->active_bone_indices.size() != 21U))
                    return false;
                ska_selected[si] = 1U;
                const std::string clip_name =
                    sref.stem.empty() ? ("actor_clip_" + std::to_string(bundle.clips.size()))
                                      : sref.stem;
                bundle.clips.push_back(
                    ska->ToCookedAnimationClipIR(clip_name, clip_joint_count, true));
                return true;
            };

            if (has_creation_idle && try_load_ska_index(0U, false))
                return bundle;

            // Reserve distinct actions for gameplay actors before filling
            // duplicate roles. Broad name matching can give a standing guard
            // a backward jog for aim and a grab for idle. Only the player
            // publishes a role table or adds strides beyond the base bank.
            if (clip_source == ActorClipSource::Gameplay)
            {
                using Role = PlayerClipRole;
                constexpr auto base_roles = static_cast<std::size_t>(Role::Reverse);
                static_assert(base_roles == kMaxActorClips + 1U);
                std::array<std::vector<std::size_t>, base_roles> candidates;
                for (std::size_t si = 0; si < ska_refs.size(); ++si)
                {
                    const Role role = PlayerRoleForStem(ska_refs[si].stem);
                    if (role < Role::Reverse)
                        candidates[static_cast<std::size_t>(role)].push_back(si);
                }
                const bool player = model_stem.empty();
                const auto role_count = player ? candidates.size() : kMaxActorClips;
                for (std::size_t i = 0; i < role_count; ++i)
                {
                    const auto role = static_cast<Role>(i);
                    const auto preferred = [&](const std::size_t si) {
                        const std::string_view stem = ska_refs[si].stem;
                        switch (role)
                        {
                        case Role::Move: return stem.starts_with("WALK");
                        case Role::CrouchMove: return stem.starts_with("CROUCHING_WALK");
                        case Role::RifleAim: return stem.contains("SHOULDER") && stem.contains("COMBAT");
                        case Role::CrouchAim: return stem.contains("RIFLE");
                        case Role::Reload: return stem.contains("RIFLE");
                        case Role::Idle: return stem.starts_with("STAND_IDLE");
                        default: return true;
                        }
                    };
                    const bool upright = role != Role::Crouch && role != Role::CrouchAim &&
                        role != Role::Downed && role != Role::CrouchMove;
                    std::optional<std::size_t> slot;
                    for (const bool require_upright : {true, false})
                    {
                        if (slot || (require_upright && !upright))
                            continue;
                        for (const bool first : {true, false})
                        {
                            if (slot)
                                break;
                            for (const auto si : candidates[i])
                            {
                                if (preferred(si) == first &&
                                    try_load_ska_index(si, require_upright, role == Role::CrouchMove))
                                {
                                    slot = bundle.clips.size() - 1U;
                                    if (player)
                                        bundle.player_clips.indices[i] = slot;
                                    break;
                                }
                            }
                        }
                    }
                }
            }

            // Pass 1: pick one locomotion clip per role (idle, walk/run, crouch, aim, downed).
            // Standing roles (0, 1, 3) require upright frame-0 FK posture first, falling back
            // to non-filtered role matches only if zero upright clips exist (e.g. tiny rigs).
            for (std::size_t role = 0U; role < 5U && bundle.clips.size() < kMaxActorClips; ++role)
            {
                const bool standing_role = (role == 0U || role == 1U || role == 3U);
                bool picked = false;
                for (const std::size_t si : role_buckets[role])
                {
                    if (try_load_ska_index(si, standing_role))
                    {
                        picked = true;
                        break;
                    }
                }
                if (!picked && standing_role)
                {
                    for (const std::size_t si : role_buckets[role])
                    {
                        if (try_load_ska_index(si, false))
                            break;
                    }
                }
            }
            // Pass 2: fill remaining slots with additional upright locomotion clips, then fallback.
            for (std::size_t role = 0U; role < 6U && bundle.clips.size() < kMaxActorClips; ++role)
            {
                const bool standing_role = (role == 0U || role == 1U || role == 3U);
                for (const std::size_t si : role_buckets[role])
                {
                    if (bundle.clips.size() >= kMaxActorClips)
                        break;
                    (void)try_load_ska_index(si, standing_role);
                }
            }
            if (bundle.clips.size() < kMaxActorClips)
            {
                for (std::size_t role = 0U; role < 6U && bundle.clips.size() < kMaxActorClips;
                     ++role)
                {
                    for (const std::size_t si : role_buckets[role])
                    {
                        if (bundle.clips.size() >= kMaxActorClips)
                            break;
                        (void)try_load_ska_index(si, false);
                    }
                }
            }

            // Append, never displace a base action. One validated stride per
            // direction, for anonymous mounted gameplay players only.
            if (model_stem.empty() && clip_source == ActorClipSource::Gameplay &&
                bundle.player_clips.Find(PlayerClipRole::Move))
            {
                const auto base_count = bundle.clips.size();
                for (std::size_t si = 0; si < ska_refs.size(); ++si)
                {
                    const auto role = DirectionalRole(ska_refs[si].stem);
                    if (role == PlayerClipRole::Count || bundle.player_clips.Find(role))
                        continue;
                    if (try_load_ska_index(si, false, false, true))
                    {
                        bundle.player_clips.stride_begin = base_count;
                        bundle.player_clips.indices[static_cast<std::size_t>(role)] =
                            bundle.clips.size() - 1U;
                    }
                }
            }

            return bundle;
        };

        // 1. Try .SKL manifests:
        //    - When target_stem is explicit, search level scope first then shared scope.
        //    - When target_stem is empty (default player load), prefer shared-scope (COMMON)
        //      full multi-part character manifests (>= 9 parts, >= 4 textures) while
        //      deprioritizing generic NPC role tokens, falling back to any decodable .SKL.
        auto to_lower_stem = [](const std::string_view s) {
            std::string out;
            out.reserve(s.size());
            for (const char ch : s)
            {
                if (ch >= 'A' && ch <= 'Z')
                    out.push_back(static_cast<char>(ch - 'A' + 'a'));
                else
                    out.push_back(ch);
            }
            return out;
        };
        auto is_generic_npc_stem = [&](const std::string_view raw_stem) {
            const std::string lower = to_lower_stem(raw_stem);
            for (const std::string_view tok :
                 {"civ", "guard", "sol", "ter", "cop", "worker", "sec", "enemy", "boss", "vip",
                  "hostage", "doc", "sci", "tech"})
            {
                if (lower.find(tok) != std::string::npos)
                    return true;
            }
            return false;
        };

        std::vector<std::size_t> skl_order(skl_refs.size());
        for (std::size_t i = 0U; i < skl_refs.size(); ++i)
            skl_order[i] = i;

        if (target_stem.empty() && skl_refs.size() > 1U)
        {
            auto skl_tier = [&](const std::size_t idx) -> int {
                const MemberRef& ref = skl_refs[idx];
                const bool npc = is_generic_npc_stem(ref.stem);
                if (ref.from_shared_scope && !npc)
                    return 0;
                if (ref.from_shared_scope && npc)
                    return 1;
                if (!ref.from_shared_scope && !npc)
                    return 2;
                return 3;
            };
            std::stable_sort(skl_order.begin(), skl_order.end(),
                [&](const std::size_t a, const std::size_t b) {
                    return skl_tier(a) < skl_tier(b);
                });
        }

        // A torso and detached boots can pass the joint checks even when the
        // middle of the standing mesh is absent. Count triangle spans, not just
        // vertices, so a sparse but continuous mesh still qualifies. Keep
        // explicit part lookups and small diagnostic skeletons unchanged.
        const auto has_vertical_coverage = [](const LoadedSkinnedActorBundle& bundle) noexcept {
            if (!bundle.model.skeleton || bundle.model.skeleton->joints.size() < 21U)
                return true;
            const auto& mesh = bundle.model.mesh;
            const auto& indices = mesh.triangle_indices;
            if (indices.empty() || indices.size() % 3U != 0U)
                return false;
            double low = std::numeric_limits<double>::infinity();
            double high = -low;
            for (const auto index : indices)
            {
                if (index >= mesh.positions.size() || !std::isfinite(mesh.positions[index].z))
                    return false;
                const double z = mesh.positions[index].z;
                low = std::min(low, z);
                high = std::max(high, z);
            }
            if (!(high > low))
                return false;
            constexpr std::size_t kBands = 16U;
            std::array<bool, kBands> occupied{};
            const auto band = [&](const std::size_t i) {
                const double t = (mesh.positions[indices[i]].z - low) / (high - low);
                return std::min(kBands - 1U, static_cast<std::size_t>(t * kBands));
            };
            for (std::size_t i = 0U; i < indices.size(); i += 3U)
            {
                const auto [first, last] = std::minmax({band(i), band(i + 1U), band(i + 2U)});
                for (std::size_t j = first; j <= last; ++j)
                    occupied[j] = true;
            }
            // Tolerate seams. Five consecutive empty bands exceed 30% of the height.
            unsigned gap = 0U;
            for (const bool present : occupied)
            {
                gap = present ? 0U : gap + 1U;
                if (gap >= 5U)
                    return false;
            }
            return true;
        };

        auto is_headed_full_body = [](const LoadedSkinnedActorBundle& bundle) noexcept -> bool {
            if (!bundle.model.skeleton.has_value() || bundle.model.skeleton->joints.size() < 21U)
                return true;
            if (!bundle.model.skin_influences.has_value() ||
                bundle.model.mesh.positions.empty())
            {
                return false;
            }
            float bind_min_z = std::numeric_limits<float>::infinity();
            float bind_max_z = -std::numeric_limits<float>::infinity();
            for (const asset::Float3IR& pt : bundle.model.mesh.positions)
            {
                if (!std::isfinite(pt.z))
                    continue;
                bind_min_z = std::min(bind_min_z, pt.z);
                bind_max_z = std::max(bind_max_z, pt.z);
            }
            if (!std::isfinite(bind_min_z) || !std::isfinite(bind_max_z))
                return false;

            bool has_head_joint = false;
            bool has_torso = false;
            bool has_arms = false;
            bool has_feet_joint = false;
            for (const asset::SkinInfluenceIR& inf : *bundle.model.skin_influences)
            {
                const std::size_t count = std::min<std::size_t>(
                    inf.used_influences, asset::kMaximumSkinInfluencesPerVertex);
                for (std::size_t k = 0U; k < count; ++k)
                {
                    if (!std::isfinite(inf.weights[k]) || !(inf.weights[k] > 0.0F))
                        continue;
                    const std::uint32_t j = inf.joint_indices[k];
                    if (j == 14U)
                        has_head_joint = true;
                    else if (j == 2U || j == 5U || j == 8U || j == 9U || j == 10U)
                        has_torso = true;
                    else if (j >= 17U && j <= 20U)
                        has_arms = true;
                    else if (j == 12U || j == 16U)
                        has_feet_joint = true;
                }
            }
            const bool has_head = has_head_joint && bind_max_z >= 1.75F;
            const bool has_feet = has_feet_joint || bind_min_z <= -2.8F;
            return has_head && has_torso && has_arms && has_feet;
        };

        // Called only after validating the one-to-one manifest/range mapping.
        // Ignore ambiguous declarations and atlases also used by other parts.
        auto creation_hair_slot = [&](const retail::SklManifestIR& manifest,
                                      const LoadedSkinnedActorBundle& actor)
            -> std::optional<std::size_t> {
            std::optional<std::size_t> result;
            for (std::size_t i = 0U; i < manifest.parts.size(); ++i)
            {
                std::string mesh, material, ext;
                extract_stem_and_ext(manifest.parts[i].skm_name, mesh, ext);
                if (!mesh.starts_with("1HAIR_") && !mesh.starts_with("2HAIR_"))
                    continue;
                extract_stem_and_ext(manifest.parts[i].tdx_name, material, ext);
                if (result || mesh.size() <= 6U || material.size() <= 6U ||
                    material.compare(0U, 6U, mesh, 0U, 6U) != 0)
                    return std::nullopt;
                const auto slot = actor.part_ranges[i].texture_index;
                if (std::count_if(actor.part_ranges.begin(), actor.part_ranges.end(),
                        [slot](const auto& part) { return part.texture_index == slot; }) != 1)
                    return std::nullopt;
                result = slot;
            }
            return result;
        };

        // The observed face family varies two digits in a three-digit
        // suffix. Keep the complete prefix (including skin group) and
        // final digit fixed. The rotation is native, not a retail menu ID.
        auto select_creation_face = [&](const retail::SklManifestIR& manifest,
                                        LoadedSkinnedActorBundle& actor) {
            const auto head = UnpackAgentHeadVariant(agent_variant_index);
            if (head == 0U)
                return true;
            const auto digit = [](char c) { return c >= '0' && c <= '9'; };
            for (std::size_t i = 0U; i < manifest.parts.size(); ++i)
            {
                std::string mesh, material, ext;
                extract_stem_and_ext(manifest.parts[i].skm_name, mesh, ext);
                if (mesh.size() < 6U || !digit(mesh[0]) || mesh.compare(1U, 5U, "HEAD_") != 0)
                    continue;
                extract_stem_and_ext(manifest.parts[i].tdx_name, material, ext);
                if (material.size() < 9U || material.compare(0U, 6U, mesh, 0U, 6U) != 0 ||
                    !std::all_of(material.end() - 3, material.end(), digit))
                    continue;

                // Never recolor a slot used by the body or another binding.
                const auto slot = actor.part_ranges[i].texture_index;
                if (std::count_if(actor.part_ranges.begin(), actor.part_ranges.end(),
                        [slot](const auto& part) { return part.texture_index == slot; }) != 1)
                    return true;

                const std::size_t field = material.size() - 3U;
                const std::string_view prefix{material.data(), field};
                std::vector<std::string_view> alternatives;
                for (const auto& entry : tdx_by_stem)
                {
                    const auto& stem = entry.first;
                    if (stem.size() == material.size() && stem.starts_with(prefix) &&
                        stem.back() == material.back() && digit(stem[field]) &&
                        digit(stem[field + 1U]) && stem != material)
                        alternatives.push_back(stem);
                }
                if (alternatives.empty())
                    return true;
                std::sort(alternatives.begin(), alternatives.end());
                const auto start = std::upper_bound(
                    alternatives.begin(), alternatives.end(), std::string_view{material});
                const auto offset = static_cast<std::size_t>(start - alternatives.begin());
                const auto choice = (offset + head - 1U) % alternatives.size();
                auto texture = try_decode_tdx(alternatives[choice]);
                auto& original = actor.part_textures[slot];
                // A broken choice keeps the original face and outfit together.
                if (texture && texture->width == original.width && texture->height == original.height)
                {
                    original = std::move(*texture);
                    if (slot == 0U)
                        actor.texture = original;
                }
                return true;
            }
            // Older fixtures and mounts without a numbered head use the
            // existing modular selection when an alternate was requested.
            return false;
        };

        auto try_assemble_skl = [&](const MemberRef& skl_ref,
                                    const bool require_full_multipart)
            -> std::optional<LoadedSkinnedActorBundle> {
            const auto skl_bytes = read_ref(skl_ref);
            if (!skl_bytes)
                return std::nullopt;
            const auto manifest = retail::DecodeSklManifest(*skl_bytes, decode_limits);
            if (!manifest)
                return std::nullopt;

            if (!creation_preset.empty())
            {
                std::string rig;
                std::string ext;
                extract_stem_and_ext(manifest->skel_filename, rig, ext);
                if (rig != creation_preset || manifest->parts.size() > kMaxActorParts)
                    return std::nullopt;
            }
            if (require_full_multipart)
            {
                std::size_t resolvable_parts = 0U;
                std::set<std::string> unique_tdx;
                for (const retail::SklPartBinding& part : manifest->parts)
                {
                    std::string mstem;
                    std::string mext;
                    extract_stem_and_ext(part.skm_name, mstem, mext);
                    if (skm_by_stem.find(mstem) == skm_by_stem.end())
                        continue;
                    ++resolvable_parts;
                    if (!part.tdx_name.empty())
                    {
                        std::string tstem;
                        std::string text;
                        extract_stem_and_ext(part.tdx_name, tstem, text);
                        if (tdx_by_stem.find(tstem) != tdx_by_stem.end())
                            unique_tdx.insert(std::move(tstem));
                    }
                }
                if (resolvable_parts < 9U || unique_tdx.size() < 4U)
                    return std::nullopt;
            }

            const auto skeleton = load_skeleton_by_name(manifest->skel_filename);
            if (custom_overrides != nullptr)
            {
                const char g_char =
                    (custom_overrides->spec.gender == AgentGender::Female) ? '2' : '1';
                const char tone_char = static_cast<char>(
                    '1' + std::min<std::uint8_t>(custom_overrides->spec.skin_tone, 3U));

                auto resolve_toned_clothing_tdx = [&](std::string tstem) -> std::string {
                    if (tstem.size() >= 10U && tstem[9U] >= '1' && tstem[9U] <= '4')
                    {
                        std::string candidate = tstem;
                        candidate[9U] = tone_char;
                        if (tdx_by_stem.find(candidate) != tdx_by_stem.end())
                            return candidate;
                    }
                    return tstem;
                };

                std::string base_shirt_skm;
                for (const retail::SklPartBinding& part : manifest->parts)
                {
                    std::string mstem;
                    std::string mext;
                    extract_stem_and_ext(part.skm_name, mstem, mext);
                    if (mstem.size() >= 5U && mstem[0U] == g_char &&
                        mstem.compare(1U, 4U, "SHIR") == 0)
                    {
                        base_shirt_skm = std::move(mstem);
                        break;
                    }
                }
                const bool shirt_changed =
                    !custom_overrides->shirt_skm_stem.empty() &&
                    custom_overrides->shirt_skm_stem != base_shirt_skm;

                std::vector<std::string> skm_names;
                std::vector<std::string> tdx_names;
                skm_names.reserve(manifest->parts.size() + 4U);
                tdx_names.reserve(manifest->parts.size() + 4U);

                bool has_hair_part = false;
                bool has_hat_part = false;
                bool has_eyewear_part = false;
                bool has_vest_part = false;

                for (const retail::SklPartBinding& part : manifest->parts)
                {
                    std::string mstem;
                    std::string mext;
                    std::string tstem;
                    std::string text;
                    extract_stem_and_ext(part.skm_name, mstem, mext);
                    extract_stem_and_ext(part.tdx_name, tstem, text);

                    const std::string_view slot =
                        (mstem.size() >= 5U && mstem[0U] == g_char)
                            ? std::string_view(mstem).substr(1U, 4U)
                            : std::string_view{};

                    if (slot == "HEAD")
                    {
                        if (!custom_overrides->face_tdx_stem.empty())
                            tstem = custom_overrides->face_tdx_stem;
                    }
                    else if (slot == "NECK")
                    {
                        if (!custom_overrides->neck_tdx_stem.empty())
                            tstem = custom_overrides->neck_tdx_stem;
                    }
                    else if (slot == "HAND")
                    {
                        if (!custom_overrides->hand_tdx_stem.empty())
                            tstem = custom_overrides->hand_tdx_stem;
                    }
                    else if (slot == "HAIR")
                    {
                        has_hair_part = true;
                        if (custom_overrides->omit_hair)
                            continue;
                        if (!custom_overrides->hair_skm_stem.empty())
                            mstem = custom_overrides->hair_skm_stem;
                        if (!custom_overrides->hair_tdx_stem.empty())
                            tstem = custom_overrides->hair_tdx_stem;
                    }
                    else if (slot == "EYE-")
                    {
                        if (!custom_overrides->eye_tdx_stem.empty())
                            tstem = custom_overrides->eye_tdx_stem;
                    }
                    else if (slot == "BEAR")
                    {
                        if (custom_overrides->omit_beard)
                            continue;
                        if (!custom_overrides->beard_tdx_stem.empty())
                            tstem = custom_overrides->beard_tdx_stem;
                    }
                    else if (slot == "SHIR")
                    {
                        if (!custom_overrides->shirt_skm_stem.empty())
                            mstem = custom_overrides->shirt_skm_stem;
                        if (!custom_overrides->shirt_tdx_stem.empty())
                            tstem = resolve_toned_clothing_tdx(custom_overrides->shirt_tdx_stem);
                    }
                    else if (slot == "LEGS")
                    {
                        if (!custom_overrides->pants_skm_stem.empty())
                            mstem = custom_overrides->pants_skm_stem;
                        if (!custom_overrides->pants_tdx_stem.empty())
                            tstem = resolve_toned_clothing_tdx(custom_overrides->pants_tdx_stem);
                    }
                    else if (slot == "BOOT")
                    {
                        if (!custom_overrides->boots_skm_stem.empty())
                            mstem = custom_overrides->boots_skm_stem;
                        if (!custom_overrides->boots_tdx_stem.empty())
                            tstem = resolve_toned_clothing_tdx(custom_overrides->boots_tdx_stem);
                    }
                    else if (slot == "VEST")
                    {
                        has_vest_part = true;
                        if (!custom_overrides->vest_skm_stem.empty())
                            mstem = custom_overrides->vest_skm_stem;
                        if (!custom_overrides->vest_tdx_stem.empty())
                            tstem = resolve_toned_clothing_tdx(custom_overrides->vest_tdx_stem);
                    }
                    else if (slot == "HAT-")
                    {
                        has_hat_part = true;
                        if (!custom_overrides->hat_skm_stem.empty())
                            mstem = custom_overrides->hat_skm_stem;
                        if (!custom_overrides->hat_tdx_stem.empty())
                            tstem = resolve_toned_clothing_tdx(custom_overrides->hat_tdx_stem);
                    }
                    else if (slot == "GLAS")
                    {
                        has_eyewear_part = true;
                        if (!custom_overrides->eyewear_skm_stem.empty())
                            mstem = custom_overrides->eyewear_skm_stem;
                        if (!custom_overrides->eyewear_tdx_stem.empty())
                            tstem = resolve_toned_clothing_tdx(custom_overrides->eyewear_tdx_stem);
                    }
                    else if (slot == "STRA")
                    {
                        if (custom_overrides->vest_skm_stem.size() >= 15U)
                        {
                            const std::string candidate =
                                std::string(1U, g_char) + "STRA_NYL_" +
                                custom_overrides->vest_skm_stem.substr(10U);
                            if (skm_by_stem.find(candidate) != skm_by_stem.end())
                                mstem = candidate;
                        }
                    }
                    else if (slot == "BELT")
                    {
                        if (custom_overrides->pants_skm_stem.size() >= 15U && mstem.size() >= 10U)
                        {
                            const std::string candidate =
                                mstem.substr(0U, 10U) +
                                custom_overrides->pants_skm_stem.substr(10U);
                            if (skm_by_stem.find(candidate) != skm_by_stem.end())
                                mstem = candidate;
                        }
                    }
                    else if (slot == "PATC")
                    {
                        if (shirt_changed && custom_overrides->shirt_skm_stem.size() >= 15U &&
                            mstem.size() >= 10U)
                        {
                            const std::string candidate =
                                mstem.substr(0U, 10U) +
                                custom_overrides->shirt_skm_stem.substr(10U);
                            if (skm_by_stem.find(candidate) != skm_by_stem.end())
                                mstem = candidate;
                            else
                                continue;
                        }
                    }

                    skm_names.push_back(std::move(mstem));
                    tdx_names.push_back(std::move(tstem));
                }

                if (!has_hair_part && !custom_overrides->omit_hair &&
                    !custom_overrides->hair_skm_stem.empty())
                {
                    skm_names.push_back(custom_overrides->hair_skm_stem);
                    tdx_names.push_back(custom_overrides->hair_tdx_stem);
                }

                // Append matching exposed-arm torso skin part for short-sleeve/sleeveless shirts.
                if (custom_overrides->shirt_skm_stem.size() >= 15U)
                {
                    const std::string tors_skm =
                        std::string(1U, g_char) + "TORS_BAR_" +
                        custom_overrides->shirt_skm_stem.substr(10U);
                    if (skm_by_stem.find(tors_skm) != skm_by_stem.end())
                    {
                        const std::string tors_tdx =
                            std::string(1U, g_char) + "TORS_BAR" + std::string(1U, tone_char) +
                            "PC1-0";
                        skm_names.push_back(tors_skm);
                        tdx_names.push_back(
                            tdx_by_stem.find(tors_tdx) != tdx_by_stem.end() ? tors_tdx : "");
                    }
                }

                if (!has_vest_part && !custom_overrides->vest_skm_stem.empty())
                {
                    skm_names.push_back(custom_overrides->vest_skm_stem);
                    tdx_names.push_back(
                        resolve_toned_clothing_tdx(custom_overrides->vest_tdx_stem));
                }
                if (!has_hat_part && !custom_overrides->hat_skm_stem.empty())
                {
                    skm_names.push_back(custom_overrides->hat_skm_stem);
                    tdx_names.push_back(
                        resolve_toned_clothing_tdx(custom_overrides->hat_tdx_stem));
                }
                if (!has_eyewear_part && !custom_overrides->eyewear_skm_stem.empty())
                {
                    skm_names.push_back(custom_overrides->eyewear_skm_stem);
                    tdx_names.push_back(
                        resolve_toned_clothing_tdx(custom_overrides->eyewear_tdx_stem));
                }

                std::vector<std::string> assembled_skms;
                if (auto assembled = assemble_from_skm_list(
                        skm_names, tdx_names, skeleton, custom_overrides->bon_stem,
                        &assembled_skms))
                {
                    if (!custom_overrides->makeup_tdx_stem.empty())
                    {
                        if (auto makeup_tex = try_decode_tdx(custom_overrides->makeup_tdx_stem))
                        {
                            for (std::size_t ri = 0U;
                                 ri < assembled_skms.size() && ri < assembled->part_ranges.size();
                                 ++ri)
                            {
                                const std::string& rskm = assembled_skms[ri];
                                if (rskm.size() < 5U || rskm[0U] != g_char ||
                                    rskm.compare(1U, 4U, "HEAD") != 0)
                                {
                                    continue;
                                }
                                std::size_t tex_slot = assembled->part_ranges[ri].texture_index;
                                if (tex_slot >= assembled->part_textures.size())
                                    break;
                                const auto ref_count = std::count_if(
                                    assembled->part_ranges.begin(), assembled->part_ranges.end(),
                                    [tex_slot](const LoadedActorPartRange& r) {
                                        return r.texture_index == tex_slot;
                                    });
                                if (ref_count > 1)
                                {
                                    OwnedRgba8Texture cloned = assembled->part_textures[tex_slot];
                                    tex_slot = assembled->part_textures.size();
                                    assembled->part_textures.push_back(std::move(cloned));
                                    assembled->part_ranges[ri].texture_index = tex_slot;
                                }
                                (void)CompositeRgba8Over(
                                    assembled->part_textures[tex_slot], *makeup_tex);
                                if (tex_slot == 0U)
                                    assembled->texture = assembled->part_textures[0U];
                                break;
                            }
                        }
                    }

                    // Populate creation_hair_slot when there is one unshared hair texture binding.
                    std::optional<std::size_t> hair_slot;
                    bool ambiguous_hair = false;
                    for (std::size_t ri = 0U;
                         ri < assembled_skms.size() && ri < assembled->part_ranges.size(); ++ri)
                    {
                        const std::string& rskm = assembled_skms[ri];
                        if (!rskm.starts_with("1HAIR_") && !rskm.starts_with("2HAIR_"))
                            continue;
                        const std::size_t slot = assembled->part_ranges[ri].texture_index;
                        if (hair_slot.has_value() || slot >= assembled->part_textures.size() ||
                            std::count_if(assembled->part_ranges.begin(),
                                assembled->part_ranges.end(),
                                [slot](const LoadedActorPartRange& r) {
                                    return r.texture_index == slot;
                                }) != 1)
                        {
                            ambiguous_hair = true;
                            break;
                        }
                        hair_slot = slot;
                    }
                    if (!ambiguous_hair)
                        assembled->creation_hair_slot = hair_slot;

                    return assembled;
                }
                return std::nullopt;
            }

            std::vector<std::string> skm_names;
            std::vector<std::string> tdx_names;
            for (const retail::SklPartBinding& part : manifest->parts)
            {
                skm_names.push_back(part.skm_name);
                tdx_names.push_back(part.tdx_name);
            }

            if (auto assembled =
                    assemble_from_skm_list(skm_names, tdx_names, skeleton, manifest->bon_stem))
            {
                if (!creation_preset.empty() &&
                    (!assembled->model.skeleton || assembled->model.skeleton->joints.size() < 21U ||
                        assembled->decoded_part_count != manifest->parts.size() ||
                        assembled->part_ranges.size() != manifest->parts.size() ||
                        std::any_of(assembled->part_ranges.begin(), assembled->part_ranges.end(),
                            [&](const auto& part) {
                                return part.texture_index >= assembled->part_textures.size();
                            }) ||
                        !select_creation_face(*manifest, *assembled)))
                    return std::nullopt;
                if (!creation_preset.empty())
                    assembled->creation_hair_slot = creation_hair_slot(*manifest, *assembled);
                if (!require_full_multipart ||
                    (assembled->decoded_part_count >= 9U && assembled->part_textures.size() >= 4U &&
                     is_headed_full_body(*assembled)))
                {
                    return assembled;
                }
            }
            if (!require_full_multipart && !manifest->shadow_skm.empty())
            {
                if (auto assembled = assemble_from_skm_list(
                        {manifest->shadow_skm}, {}, skeleton, manifest->bon_stem))
                {
                    return assembled;
                }
            }
            return std::nullopt;
        };

        if (!creation_preset.empty())
        {
            if (custom_overrides != nullptr)
            {
                if (auto actor = try_assemble_skl(skl_refs.front(), false))
                    return std::move(*actor);
                return std::unexpected(Error(GameDataErrorCode::MissingRequiredFile,
                    "custom front-end agent preset could not be assembled"));
            }
            if (auto actor = try_assemble_skl(skl_refs.front(), true);
                actor && has_vertical_coverage(*actor))
                return std::move(*actor);
            return std::unexpected(Error(GameDataErrorCode::MissingRequiredFile,
                "front-end preset is incomplete"));
        }

        if (target_stem.empty())
        {
            const std::uint32_t body_idx = UnpackAgentBodyVariant(agent_variant_index);
            const std::uint32_t head_idx = UnpackAgentHeadVariant(agent_variant_index);

            auto try_pass_a = [&]() -> std::optional<LoadedSkinnedActorBundle> {
                constexpr std::size_t kMaxCheckedHeadedVariants = 16U;
                const std::size_t target_variant =
                    static_cast<std::size_t>(body_idx) % kMaxCheckedHeadedVariants;
                std::vector<std::size_t> matched_headed_indices;
                matched_headed_indices.reserve(target_variant + 1U);
                for (const std::size_t idx : skl_order)
                {
                    const MemberRef& skl_ref = skl_refs[idx];
                    if (!skl_ref.from_shared_scope || is_generic_npc_stem(skl_ref.stem))
                        continue;
                    if (auto assembled = try_assemble_skl(skl_ref, true))
                    {
                        if (matched_headed_indices.size() == target_variant)
                        {
                            // Do not renumber later selections when one is incomplete.
                            if (has_vertical_coverage(*assembled))
                                return assembled;
                            continue;
                        }
                        matched_headed_indices.push_back(idx);
                        if (matched_headed_indices.size() >= kMaxCheckedHeadedVariants)
                            break;
                    }
                }
                if (!matched_headed_indices.empty())
                {
                    const std::size_t wrapped_idx =
                        matched_headed_indices[static_cast<std::size_t>(body_idx) %
                                               matched_headed_indices.size()];
                    if (auto assembled = try_assemble_skl(skl_refs[wrapped_idx], true);
                        assembled && has_vertical_coverage(*assembled))
                        return assembled;
                }
                return std::nullopt;
            };

            // When head_idx == 0U, preserve existing Pass A headed .SKL selection for body_idx
            // (keeping body_idx == 0U bit-exact with Wave 29).
            if (head_idx == 0U)
            {
                if (auto assembled = try_pass_a())
                    return std::move(*assembled);
            }

            // Modular (body, head) composition when head_idx > 0U (or when Pass A found no
            // pre-assembled headed .SKL, e.g. an archive with headless base suits + separate head
            // clusters). Groups compatible body and head pools by normalized skel_filename so neck
            // 9->14 bind seams align cleanly.
            struct SkmPartSummary
            {
                bool valid = false;
                // A garment can follow the neck at its seam. A single shared
                // vertex must not cause the whole garment to move with a head.
                double head_weight = 0.0;
                double other_weight = 0.0;
                bool has_torso = false;
                bool has_arms = false;
                bool has_feet_joint = false;

                [[nodiscard]] bool retain_on_body() const noexcept
                {
                    return head_weight > 0.0 && head_weight <= other_weight &&
                        (has_arms || has_feet_joint || (has_torso && max_z < 1.75F));
                }

                float min_z = std::numeric_limits<float>::infinity();
                float max_z = -std::numeric_limits<float>::infinity();
            };
            std::unordered_map<std::string, SkmPartSummary> skm_part_cache;

            auto inspect_skm_part = [&](const std::string& mstem) -> const SkmPartSummary& {
                if (const auto cached = skm_part_cache.find(mstem); cached != skm_part_cache.end())
                    return cached->second;

                SkmPartSummary summary{};
                const auto it = skm_by_stem.find(mstem);
                if (it != skm_by_stem.end())
                {
                    if (const auto bytes = read_ref(skm_refs[it->second]))
                    {
                        if (const auto skm = retail::DecodeSkmVisualMesh(*bytes, decode_limits);
                            skm && skm->vertex_count > 0U && skm->triangle_count > 0U &&
                            !skm->positions.empty())
                        {
                            for (const asset::Float3IR& pt : skm->positions)
                            {
                                if (!std::isfinite(pt.z))
                                    continue;
                                summary.min_z = std::min(summary.min_z, pt.z);
                                summary.max_z = std::max(summary.max_z, pt.z);
                            }
                            if (std::isfinite(summary.min_z) && std::isfinite(summary.max_z))
                            {
                                summary.valid = true;
                                for (const asset::SkinInfluenceIR& inf : skm->skin_influences)
                                {
                                    const std::size_t count = std::min<std::size_t>(
                                        inf.used_influences,
                                        asset::kMaximumSkinInfluencesPerVertex);
                                    for (std::size_t k = 0U; k < count; ++k)
                                    {
                                        if (!std::isfinite(inf.weights[k]) ||
                                            !(inf.weights[k] > 0.0F))
                                        {
                                            continue;
                                        }
                                        const std::uint32_t j = inf.joint_indices[k];
                                        if (j == 14U)
                                        {
                                            summary.head_weight += inf.weights[k];
                                            continue;
                                        }
                                        summary.other_weight += inf.weights[k];
                                        if (j == 2U || j == 5U || j == 8U || j == 9U ||
                                            j == 10U)
                                        {
                                            summary.has_torso = true;
                                        }
                                        else if (j >= 17U && j <= 20U)
                                            summary.has_arms = true;
                                        else if (j == 12U || j == 16U)
                                            summary.has_feet_joint = true;
                                    }
                                }
                            }
                        }
                    }
                }
                const auto [inserted_it, _] = skm_part_cache.emplace(mstem, summary);
                return inserted_it->second;
            };

            // Identify only the bindings actually swapped. A retained collar
            // cannot make an otherwise identical head into another choice.
            using HeadKey = std::vector<std::pair<std::string, std::string>>;
            // Numeric saves used sorted mesh stems, including blended seams.
            // Keep that identity for slot ordering only, never for assembly.
            using LegacyHeadKey = std::set<std::string>;
            struct ModularBodyEntry
            {
                std::string skel_key;
                std::string skel_filename;
                std::string bon_stem;
                std::vector<retail::SklPartBinding> parts;
                LegacyHeadKey origin_head_sig;
            };
            struct ModularHeadCluster
            {
                HeadKey head_sig;
                std::vector<retail::SklPartBinding> parts;
            };

            struct HeadCatalog
            {
                std::map<LegacyHeadKey, std::size_t> positions;
                std::vector<ModularHeadCluster> slots;
                std::vector<ModularHeadCluster> additional;
                std::set<HeadKey> seen;
            };

            auto try_compose_modular = [&](const bool require_full_multipart,
                                           const bool shared_scope_only)
                -> std::optional<LoadedSkinnedActorBundle> {
                const std::size_t min_parts = require_full_multipart ? 9U : 2U;
                const std::size_t min_tdx = require_full_multipart ? 4U : 0U;
                constexpr std::size_t kMaxInspectedFullManifests = 80U;
                constexpr std::size_t kMaxBodyPoolCap = 16U;
                constexpr std::size_t kMaxHeadPoolCapPerSkel = 24U;

                std::vector<ModularBodyEntry> headed_derived_bodies;
                std::vector<ModularBodyEntry> headless_bodies;
                std::set<std::string> seen_body_sigs;
                std::unordered_map<std::string, HeadCatalog> head_pools_by_skel;

                std::size_t inspected_manifests = 0U;
                for (const std::size_t idx : skl_order)
                {
                    if (inspected_manifests >= kMaxInspectedFullManifests)
                        break;
                    const MemberRef& skl_ref = skl_refs[idx];
                    if (shared_scope_only && !skl_ref.from_shared_scope)
                        continue;
                    if (is_generic_npc_stem(skl_ref.stem))
                        continue;

                    const auto skl_bytes = read_ref(skl_ref);
                    if (!skl_bytes)
                        continue;
                    const auto manifest = retail::DecodeSklManifest(*skl_bytes, decode_limits);
                    if (!manifest || manifest->parts.size() < min_parts)
                        continue;

                    std::string skel_stem;
                    std::string skel_ext;
                    extract_stem_and_ext(manifest->skel_filename, skel_stem, skel_ext);
                    if (skel_stem.empty() && !skel_refs.empty())
                        skel_stem = skel_refs.front().stem;
                    const std::string skel_key =
                        skel_stem.empty() ? std::string{"DEFAULT_SKEL"} : skel_stem;

                    std::vector<retail::SklPartBinding> body_parts;
                    std::vector<retail::SklPartBinding> head_parts;
                    std::vector<std::string> body_sig_tokens;
                    HeadKey head_sig;
                    LegacyHeadKey legacy_head_sig;
                    std::set<std::string> unique_tdx;
                    bool body_has_torso = false;
                    bool body_has_arms = false;
                    bool body_has_feet_joint = false;
                    float body_min_z = std::numeric_limits<float>::infinity();
                    float head_max_z = -std::numeric_limits<float>::infinity();

                    // Keep the original catalog entry when no independent
                    // head can meet the height gate. In particular, a blended
                    // one-piece model must not become a headless base suit.
                    const bool has_separate_head = std::any_of(
                        manifest->parts.begin(), manifest->parts.end(), [&](const auto& part) {
                            std::string stem;
                            std::string ext;
                            extract_stem_and_ext(part.skm_name, stem, ext);
                            if (stem.empty())
                                return false;
                            const auto& sum = inspect_skm_part(stem);
                            return sum.valid && sum.head_weight > 0.0 && !sum.retain_on_body() &&
                                sum.max_z >= 1.75F;
                        });

                    for (const retail::SklPartBinding& part : manifest->parts)
                    {
                        std::string mstem;
                        std::string mext;
                        extract_stem_and_ext(part.skm_name, mstem, mext);
                        if (mstem.empty())
                            continue;
                        const SkmPartSummary& sum = inspect_skm_part(mstem);
                        if (!sum.valid)
                            continue;

                        std::string tstem;
                        if (!part.tdx_name.empty())
                        {
                            std::string text;
                            extract_stem_and_ext(part.tdx_name, tstem, text);
                            if (tdx_by_stem.find(tstem) != tdx_by_stem.end())
                                unique_tdx.insert(tstem);
                        }

                        if (sum.head_weight > 0.0)
                        {
                            legacy_head_sig.insert(mstem);
                            if (!has_separate_head || !sum.retain_on_body())
                            {
                                head_sig.emplace_back(std::move(mstem), std::move(tstem));
                                head_parts.push_back(part);
                                head_max_z = std::max(head_max_z, sum.max_z);
                            }
                            else
                            {
                                body_parts.push_back(part);
                            }
                        }
                        else
                        {
                            body_parts.push_back(part);
                            body_sig_tokens.push_back(mstem + ":" + tstem);
                            body_has_torso = body_has_torso || sum.has_torso;
                            body_has_arms = body_has_arms || sum.has_arms;
                            body_has_feet_joint = body_has_feet_joint || sum.has_feet_joint;
                            body_min_z = std::min(body_min_z, sum.min_z);
                        }
                    }

                    const std::size_t resolvable_parts = body_parts.size() + head_parts.size();
                    if (resolvable_parts < min_parts || unique_tdx.size() < min_tdx)
                        continue;

                    ++inspected_manifests;

                    const bool body_complete =
                        !body_parts.empty() && body_has_torso && body_has_arms &&
                        (body_has_feet_joint || body_min_z <= -2.8F);
                    if (!body_complete)
                        continue;

                    std::sort(body_sig_tokens.begin(), body_sig_tokens.end());
                    body_sig_tokens.erase(
                        std::unique(body_sig_tokens.begin(), body_sig_tokens.end()),
                        body_sig_tokens.end());
                    std::string body_sig = skel_key + "|";
                    for (const std::string& tok : body_sig_tokens)
                    {
                        body_sig += tok;
                        body_sig.push_back('+');
                    }

                    if (head_parts.empty())
                    {
                        if (headless_bodies.size() < kMaxBodyPoolCap &&
                            seen_body_sigs.insert(body_sig).second)
                        {
                            headless_bodies.push_back(ModularBodyEntry{
                                .skel_key = skel_key,
                                .skel_filename = manifest->skel_filename,
                                .bon_stem = manifest->bon_stem,
                                .parts = std::move(body_parts),
                                .origin_head_sig = {},
                            });
                        }
                    }
                    else if (head_max_z >= 1.75F)
                    {
                        auto& catalog = head_pools_by_skel[skel_key];
                        const bool first_binding = catalog.seen.insert(head_sig).second;
                        if (catalog.slots.size() < kMaxHeadPoolCapPerSkel &&
                            catalog.positions.emplace(legacy_head_sig, catalog.slots.size()).second)
                        {
                            catalog.slots.push_back({std::move(head_sig), std::move(head_parts)});
                        }
                        else if (first_binding && catalog.additional.size() < kMaxHeadPoolCapPerSkel)
                        {
                            catalog.additional.push_back({std::move(head_sig), std::move(head_parts)});
                        }

                        if (headed_derived_bodies.size() < kMaxBodyPoolCap &&
                            seen_body_sigs.insert(body_sig).second)
                        {
                            headed_derived_bodies.push_back(ModularBodyEntry{
                                .skel_key = skel_key,
                                .skel_filename = manifest->skel_filename,
                                .bon_stem = manifest->bon_stem,
                                .parts = std::move(body_parts),
                                .origin_head_sig = std::move(legacy_head_sig),
                            });
                        }
                    }
                }

                // Retain only bodies whose skeleton has at least one compatible head cluster.
                // Keep headed_derived_bodies[0] at slot 0 so PackAgentVariant(0, 1) swaps ONLY
                // the head relative to PackAgentVariant(0, 0), while including distinct headless
                // base-suit bodies and additional distinct headed-derived bodies within the pool.
                std::vector<ModularBodyEntry> body_pool;
                body_pool.reserve(kMaxBodyPoolCap);
                auto has_compatible_heads = [&](const ModularBodyEntry& entry) -> bool {
                    const auto it = head_pools_by_skel.find(entry.skel_key);
                    return it != head_pools_by_skel.end() && !it->second.slots.empty();
                };

                constexpr std::size_t kPrimaryHeadedBodySlice = 8U;
                std::size_t added_headed = 0U;
                std::size_t next_headed_idx = 0U;
                for (; next_headed_idx < headed_derived_bodies.size(); ++next_headed_idx)
                {
                    if (added_headed >= kPrimaryHeadedBodySlice ||
                        body_pool.size() >= kMaxBodyPoolCap)
                    {
                        break;
                    }
                    if (has_compatible_heads(headed_derived_bodies[next_headed_idx]))
                    {
                        body_pool.push_back(std::move(headed_derived_bodies[next_headed_idx]));
                        ++added_headed;
                    }
                }
                for (ModularBodyEntry& entry : headless_bodies)
                {
                    if (body_pool.size() >= kMaxBodyPoolCap)
                        break;
                    if (has_compatible_heads(entry))
                        body_pool.push_back(std::move(entry));
                }
                for (std::size_t i = next_headed_idx;
                     i < headed_derived_bodies.size() && body_pool.size() < kMaxBodyPoolCap; ++i)
                {
                    if (has_compatible_heads(headed_derived_bodies[i]))
                        body_pool.push_back(std::move(headed_derived_bodies[i]));
                }

                if (body_pool.empty())
                    return std::nullopt;

                const ModularBodyEntry& chosen_body =
                    body_pool[static_cast<std::size_t>(body_idx) % body_pool.size()];
                const auto head_it = head_pools_by_skel.find(chosen_body.skel_key);
                if (head_it == head_pools_by_skel.end() || head_it->second.slots.empty())
                    return std::nullopt;
                auto& catalog = head_it->second;
                auto& head_pool = catalog.slots;

                // Saved head numbers are relative to this body's own head.
                // Rotate before appending choices so the original wrap across
                // the end of the catalog still precedes any new materials.
                const auto origin = catalog.positions.find(chosen_body.origin_head_sig);
                const bool relative = head_idx > 0U && origin != catalog.positions.end();
                if (relative)
                {
                    std::rotate(head_pool.begin(),
                        head_pool.begin() + static_cast<std::ptrdiff_t>(origin->second),
                        head_pool.end());
                }

                // Preserve the first slot of each distinct face. Only redundant
                // seam aliases can be reused for additional material bindings.
                std::set<HeadKey> reserved;
                std::vector<std::size_t> aliases;
                for (std::size_t hi = 0U; hi < head_pool.size(); ++hi)
                {
                    if (!reserved.insert(head_pool[hi].head_sig).second)
                        aliases.push_back(hi);
                }
                auto alias = aliases.begin();
                for (auto& extra : catalog.additional)
                {
                    if (!reserved.insert(extra.head_sig).second)
                        continue;
                    if (alias != aliases.end())
                        head_pool[*alias++] = std::move(extra);
                    else if (head_pool.size() < kMaxHeadPoolCapPerSkel)
                        head_pool.push_back(std::move(extra));
                }

                const std::size_t first = relative && head_pool.size() > 1U ? 1U : 0U;
                const std::size_t offset = head_idx > 0U ? head_idx - 1U : 0U;
                const std::size_t base_head_slot = first + offset % (head_pool.size() - first);

                const auto skeleton = load_skeleton_by_name(chosen_body.skel_filename);
                for (std::size_t attempt = 0U; attempt < head_pool.size(); ++attempt)
                {
                    const ModularHeadCluster& chosen_head =
                        head_pool[(base_head_slot + attempt) % head_pool.size()];
                    const std::size_t head_count =
                        std::min<std::size_t>(chosen_head.parts.size(), kMaxActorParts / 2U);
                    const std::size_t body_cap = kMaxActorParts - head_count;
                    const std::size_t body_count =
                        std::min<std::size_t>(chosen_body.parts.size(), body_cap);

                    std::vector<std::string> skm_names;
                    std::vector<std::string> tdx_names;
                    skm_names.reserve(body_count + head_count);
                    tdx_names.reserve(body_count + head_count);
                    for (std::size_t bi = 0U; bi < body_count; ++bi)
                    {
                        skm_names.push_back(chosen_body.parts[bi].skm_name);
                        tdx_names.push_back(chosen_body.parts[bi].tdx_name);
                    }
                    for (std::size_t hi = 0U; hi < head_count; ++hi)
                    {
                        skm_names.push_back(chosen_head.parts[hi].skm_name);
                        tdx_names.push_back(chosen_head.parts[hi].tdx_name);
                    }

                    if (auto assembled = assemble_from_skm_list(
                            skm_names, tdx_names, skeleton, chosen_body.bon_stem))
                    {
                        if (is_headed_full_body(*assembled) && has_vertical_coverage(*assembled))
                            return assembled;
                    }
                }
                return std::nullopt;
            };

            if (auto composed = try_compose_modular(true, true))
                return std::move(*composed);
            if (auto composed = try_compose_modular(true, false))
                return std::move(*composed);
            if (auto composed = try_compose_modular(false, false))
                return std::move(*composed);

            if (head_idx > 0U)
            {
                if (auto fallback_a = try_pass_a())
                    return std::move(*fallback_a);
            }
        }
        // Pass B: explicit target_stem lookup or general fallback across ranked .SKL manifests.
        // Prefer vertically continuous figures during automatic fallback, but retain the first
        // assembled .SKL rather than downgrading to a standalone .SKM without .BON scales.
        std::optional<LoadedSkinnedActorBundle> first_assembled_skl;
        for (const std::size_t idx : skl_order)
        {
            const MemberRef& skl_ref = skl_refs[idx];
            if (!target_stem.empty() && skl_ref.stem != target_stem)
                continue;
            if (auto assembled = try_assemble_skl(skl_ref, false))
            {
                if (!target_stem.empty() || has_vertical_coverage(*assembled))
                    return std::move(*assembled);
                if (!first_assembled_skl)
                    first_assembled_skl = std::move(*assembled);
            }
        }
        if (first_assembled_skl)
            return std::move(*first_assembled_skl);

        // 2. Fallback: standalone .SKM (matching target_stem when requested, else first valid).
        const auto fallback_skel = load_skeleton_by_name({});
        for (const MemberRef& mref : skm_refs)
        {
            if (!target_stem.empty() && mref.stem != target_stem)
                continue;
            if (auto assembled = assemble_from_skm_list({mref.stem}, {}, fallback_skel, {}))
                return std::move(*assembled);
        }

        return std::unexpected(Error(GameDataErrorCode::MissingRequiredFile,
            "no decodable skinned actor bundle found in mounted level or shared archives"));
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "allocation failed while loading skinned actor bundle"));
    }
}

std::expected<std::vector<LoadedWeaponMesh>, GameDataError>
GameDataService::LoadWeaponPreviewMeshes(
    const std::string_view level_code, const std::size_t max_weapons) const
{
    if (!impl_)
    {
        return std::unexpected(
            Error(GameDataErrorCode::ForeignService, "game-data service has no mounted source"));
    }
    const auto normalized_level = NormalizeLevelCode(level_code);
    if (!normalized_level)
        return std::unexpected(normalized_level.error());
    if (max_weapons == 0U)
        return std::vector<LoadedWeaponMesh>{};

    static constexpr std::uint32_t kMaxHogDepth = 3U;
    static constexpr std::size_t kMaxScopeFiles = 8192U;
    static constexpr std::size_t kMaxIndexedMembers = 32'768U;
    static constexpr std::uint64_t kMaxMemberReadBytes = 16ULL * 1024ULL * 1024ULL;
    static constexpr std::uint64_t kMaxGunReadBytes = 1ULL * 1024ULL * 1024ULL;
    static constexpr std::size_t kHardMaxWeapons = 16U;
    static constexpr std::size_t kMaxCandidatePool = 24U;
    static constexpr std::size_t kMaxDecodedGunEntries = 128U;
    static constexpr std::size_t kMaxTdxCandidatesPerStem = 8U;
    static constexpr std::size_t kMaxWeaponVertices = 4096U;
    const std::size_t target_max = std::min<std::size_t>(max_weapons, kHardMaxWeapons);

    struct MemberRef
    {
        std::string vfs_path;
        std::uint64_t offset = 0U;
        std::uint64_t size = 0U;
        std::string stem;
        bool from_shared_scope = false;
    };

    struct VfsReadContext
    {
        const vfs::VirtualFileSystem* files = nullptr;
        std::string path;
    };

    auto read_exact_cb = [](void* ctx_ptr, const std::uint64_t off,
                            const std::span<std::byte> out) -> std::expected<void, std::string> {
        const auto& ctx = *static_cast<const VfsReadContext*>(ctx_ptr);
        return ctx.files->ReadRange(ctx.path, off, out);
    };

    auto to_upper_ascii = [](const std::string_view sv) {
        std::string out;
        out.reserve(sv.size());
        for (const char ch : sv)
        {
            if (ch >= 'a' && ch <= 'z')
                out.push_back(static_cast<char>(ch - 'a' + 'A'));
            else
                out.push_back(ch);
        }
        return out;
    };

    auto extract_stem_and_ext = [&](const std::string_view raw_name, std::string& out_stem,
                                    std::string& out_ext) {
        std::string_view base = raw_name;
        const std::size_t slash = base.find_last_of("/\\");
        if (slash != std::string_view::npos)
            base.remove_prefix(slash + 1U);
        const std::size_t dot = base.find_last_of('.');
        if (dot == std::string_view::npos || dot == 0U)
        {
            out_stem = to_upper_ascii(base);
            out_ext.clear();
        }
        else
        {
            out_stem = to_upper_ascii(base.substr(0U, dot));
            out_ext = to_upper_ascii(base.substr(dot));
        }
    };

    std::vector<MemberRef> skl_refs;
    std::vector<MemberRef> skm_refs;
    std::unordered_map<std::string, std::size_t> skm_by_stem;
    std::vector<MemberRef> tdx_refs;
    std::unordered_map<std::string, std::vector<std::size_t>> tdx_indices_by_stem;
    std::vector<MemberRef> gun_refs;
    std::size_t total_indexed = 0U;

    auto record_member = [&](const std::string& vfs_path, const std::uint64_t off,
                             const std::uint64_t sz, const std::string_view name,
                             const bool from_shared_scope) {
        if (total_indexed >= kMaxIndexedMembers || sz == 0U || sz > kMaxMemberReadBytes)
            return;
        std::string stem;
        std::string ext;
        extract_stem_and_ext(name, stem, ext);
        if (stem.empty())
            return;
        if (ext == ".SKL")
        {
            skl_refs.push_back(MemberRef{vfs_path, off, sz, std::move(stem), from_shared_scope});
            ++total_indexed;
        }
        else if (ext == ".SKM")
        {
            const std::size_t idx = skm_refs.size();
            skm_by_stem.try_emplace(stem, idx);
            skm_refs.push_back(MemberRef{vfs_path, off, sz, std::move(stem), from_shared_scope});
            ++total_indexed;
        }
        else if (ext == ".TDX")
        {
            const std::size_t idx = tdx_refs.size();
            auto& bucket = tdx_indices_by_stem[stem];
            if (bucket.size() < kMaxTdxCandidatesPerStem)
                bucket.push_back(idx);
            tdx_refs.push_back(MemberRef{vfs_path, off, sz, std::move(stem), from_shared_scope});
            ++total_indexed;
        }
        else if (ext == ".GUN")
        {
            gun_refs.push_back(MemberRef{vfs_path, off, sz, std::move(stem), from_shared_scope});
            ++total_indexed;
        }
    };

    auto scan_hog_recursive = [&](auto&& self, VfsReadContext& ctx, const std::uint64_t root_size,
                                  const std::uint64_t base_off, const std::uint64_t span_size,
                                  const std::uint32_t depth,
                                  const bool from_shared_scope) -> void {
        if (depth >= kMaxHogDepth || total_indexed >= kMaxIndexedMembers)
            return;
        const archive::HogReadSource read_src{
            .size = root_size,
            .context = &ctx,
            .read_exact = read_exact_cb,
        };
        auto idx = (depth == 0U)
                       ? archive::HogIndex::Open(read_src)
                       : archive::HogIndex::OpenRange(
                             read_src, archive::HogFileRange{.offset = base_off, .size = span_size});
        if (!idx)
            return;
        for (const archive::HogEntry& entry : idx->entries())
        {
            if (total_indexed >= kMaxIndexedMembers)
                break;
            if (entry.offset > span_size || entry.size > span_size - entry.offset)
                continue;
            const std::uint64_t child_off = base_off + entry.offset;
            std::string estem;
            std::string eext;
            extract_stem_and_ext(entry.name, estem, eext);
            if (eext == ".HOG")
                self(self, ctx, root_size, child_off, entry.size, depth + 1U, from_shared_scope);
            else
                record_member(ctx.path, child_off, entry.size, entry.name, from_shared_scope);
        }
    };

    auto scan_scope = [&](const std::string& scope_prefix, const bool from_shared_scope) {
        const auto listed = impl_->files.ListFileEntries(scope_prefix, kMaxScopeFiles);
        if (!listed)
            return;
        for (const vfs::VfsFileEntry& entry : *listed)
        {
            if (total_indexed >= kMaxIndexedMembers)
                break;
            if (entry.game_path.size() <= scope_prefix.size() ||
                entry.game_path[scope_prefix.size()] != '/')
            {
                continue;
            }
            std::string estem;
            std::string eext;
            extract_stem_and_ext(entry.game_path, estem, eext);
            if (eext == ".HOG")
            {
                VfsReadContext ctx{.files = &impl_->files, .path = entry.game_path};
                scan_hog_recursive(scan_hog_recursive, ctx, entry.byte_size, 0U, entry.byte_size,
                    0U, from_shared_scope);
            }
            else
            {
                record_member(
                    entry.game_path, 0U, entry.byte_size, entry.game_path, from_shared_scope);
            }
        }
    };

    try
    {
        scan_scope("GAMEDATA/" + *normalized_level, false);
        scan_scope("GAMEDATA/COMMON", true);
        scan_scope("GAMEDATA/SHARED", true);

        auto read_ref = [&](const MemberRef& ref,
                            const std::optional<std::uint64_t> cap = std::nullopt)
            -> std::optional<std::vector<std::byte>> {
            const std::uint64_t effective_cap = cap.value_or(kMaxMemberReadBytes);
            if (ref.size == 0U || ref.size > effective_cap)
                return std::nullopt;
            std::vector<std::byte> buf(static_cast<std::size_t>(ref.size));
            if (!impl_->files.ReadRange(ref.vfs_path, ref.offset, buf))
                return std::nullopt;
            return buf;
        };

        const asset::DecodeLimits decode_limits = impl_->config.decode_limits;

        // Strict weapon stem-key expander (zero retail asset strings): requires >= 4-char
        // stripped stems and strips ONLY explicit weapon prefixes ("WEAPON_", "WEAP_", "WPN_",
        // "GUN_", "W_"), LOD/quality suffixes ("_LOD*", "_HI", "_LO"), and trailing digits/'_'
        // so generic world-prop prefixes ("OBJ_", "ITEM_", "MODEL_", "MESH_", "G_") and short
        // 2..3-char tokens never fuzzy-collide with .GUN rigs.
        static constexpr std::size_t kMinStrippedWeaponKeyLength = 4U;
        auto expand_gun_stem_keys = [](const std::string& raw_stem) {
            std::vector<std::string> keys;
            if (raw_stem.empty())
                return keys;
            auto push_stripped = [&](const std::string& candidate) {
                if (candidate.size() < kMinStrippedWeaponKeyLength)
                    return;
                if (std::find(keys.begin(), keys.end(), candidate) == keys.end())
                    keys.push_back(candidate);
            };
            push_stripped(raw_stem);

            std::string cur = raw_stem;
            for (int pass = 0; pass < 4 && cur.size() >= kMinStrippedWeaponKeyLength; ++pass)
            {
                const std::string before = cur;

                for (const std::string_view prefix :
                     {"WEAPON_", "WEAP_", "WPN_", "GUN_", "W_"})
                {
                    if (cur.size() >= prefix.size() + kMinStrippedWeaponKeyLength &&
                        std::string_view(cur).starts_with(prefix))
                    {
                        cur.erase(0U, prefix.size());
                        push_stripped(cur);
                        break;
                    }
                }

                for (const std::string_view suffix :
                     {"_LOD0", "_LOD1", "_LOD2", "_LOD", "_HI", "_LO"})
                {
                    if (cur.size() >= suffix.size() + kMinStrippedWeaponKeyLength &&
                        std::string_view(cur).ends_with(suffix))
                    {
                        cur.resize(cur.size() - suffix.size());
                        push_stripped(cur);
                        break;
                    }
                }

                {
                    std::size_t trim = cur.size();
                    while (trim > 0U && cur[trim - 1U] >= '0' && cur[trim - 1U] <= '9')
                        --trim;
                    if (trim < cur.size() && trim >= kMinStrippedWeaponKeyLength + 1U &&
                        cur[trim - 1U] == '_')
                    {
                        cur.resize(trim - 1U);
                        push_stripped(cur);
                    }
                    else if (trim < cur.size() && trim >= kMinStrippedWeaponKeyLength)
                    {
                        cur.resize(trim);
                        push_stripped(cur);
                    }
                }
                while (cur.size() > kMinStrippedWeaponKeyLength && cur.back() == '_')
                {
                    cur.pop_back();
                    push_stripped(cur);
                }

                if (cur == before)
                    break;
            }
            return keys;
        };

        struct GunInfo
        {
            std::string stem;
            std::optional<float> barrel_span;
            WeaponMeshArchetype archetype = WeaponMeshArchetype::Unknown;
            bool from_shared_scope = false;
        };

        std::sort(gun_refs.begin(), gun_refs.end(), [](const MemberRef& a, const MemberRef& b) {
            if (a.from_shared_scope != b.from_shared_scope)
                return !a.from_shared_scope;
            if (a.stem != b.stem)
                return a.stem < b.stem;
            if (a.vfs_path != b.vfs_path)
                return a.vfs_path < b.vfs_path;
            return a.offset < b.offset;
        });

        std::vector<GunInfo> gun_infos;
        std::unordered_map<std::string, std::size_t> gun_exact_by_stem;
        std::unordered_map<std::string, std::size_t> gun_fuzzy_by_key;
        for (const MemberRef& gref : gun_refs)
        {
            if (gun_infos.size() >= kMaxDecodedGunEntries)
                break;
            if (gun_exact_by_stem.contains(gref.stem))
                continue;
            GunInfo info{};
            info.stem = gref.stem;
            info.from_shared_scope = gref.from_shared_scope;
            if (const auto gbytes = read_ref(gref, kMaxGunReadBytes))
            {
                if (const auto rig = retail::DecodeGunRig(*gbytes, decode_limits))
                {
                    const float span = retail::ComputeGunRigBarrelSpan(*rig);
                    if (std::isfinite(span) && span >= 0.0F)
                    {
                        info.barrel_span = span;
                        info.archetype = ClassifyWeaponArchetypeFromBarrelSpan(span);
                    }
                }
            }
            const std::size_t gidx = gun_infos.size();
            gun_exact_by_stem.emplace(info.stem, gidx);
            for (const std::string& key : expand_gun_stem_keys(info.stem))
                gun_fuzzy_by_key.try_emplace(key, gidx);
            gun_infos.push_back(std::move(info));
        }

        auto match_gun_info = [&](const std::string& raw_stem) -> const GunInfo* {
            if (raw_stem.empty() || gun_infos.empty())
                return nullptr;
            if (const auto exact = gun_exact_by_stem.find(raw_stem);
                exact != gun_exact_by_stem.end())
            {
                return &gun_infos[exact->second];
            }
            const std::vector<std::string> keys = expand_gun_stem_keys(raw_stem);
            for (const std::string& key : keys)
            {
                if (const auto it = gun_exact_by_stem.find(key); it != gun_exact_by_stem.end())
                    return &gun_infos[it->second];
            }
            for (const std::string& key : keys)
            {
                if (const auto it = gun_fuzzy_by_key.find(key); it != gun_fuzzy_by_key.end())
                    return &gun_infos[it->second];
            }
            return nullptr;
        };

        // Collect all .SKM part stems referenced by non-.GUN multi-part .SKL manifests (>= 3
        // parts) so character body parts and multi-pouch belt/harness subparts are excluded,
        // while keeping strictly .GUN-matched .SKL manifests for Pass 0a weapon assembly.
        struct GunSklCandidate
        {
            std::size_t skl_index = 0U;
            const GunInfo* gun = nullptr;
        };

        std::set<std::string> humanoid_skm_stems;
        std::vector<GunSklCandidate> gun_skl_candidates;
        std::unordered_map<std::string, std::vector<std::string>> skm_bound_tdx_stems;
        // Differently named wrappers can still identify the material for an
        // exact rig-backed part. Bound the map by the existing rig index.
        // An empty value marks a conflict and cannot be revived by later rows.
        std::unordered_map<std::string, std::string> wrapper_tdx_by_part;
        auto record_skm_tdx_binding = [&](const std::string& pstem, const std::string& tstem) {
            if (pstem.empty() || tstem.empty())
                return;
            auto& list = skm_bound_tdx_stems[pstem];
            if (list.size() < 4U && std::find(list.begin(), list.end(), tstem) == list.end())
                list.push_back(tstem);
        };

        for (std::size_t si = 0U; si < skl_refs.size(); ++si)
        {
            const MemberRef& skl_ref = skl_refs[si];
            if (const GunInfo* matched_gun = match_gun_info(skl_ref.stem))
            {
                if (const auto bytes = read_ref(skl_ref))
                {
                    if (const auto manifest = retail::DecodeSklManifest(*bytes, decode_limits))
                    {
                        for (const retail::SklPartBinding& part : manifest->parts)
                        {
                            std::string pstem;
                            std::string pext;
                            extract_stem_and_ext(part.skm_name, pstem, pext);
                            std::string tstem;
                            std::string text;
                            extract_stem_and_ext(part.tdx_name, tstem, text);
                            record_skm_tdx_binding(pstem, tstem);
                        }
                    }
                }
                gun_skl_candidates.push_back(
                    GunSklCandidate{.skl_index = si, .gun = matched_gun});
                continue;
            }

            const auto bytes = read_ref(skl_ref);
            if (!bytes)
                continue;
            const auto manifest = retail::DecodeSklManifest(*bytes, decode_limits);
            if (!manifest)
                continue;

            const bool multipart = manifest->parts.size() >= 3U;
            for (const retail::SklPartBinding& part : manifest->parts)
            {
                std::string pstem;
                std::string pext;
                extract_stem_and_ext(part.skm_name, pstem, pext);
                if (gun_exact_by_stem.contains(pstem))
                {
                    std::string material;
                    std::string ext;
                    extract_stem_and_ext(part.tdx_name, material, ext);
                    if (!material.empty() && (ext.empty() || ext == ".TDX"))
                    {
                        const auto [it, added] = wrapper_tdx_by_part.try_emplace(pstem, material);
                        if (!added && it->second != material)
                            it->second.clear();
                    }
                }
                if (multipart && !pstem.empty())
                    humanoid_skm_stems.insert(std::move(pstem));
            }
            if (multipart && !manifest->shadow_skm.empty())
            {
                std::string sstem;
                std::string sext;
                extract_stem_and_ext(manifest->shadow_skm, sstem, sext);
                if (!sstem.empty())
                    humanoid_skm_stems.insert(std::move(sstem));
            }
        }

        auto collect_matching_tdx_indices = [&](const std::string& raw_stem) {
            std::vector<std::size_t> out;
            if (raw_stem.empty())
                return out;
            auto try_append_exact = [&](const std::string& lookup_stem) {
                const auto exact = tdx_indices_by_stem.find(lookup_stem);
                if (exact == tdx_indices_by_stem.end())
                    return;
                for (const std::size_t tidx : exact->second)
                {
                    if (out.size() >= kMaxTdxCandidatesPerStem)
                        return;
                    if (std::find(out.begin(), out.end(), tidx) == out.end())
                        out.push_back(tidx);
                }
            };
            try_append_exact(raw_stem);
            if (raw_stem.size() >= kMinStrippedWeaponKeyLength)
                try_append_exact(raw_stem + "_TEX");
            for (const std::string& key : expand_gun_stem_keys(raw_stem))
            {
                try_append_exact(key);
                try_append_exact(key + "_TEX");
            }
            return out;
        };

        auto has_any_tdx_candidate_for_skm = [&](const std::string& skm_stem,
                                                 const GunInfo* const gun) -> bool {
            if (const auto bound = skm_bound_tdx_stems.find(skm_stem);
                bound != skm_bound_tdx_stems.end())
            {
                for (const std::string& tstem : bound->second)
                {
                    if (!collect_matching_tdx_indices(tstem).empty())
                        return true;
                }
            }
            if (!collect_matching_tdx_indices(skm_stem).empty())
                return true;
            if (gun != nullptr && !collect_matching_tdx_indices(gun->stem).empty())
                return true;
            return false;
        };

        auto decode_tdx_at_index =
            [&](const std::size_t tdx_idx) -> std::optional<OwnedRgba8Texture> {
            const auto bytes = read_ref(tdx_refs[tdx_idx]);
            if (!bytes)
                return std::nullopt;
            const auto storage = retail::DecodeTdxTextureStorage(*bytes, decode_limits);
            if (!storage)
                return std::nullopt;
            DiagnosticProjectionPolicy policy{};
            policy.block_index = 0U;
            policy.plane_index = 0U;
            policy.packed24_rgb_order = DiagnosticRgbOrder::Rgb;
            policy.indexed_channel_order = DiagnosticChannelOrder::Rgba;
            policy.indexed_alpha_scale = DiagnosticAlphaScale::Ps2GsDoubleClamped;
            policy.indexed8_palette_order = DiagnosticPaletteOrder::Ps2Csm1BlockSwap;
            policy.indexed4_nibble_order = DiagnosticNibbleOrder::LowNibbleFirst;
            policy.packed32_channel_order = DiagnosticChannelOrder::Rgba;
            policy.packed32_alpha_scale = DiagnosticAlphaScale::Ps2GsDoubleClamped;
            policy.indexed_packed32_swizzle = DiagnosticSwizzleOrder::Ps2GsPsmct32;
            const auto expanded = ExpandTextureStorageToRgba8(*storage, policy);
            if (!expanded)
                return std::nullopt;
            return *expanded;
        };

        // Validates weapon texture opacity across full sheet and actual vertex UV samples, and
        // normalizes PS2 TCC=0 RGB-only textures (where unused alpha is 0 while RGB carries detail)
        // to opaque 255 so OpaqueCutout fragment clipping never discards solid weapon surfaces.
        auto validate_weapon_texture =
            [](OwnedRgba8Texture& tex,
               const std::span<const std::array<float, 2>> mesh_uvs,
               const bool is_gun_backed) noexcept -> bool {
            const std::size_t total_pixels = tex.rgba8_pixels.size() / 4U;
            if (total_pixels == 0U || tex.width == 0U || tex.height == 0U)
                return false;

            std::size_t opaque_count = 0U;
            std::size_t rgb_lit_count = 0U;
            std::uint8_t max_alpha = 0U;
            for (std::size_t p = 0U; p < total_pixels; ++p)
            {
                const std::uint8_t r = tex.rgba8_pixels[p * 4U + 0U];
                const std::uint8_t g = tex.rgba8_pixels[p * 4U + 1U];
                const std::uint8_t b = tex.rgba8_pixels[p * 4U + 2U];
                const std::uint8_t a = tex.rgba8_pixels[p * 4U + 3U];
                if (a > max_alpha)
                    max_alpha = a;
                if (a >= 128U)
                    ++opaque_count;
                if (r > 8U || g > 8U || b > 8U)
                    ++rgb_lit_count;
            }

            if (max_alpha < 16U && rgb_lit_count * 10U >= total_pixels)
            {
                for (std::size_t p = 0U; p < total_pixels; ++p)
                    tex.rgba8_pixels[p * 4U + 3U] = 255U;
                return true;
            }
            if (opaque_count >= (total_pixels + 1U) / 2U)
                return true;

            if (!mesh_uvs.empty())
            {
                const std::size_t step = std::max<std::size_t>(1U, mesh_uvs.size() / 256U);
                std::size_t uv_valid = 0U;
                std::size_t uv_opaque = 0U;
                std::size_t uv_rgb_lit = 0U;
                for (std::size_t i = 0U; i < mesh_uvs.size(); i += step)
                {
                    const float u = mesh_uvs[i][0];
                    const float v = mesh_uvs[i][1];
                    if (!std::isfinite(u) || !std::isfinite(v))
                        continue;
                    const float uw = u - std::floor(u);
                    const float vw = v - std::floor(v);
                    const auto tx = std::min<std::uint32_t>(
                        tex.width - 1U, static_cast<std::uint32_t>(uw * static_cast<float>(tex.width)));
                    const auto ty = std::min<std::uint32_t>(
                        tex.height - 1U, static_cast<std::uint32_t>(vw * static_cast<float>(tex.height)));
                    const std::size_t pidx =
                        (static_cast<std::size_t>(ty) * static_cast<std::size_t>(tex.width) +
                         static_cast<std::size_t>(tx)) *
                        4U;
                    ++uv_valid;
                    if (tex.rgba8_pixels[pidx + 3U] >= 128U)
                        ++uv_opaque;
                    if (tex.rgba8_pixels[pidx + 0U] > 8U || tex.rgba8_pixels[pidx + 1U] > 8U ||
                        tex.rgba8_pixels[pidx + 2U] > 8U)
                    {
                        ++uv_rgb_lit;
                    }
                }
                const std::size_t min_pct = is_gun_backed ? 30U : 55U;
                if (uv_valid > 0U && uv_opaque * 100U >= uv_valid * min_pct)
                    return true;
                if (is_gun_backed && uv_valid > 0U && uv_rgb_lit * 100U >= uv_valid * 40U &&
                    opaque_count * 10U < total_pixels)
                {
                    for (std::size_t p = 0U; p < total_pixels; ++p)
                        tex.rgba8_pixels[p * 4U + 3U] = 255U;
                    return true;
                }
            }

            return is_gun_backed && (opaque_count * 5U >= total_pixels);
        };

        struct ResolvedWeaponTexture
        {
            std::optional<OwnedRgba8Texture> texture;
            bool had_rejected_candidate = false;
        };

        auto resolve_texture_from_stems =
            [&](const std::span<const std::string> candidate_stems,
                const std::span<const std::array<float, 2>> mesh_uvs,
                const bool is_gun_backed) -> ResolvedWeaponTexture {
            ResolvedWeaponTexture res{};
            std::set<std::size_t> tried_indices;
            for (const std::string& cstem : candidate_stems)
            {
                if (cstem.empty())
                    continue;
                for (const std::size_t tidx : collect_matching_tdx_indices(cstem))
                {
                    if (!tried_indices.insert(tidx).second)
                        continue;
                    auto tex = decode_tdx_at_index(tidx);
                    if (!tex.has_value())
                        continue;
                    if (validate_weapon_texture(*tex, mesh_uvs, is_gun_backed))
                    {
                        res.texture = std::move(tex);
                        res.had_rejected_candidate = false;
                        return res;
                    }
                    res.had_rejected_candidate = true;
                }
            }
            return res;
        };

        struct StandaloneSkmCandidate
        {
            std::size_t skm_index = 0U;
            const GunInfo* gun = nullptr;
            bool has_tdx = false;
        };

        std::vector<StandaloneSkmCandidate> gun_skm_candidates;
        std::vector<StandaloneSkmCandidate> fallback_skm_candidates;
        std::set<std::string> seen_stems;
        for (std::size_t i = 0U; i < skm_refs.size(); ++i)
        {
            const std::string& stem = skm_refs[i].stem;
            if (stem.empty() || !seen_stems.insert(stem).second)
                continue;
            const GunInfo* matched_gun = match_gun_info(stem);
            if (matched_gun == nullptr && humanoid_skm_stems.contains(stem))
                continue;
            const bool has_tdx = has_any_tdx_candidate_for_skm(stem, matched_gun);
            if (matched_gun != nullptr)
            {
                gun_skm_candidates.push_back(StandaloneSkmCandidate{
                    .skm_index = i,
                    .gun = matched_gun,
                    .has_tdx = has_tdx,
                });
            }
            else
            {
                fallback_skm_candidates.push_back(StandaloneSkmCandidate{
                    .skm_index = i,
                    .gun = nullptr,
                    .has_tdx = has_tdx,
                });
            }
        }

        std::stable_sort(gun_skm_candidates.begin(), gun_skm_candidates.end(),
            [](const StandaloneSkmCandidate& a, const StandaloneSkmCandidate& b) noexcept {
                if (a.has_tdx != b.has_tdx)
                    return a.has_tdx;
                return a.skm_index < b.skm_index;
            });
        std::stable_sort(fallback_skm_candidates.begin(), fallback_skm_candidates.end(),
            [&](const StandaloneSkmCandidate& a, const StandaloneSkmCandidate& b) noexcept {
                const bool a_shared = skm_refs[a.skm_index].from_shared_scope;
                const bool b_shared = skm_refs[b.skm_index].from_shared_scope;
                if (a_shared != b_shared)
                    return a_shared;
                if (a.has_tdx != b.has_tdx)
                    return a.has_tdx;
                return a.skm_index < b.skm_index;
            });

        // Checks that at least 65% of triangles belong to a single connected component after
        // welding coincident vertices onto a 1e-3 grid (rejects floating 3-pouch/debris clusters).
        auto has_contiguous_primary_component =
            [](const std::vector<asset::Float3IR>& positions,
               const std::vector<std::uint32_t>& triangle_indices) -> bool {
            const std::size_t vert_count = positions.size();
            const std::size_t tri_count = triangle_indices.size() / 3U;
            if (vert_count == 0U || vert_count > kMaxWeaponVertices || tri_count == 0U)
                return false;

            struct QuantizedVert
            {
                std::int64_t qx = 0;
                std::int64_t qy = 0;
                std::int64_t qz = 0;
                std::uint32_t orig_index = 0U;
            };
            std::vector<QuantizedVert> sorted_verts;
            sorted_verts.reserve(vert_count);
            for (std::size_t i = 0U; i < vert_count; ++i)
            {
                const asset::Float3IR& p = positions[i];
                if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) ||
                    std::abs(p.x) > 1.0e5F || std::abs(p.y) > 1.0e5F || std::abs(p.z) > 1.0e5F)
                {
                    return false;
                }
                sorted_verts.push_back(QuantizedVert{
                    .qx = static_cast<std::int64_t>(std::llround(static_cast<double>(p.x) * 1000.0)),
                    .qy = static_cast<std::int64_t>(std::llround(static_cast<double>(p.y) * 1000.0)),
                    .qz = static_cast<std::int64_t>(std::llround(static_cast<double>(p.z) * 1000.0)),
                    .orig_index = static_cast<std::uint32_t>(i),
                });
            }
            std::sort(sorted_verts.begin(), sorted_verts.end(),
                [](const QuantizedVert& a, const QuantizedVert& b) noexcept {
                    if (a.qx != b.qx)
                        return a.qx < b.qx;
                    if (a.qy != b.qy)
                        return a.qy < b.qy;
                    return a.qz < b.qz;
                });

            std::vector<std::uint32_t> welded(vert_count, 0U);
            std::uint32_t unique_count = 0U;
            for (std::size_t i = 0U; i < sorted_verts.size(); ++i)
            {
                if (i == 0U || sorted_verts[i].qx != sorted_verts[i - 1U].qx ||
                    sorted_verts[i].qy != sorted_verts[i - 1U].qy ||
                    sorted_verts[i].qz != sorted_verts[i - 1U].qz)
                {
                    ++unique_count;
                }
                welded[sorted_verts[i].orig_index] = unique_count - 1U;
            }

            std::vector<std::uint32_t> parent(unique_count);
            for (std::uint32_t i = 0U; i < unique_count; ++i)
                parent[i] = i;

            auto dsu_find = [&](std::uint32_t x) noexcept -> std::uint32_t {
                std::uint32_t root = x;
                while (parent[root] != root)
                    root = parent[root];
                while (parent[x] != root)
                {
                    const std::uint32_t next = parent[x];
                    parent[x] = root;
                    x = next;
                }
                return root;
            };
            auto dsu_unite = [&](const std::uint32_t a, const std::uint32_t b) noexcept {
                const std::uint32_t ra = dsu_find(a);
                const std::uint32_t rb = dsu_find(b);
                if (ra != rb)
                    parent[rb] = ra;
            };

            std::size_t valid_tris = 0U;
            for (std::size_t t = 0U; t < tri_count; ++t)
            {
                const std::uint32_t i0 = triangle_indices[t * 3U + 0U];
                const std::uint32_t i1 = triangle_indices[t * 3U + 1U];
                const std::uint32_t i2 = triangle_indices[t * 3U + 2U];
                if (i0 >= vert_count || i1 >= vert_count || i2 >= vert_count)
                    continue;
                dsu_unite(welded[i0], welded[i1]);
                dsu_unite(welded[i1], welded[i2]);
                ++valid_tris;
            }
            if (valid_tris == 0U)
                return false;

            std::vector<std::uint32_t> comp_tris(unique_count, 0U);
            std::uint32_t max_comp_tris = 0U;
            for (std::size_t t = 0U; t < tri_count; ++t)
            {
                const std::uint32_t i0 = triangle_indices[t * 3U + 0U];
                const std::uint32_t i1 = triangle_indices[t * 3U + 1U];
                const std::uint32_t i2 = triangle_indices[t * 3U + 2U];
                if (i0 >= vert_count || i1 >= vert_count || i2 >= vert_count)
                    continue;
                const std::uint32_t r = dsu_find(welded[i0]);
                const std::uint32_t count = ++comp_tris[r];
                if (count > max_comp_tris)
                    max_comp_tris = count;
            }
            return static_cast<std::uint64_t>(max_comp_tris) * 100ULL >=
                   static_cast<std::uint64_t>(valid_tris) * 65ULL;
        };

        enum class WeaponGeometryTier : std::uint8_t
        {
            GunBacked = 0U,
            FallbackElongated = 1U,
            FallbackCompact = 2U,
        };

        struct WeaponGeometryMetrics
        {
            bool valid = false;
            float smallest_extent = 0.0F;
            float mid_extent = 0.0F;
            float max_extent = 0.0F;
            float aspect = 0.0F;
        };

        auto evaluate_weapon_geometry =
            [&](const std::vector<asset::Float3IR>& positions,
                const std::vector<std::uint32_t>& triangle_indices,
                const WeaponGeometryTier tier) -> WeaponGeometryMetrics {
            WeaponGeometryMetrics metrics{};
            const std::size_t vert_count = positions.size();
            const std::size_t tri_count = triangle_indices.size() / 3U;
            const std::size_t min_verts =
                (tier == WeaponGeometryTier::FallbackElongated)
                    ? 32U
                    : ((tier == WeaponGeometryTier::GunBacked) ? 24U : 8U);
            const std::size_t min_tris =
                (tier == WeaponGeometryTier::FallbackElongated)
                    ? 48U
                    : ((tier == WeaponGeometryTier::GunBacked) ? 24U : 4U);
            if (vert_count < min_verts || vert_count > kMaxWeaponVertices || tri_count < min_tris)
                return metrics;

            float min_x = std::numeric_limits<float>::infinity();
            float min_y = std::numeric_limits<float>::infinity();
            float min_z = std::numeric_limits<float>::infinity();
            float max_x = -std::numeric_limits<float>::infinity();
            float max_y = -std::numeric_limits<float>::infinity();
            float max_z = -std::numeric_limits<float>::infinity();
            for (const asset::Float3IR& p : positions)
            {
                if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                    return metrics;
                min_x = std::min(min_x, p.x);
                min_y = std::min(min_y, p.y);
                min_z = std::min(min_z, p.z);
                max_x = std::max(max_x, p.x);
                max_y = std::max(max_y, p.y);
                max_z = std::max(max_z, p.z);
            }

            std::array<float, 3U> extents{max_x - min_x, max_y - min_y, max_z - min_z};
            std::sort(extents.begin(), extents.end());
            metrics.smallest_extent = extents[0U];
            metrics.mid_extent = extents[1U];
            metrics.max_extent = extents[2U];
            if (!std::isfinite(metrics.smallest_extent) || !std::isfinite(metrics.mid_extent) ||
                !std::isfinite(metrics.max_extent) || metrics.max_extent <= 0.10F)
            {
                return metrics;
            }

            if (tier == WeaponGeometryTier::GunBacked)
            {
                metrics.aspect = metrics.max_extent / std::max(metrics.mid_extent, 0.05F);
                if (!std::isfinite(metrics.aspect) || metrics.max_extent < 0.30F ||
                    metrics.max_extent > 8.00F || metrics.aspect < 1.80F ||
                    metrics.smallest_extent < metrics.max_extent * 0.05F ||
                    metrics.smallest_extent > metrics.max_extent * 0.36F ||
                    (metrics.smallest_extent > metrics.mid_extent * 0.82F &&
                     metrics.aspect < 3.20F))
                {
                    return metrics;
                }
                if (!has_contiguous_primary_component(positions, triangle_indices))
                    return metrics;
                metrics.valid = true;
                return metrics;
            }

            if (tier == WeaponGeometryTier::FallbackElongated)
            {
                metrics.aspect = metrics.max_extent / std::max(metrics.mid_extent, 0.05F);
                if (!std::isfinite(metrics.aspect) || metrics.max_extent < 0.40F ||
                    metrics.max_extent > 8.00F || metrics.aspect < 1.80F ||
                    metrics.smallest_extent < metrics.max_extent * 0.08F ||
                    metrics.smallest_extent > metrics.max_extent * 0.30F ||
                    (metrics.smallest_extent > metrics.mid_extent * 0.82F &&
                     metrics.aspect < 3.20F))
                {
                    return metrics;
                }
                if (!has_contiguous_primary_component(positions, triangle_indices))
                    return metrics;
                metrics.valid = true;
                return metrics;
            }

            // FallbackCompact: rejects bulky squat/radial props (boulders, crates, valves, spools,
            // pinwheels, dishes, drums) while admitting slender compact handheld sidearms/gadgets.
            metrics.aspect = metrics.max_extent / std::max(metrics.mid_extent, 0.03F);
            if (!std::isfinite(metrics.aspect) || metrics.max_extent < 0.15F ||
                metrics.max_extent > 2.20F || metrics.aspect < 1.80F ||
                metrics.smallest_extent < metrics.max_extent * 0.04F ||
                metrics.smallest_extent > metrics.max_extent * 0.36F ||
                (metrics.smallest_extent > metrics.mid_extent * 0.82F && metrics.aspect < 3.20F))
            {
                return metrics;
            }
            if (!has_contiguous_primary_component(positions, triangle_indices))
                return metrics;
            metrics.valid = true;
            return metrics;
        };

        auto classify_archetype_from_geometry =
            [](const WeaponGeometryMetrics& m,
               const bool is_compact_fallback) noexcept -> WeaponMeshArchetype {
            if (m.max_extent < 0.60F ||
                (is_compact_fallback && m.smallest_extent > m.mid_extent * 0.65F &&
                 m.max_extent < 0.75F))
            {
                return WeaponMeshArchetype::Gadget;
            }
            if (m.max_extent < 1.00F || m.aspect < 2.25F)
                return WeaponMeshArchetype::Sidearm;
            if (m.max_extent < 1.45F || m.aspect < 3.00F)
                return WeaponMeshArchetype::Smg;
            if (m.max_extent <= 2.35F && m.aspect <= 5.50F)
                return WeaponMeshArchetype::Carbine;
            return WeaponMeshArchetype::Marksman;
        };

        struct CandidateWeapon
        {
            LoadedWeaponMesh mesh;
            bool standalone = false;
            bool is_gun_backed = false;
            bool from_level_scope = false;
            bool has_texture = false;
            float effective_span = 0.0F;
            std::size_t discovery_order = 0U;
        };

        std::vector<CandidateWeapon> candidates;
        candidates.reserve(kMaxCandidatePool);
        std::set<std::string> selected_stems;

        auto sanitize_weapon_normal = [](const asset::Float3IR& n) noexcept -> asset::Float3IR {
            if (!std::isfinite(n.x) || !std::isfinite(n.y) || !std::isfinite(n.z))
                return asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.0F};
            return n;
        };

        // Pass 0a: assemble .SKL manifests whose stem (or part stem) matches a .GUN rig table.
        for (const GunSklCandidate& cand : gun_skl_candidates)
        {
            if (candidates.size() >= kMaxCandidatePool)
                break;
            const MemberRef& skl_ref = skl_refs[cand.skl_index];
            if (skl_ref.stem.empty() || selected_stems.contains(skl_ref.stem))
                continue;
            const auto skl_bytes = read_ref(skl_ref);
            if (!skl_bytes)
                continue;
            const auto manifest = retail::DecodeSklManifest(*skl_bytes, decode_limits);
            if (!manifest || manifest->parts.empty())
                continue;

            LoadedWeaponMesh combined{};
            combined.stem = skl_ref.stem;
            std::vector<std::string> merged_part_stems;
            std::vector<std::string> texture_candidate_stems;
            auto add_tex_stem = [&](const std::string& tstem) {
                if (!tstem.empty() &&
                    std::find(texture_candidate_stems.begin(), texture_candidate_stems.end(),
                        tstem) == texture_candidate_stems.end())
                {
                    texture_candidate_stems.push_back(tstem);
                }
            };
            bool overflowed = false;
            bool any_part_has_normals = false;

            for (const retail::SklPartBinding& part : manifest->parts)
            {
                std::string pstem;
                std::string pext;
                extract_stem_and_ext(part.skm_name, pstem, pext);
                const auto it = skm_by_stem.find(pstem);
                if (it == skm_by_stem.end())
                    continue;
                const auto bytes = read_ref(skm_refs[it->second]);
                if (!bytes)
                    continue;
                const auto skm = retail::DecodeSkmVisualMesh(*bytes, decode_limits);
                if (!skm || skm->vertex_count == 0U || skm->triangle_count == 0U ||
                    skm->positions.empty())
                {
                    continue;
                }
                const asset::ModelIR part_model = retail::BuildModelIrFromSkm(*skm, std::nullopt);
                if (combined.model.mesh.positions.size() + part_model.mesh.positions.size() >
                    kMaxWeaponVertices)
                {
                    overflowed = true;
                    break;
                }
                const auto base_vertex =
                    static_cast<std::uint32_t>(combined.model.mesh.positions.size());
                combined.model.mesh.positions.insert(combined.model.mesh.positions.end(),
                    part_model.mesh.positions.begin(), part_model.mesh.positions.end());
                for (const std::uint32_t idx : part_model.mesh.triangle_indices)
                    combined.model.mesh.triangle_indices.push_back(base_vertex + idx);
                if (skm->uvs.size() == part_model.mesh.positions.size())
                {
                    combined.uvs.insert(combined.uvs.end(), skm->uvs.begin(), skm->uvs.end());
                }
                else
                {
                    combined.uvs.insert(combined.uvs.end(), part_model.mesh.positions.size(),
                        std::array<float, 2>{0.0F, 0.0F});
                }
                if (skm->normals.size() == part_model.mesh.positions.size())
                {
                    for (const asset::Float3IR& n : skm->normals)
                        combined.normals.push_back(sanitize_weapon_normal(n));
                    if (!skm->normals.empty())
                        any_part_has_normals = true;
                }
                else
                {
                    combined.normals.insert(combined.normals.end(),
                        part_model.mesh.positions.size(),
                        asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.0F});
                }

                if (!part.tdx_name.empty())
                {
                    std::string tstem;
                    std::string text;
                    extract_stem_and_ext(part.tdx_name, tstem, text);
                    add_tex_stem(tstem);
                }
                merged_part_stems.push_back(std::move(pstem));
            }
            const WeaponGeometryMetrics geom = evaluate_weapon_geometry(
                combined.model.mesh.positions, combined.model.mesh.triangle_indices,
                WeaponGeometryTier::GunBacked);
            if (overflowed || !geom.valid)
                continue;

            add_tex_stem(skl_ref.stem);
            if (cand.gun != nullptr)
                add_tex_stem(cand.gun->stem);
            for (const std::string& pstem : merged_part_stems)
            {
                if (const auto bound = skm_bound_tdx_stems.find(pstem);
                    bound != skm_bound_tdx_stems.end())
                {
                    for (const std::string& bstem : bound->second)
                        add_tex_stem(bstem);
                }
                add_tex_stem(pstem);
            }

            ResolvedWeaponTexture resolved_tex =
                resolve_texture_from_stems(texture_candidate_stems, combined.uvs, true);

            if (!any_part_has_normals)
                combined.normals.clear();
            combined.texture = std::move(resolved_tex.texture);
            combined.archetype =
                (cand.gun != nullptr && cand.gun->archetype != WeaponMeshArchetype::Unknown)
                    ? cand.gun->archetype
                    : classify_archetype_from_geometry(geom, false);

            selected_stems.insert(skl_ref.stem);
            if (cand.gun != nullptr)
                selected_stems.insert(cand.gun->stem);
            for (const std::string& pstem : merged_part_stems)
                selected_stems.insert(pstem);

            const bool has_tex = combined.texture.has_value();
            const float eff_span = (cand.gun != nullptr && cand.gun->barrel_span.has_value())
                                       ? *cand.gun->barrel_span
                                       : geom.max_extent;
            const std::size_t order = candidates.size();
            candidates.push_back(CandidateWeapon{
                .mesh = std::move(combined),
                .is_gun_backed = true,
                .from_level_scope = !skl_ref.from_shared_scope,
                .has_texture = has_tex,
                .effective_span = eff_span,
                .discovery_order = order,
            });
        }

        auto try_collect_standalone =
            [&](const std::span<const StandaloneSkmCandidate> skm_list,
                const WeaponGeometryTier tier,
                const std::size_t pool_cap) {
            const bool is_gun_tier = (tier == WeaponGeometryTier::GunBacked);
            const bool is_compact_tier = (tier == WeaponGeometryTier::FallbackCompact);

            for (const StandaloneSkmCandidate& cand : skm_list)
            {
                if (candidates.size() >= pool_cap)
                    break;
                const MemberRef& ref = skm_refs[cand.skm_index];
                if (selected_stems.contains(ref.stem))
                    continue;
                if (cand.gun != nullptr && selected_stems.contains(cand.gun->stem))
                    continue;

                const auto bytes = read_ref(ref);
                if (!bytes)
                    continue;
                const auto skm = retail::DecodeSkmVisualMesh(*bytes, decode_limits);
                if (!skm || skm->vertex_count == 0U || skm->vertex_count > kMaxWeaponVertices ||
                    skm->triangle_count == 0U || skm->positions.empty())
                {
                    continue;
                }

                const WeaponGeometryMetrics geom =
                    evaluate_weapon_geometry(skm->positions, skm->triangle_indices, tier);
                if (!geom.valid)
                    continue;

                std::vector<std::array<float, 2>> item_uvs;
                if (skm->uvs.size() == skm->positions.size())
                    item_uvs = skm->uvs;
                else
                    item_uvs.assign(skm->positions.size(), std::array<float, 2>{0.0F, 0.0F});

                std::vector<std::string> texture_candidate_stems;
                if (const auto bound = skm_bound_tdx_stems.find(ref.stem);
                    bound != skm_bound_tdx_stems.end())
                {
                    for (const std::string& bstem : bound->second)
                        texture_candidate_stems.push_back(bstem);
                }
                texture_candidate_stems.push_back(ref.stem);
                if (cand.gun != nullptr && cand.gun->stem != ref.stem)
                    texture_candidate_stems.push_back(cand.gun->stem);

                ResolvedWeaponTexture resolved_tex =
                    resolve_texture_from_stems(texture_candidate_stems, item_uvs, is_gun_tier);
                if (!is_gun_tier && !resolved_tex.texture.has_value() &&
                    resolved_tex.had_rejected_candidate)
                {
                    continue;
                }

                LoadedWeaponMesh item{};
                item.model = retail::BuildModelIrFromSkm(*skm, std::nullopt);
                if (item_uvs.size() == item.model.mesh.positions.size())
                    item.uvs = std::move(item_uvs);
                else
                    item.uvs.assign(
                        item.model.mesh.positions.size(), std::array<float, 2>{0.0F, 0.0F});
                if (skm->normals.size() == item.model.mesh.positions.size() &&
                    !skm->normals.empty())
                {
                    item.normals.reserve(skm->normals.size());
                    for (const asset::Float3IR& n : skm->normals)
                        item.normals.push_back(sanitize_weapon_normal(n));
                }
                item.texture = std::move(resolved_tex.texture);
                item.stem = ref.stem;
                item.standalone_exact_rig = is_gun_tier && gun_exact_by_stem.contains(ref.stem);
                item.archetype =
                    (cand.gun != nullptr && cand.gun->archetype != WeaponMeshArchetype::Unknown)
                        ? cand.gun->archetype
                        : classify_archetype_from_geometry(geom, is_compact_tier);

                selected_stems.insert(ref.stem);
                if (cand.gun != nullptr)
                    selected_stems.insert(cand.gun->stem);

                const bool has_tex = item.texture.has_value();
                const float eff_span = (cand.gun != nullptr && cand.gun->barrel_span.has_value())
                                           ? *cand.gun->barrel_span
                                           : geom.max_extent;
                const std::size_t order = candidates.size();
                candidates.push_back(CandidateWeapon{
                    .mesh = std::move(item),
                    .standalone = true,
                    .is_gun_backed = is_gun_tier,
                    .from_level_scope = !ref.from_shared_scope,
                    .has_texture = has_tex,
                    .effective_span = eff_span,
                    .discovery_order = order,
                });
            }
        };

        // Pass 0b: standalone .SKM meshes matching a .GUN rig across level and shared scopes.
        if (candidates.size() < kMaxCandidatePool)
            try_collect_standalone(gun_skm_candidates, WeaponGeometryTier::GunBacked, kMaxCandidatePool);

        // Pass 1: non-.GUN elongated firearms only when .GUN-backed weapons yielded < target_max.
        if (candidates.size() < target_max)
            try_collect_standalone(
                fallback_skm_candidates, WeaponGeometryTier::FallbackElongated, target_max);

        // Pass 2: non-.GUN compact sidearm/gadget fallback only when Pass 0+1 yielded < target_max.
        if (candidates.size() < target_max)
            try_collect_standalone(
                fallback_skm_candidates, WeaponGeometryTier::FallbackCompact, target_max);

        if (candidates.empty())
            return std::vector<LoadedWeaponMesh>{};

        // Deterministic slot-class assignment:
        //   Slot 0 = best Primary (Carbine / Marksman / Smg, prioritizing Carbine/Marksman)
        //   Slot 1 = best distinct Sidearm (Sidearm, compact handgun)
        //   Slot 2 = best distinct Gadget/utility (Gadget or compact secondary distinct from 0 & 1)
        auto primary_role_rank = [](const WeaponMeshArchetype a) noexcept -> int {
            switch (a)
            {
            case WeaponMeshArchetype::Carbine:
            case WeaponMeshArchetype::Marksman:
                return 4;
            case WeaponMeshArchetype::Smg:
                return 3;
            case WeaponMeshArchetype::Sidearm:
                return 1;
            case WeaponMeshArchetype::Gadget:
            case WeaponMeshArchetype::Unknown:
                return 0;
            }
            return 0;
        };
        auto sidearm_role_rank = [](const WeaponMeshArchetype a) noexcept -> int {
            switch (a)
            {
            case WeaponMeshArchetype::Sidearm:
                return 4;
            case WeaponMeshArchetype::Gadget:
                return 3;
            case WeaponMeshArchetype::Smg:
                return 2;
            case WeaponMeshArchetype::Carbine:
            case WeaponMeshArchetype::Marksman:
            case WeaponMeshArchetype::Unknown:
                return 1;
            }
            return 0;
        };
        auto gadget_role_rank = [](const WeaponMeshArchetype a) noexcept -> int {
            switch (a)
            {
            case WeaponMeshArchetype::Gadget:
                return 4;
            case WeaponMeshArchetype::Sidearm:
                return 3;
            case WeaponMeshArchetype::Smg:
                return 2;
            case WeaponMeshArchetype::Carbine:
            case WeaponMeshArchetype::Marksman:
            case WeaponMeshArchetype::Unknown:
                return 1;
            }
            return 0;
        };

        std::vector<std::uint8_t> used(candidates.size(), std::uint8_t{0U});
        std::vector<LoadedWeaponMesh> weapons;
        weapons.reserve(std::min<std::size_t>(candidates.size(), target_max));

        auto pick_best_unused = [&](auto&& better) -> bool {
            std::optional<std::size_t> best_idx;
            for (std::size_t i = 0U; i < candidates.size(); ++i)
            {
                if (used[i] != 0U)
                    continue;
                if (!best_idx.has_value() || better(candidates[i], candidates[*best_idx]))
                    best_idx = i;
            }
            if (!best_idx.has_value())
                return false;
            used[*best_idx] = 1U;
            // Resolve only after ranking. A newly found material must not
            // change the selected model, slot or candidate budget.
            auto& selected = candidates[*best_idx];
            auto& mesh = selected.mesh;
            if (selected.standalone && selected.is_gun_backed && !mesh.texture)
            {
                const auto binding = wrapper_tdx_by_part.find(mesh.stem);
                if (binding != wrapper_tdx_by_part.end() && !binding->second.empty())
                {
                    // Only the exact declared name is evidence for this
                    // fallback. Do not expand prefixes or LOD suffixes here.
                    const auto matches = tdx_indices_by_stem.find(binding->second);
                    if (matches != tdx_indices_by_stem.end())
                    {
                        for (const auto index : matches->second)
                        {
                            auto texture = decode_tdx_at_index(index);
                            if (texture && validate_weapon_texture(*texture, mesh.uvs, true))
                            {
                                mesh.texture = std::move(texture);
                                break;
                            }
                        }
                    }
                }
            }
            weapons.push_back(std::move(mesh));
            return true;
        };

        // Slot 0: Primary (.GUN-backed firearms strictly beat non-.GUN fallback meshes; never
        // bias level-HOG props ahead of COMMON/SHARED firearms).
        if (weapons.size() < target_max)
        {
            pick_best_unused([&](const CandidateWeapon& a, const CandidateWeapon& b) noexcept {
                if (a.is_gun_backed != b.is_gun_backed)
                    return a.is_gun_backed;
                const int ar = primary_role_rank(a.mesh.archetype);
                const int br = primary_role_rank(b.mesh.archetype);
                if (ar != br)
                    return ar > br;
                if (a.has_texture != b.has_texture)
                    return a.has_texture;
                if (!a.is_gun_backed && a.from_level_scope != b.from_level_scope)
                    return !a.from_level_scope;
                return a.discovery_order < b.discovery_order;
            });
        }

        // Slot 1: Sidearm (.GUN-backed firearms strictly beat non-.GUN fallback meshes)
        if (weapons.size() < target_max)
        {
            pick_best_unused([&](const CandidateWeapon& a, const CandidateWeapon& b) noexcept {
                if (a.is_gun_backed != b.is_gun_backed)
                    return a.is_gun_backed;
                const int ar = sidearm_role_rank(a.mesh.archetype);
                const int br = sidearm_role_rank(b.mesh.archetype);
                if (ar != br)
                    return ar > br;
                if (a.has_texture != b.has_texture)
                    return a.has_texture;
                if (!a.is_gun_backed && a.from_level_scope != b.from_level_scope)
                    return !a.from_level_scope;
                if (std::fabs(a.effective_span - b.effective_span) > 0.05F)
                    return a.effective_span < b.effective_span;
                return a.discovery_order < b.discovery_order;
            });
        }

        // Slot 2: Gadget / compact secondary
        if (weapons.size() < target_max)
        {
            pick_best_unused([&](const CandidateWeapon& a, const CandidateWeapon& b) noexcept {
                const bool a_gad = (a.mesh.archetype == WeaponMeshArchetype::Gadget);
                const bool b_gad = (b.mesh.archetype == WeaponMeshArchetype::Gadget);
                if (a.is_gun_backed != b.is_gun_backed && !a_gad && !b_gad)
                    return a.is_gun_backed;
                if (a_gad != b_gad)
                    return a_gad;
                if (a.is_gun_backed != b.is_gun_backed)
                    return a.is_gun_backed;
                const int ar = gadget_role_rank(a.mesh.archetype);
                const int br = gadget_role_rank(b.mesh.archetype);
                if (ar != br)
                    return ar > br;
                if (a.has_texture != b.has_texture)
                    return a.has_texture;
                if (!a.is_gun_backed && a.from_level_scope != b.from_level_scope)
                    return !a.from_level_scope;
                if (std::fabs(a.effective_span - b.effective_span) > 0.05F)
                    return a.effective_span < b.effective_span;
                return a.discovery_order < b.discovery_order;
            });
        }

        // Slots 3+: remaining distinct candidates in priority order
        while (weapons.size() < target_max)
        {
            const bool picked =
                pick_best_unused([](const CandidateWeapon& a, const CandidateWeapon& b) noexcept {
                    if (a.is_gun_backed != b.is_gun_backed)
                        return a.is_gun_backed;
                    if (a.has_texture != b.has_texture)
                        return a.has_texture;
                    if (!a.is_gun_backed && a.from_level_scope != b.from_level_scope)
                        return !a.from_level_scope;
                    return a.discovery_order < b.discovery_order;
                });
            if (!picked)
                break;
        }

        return weapons;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(Error(
            GameDataErrorCode::ReadFailed, "allocation failed while loading weapon preview meshes"));
    }
}

std::expected<std::vector<retail::SubCueIR>, GameDataError>
GameDataService::LoadLevelSubtitles(
    const std::string_view level_code, const std::size_t max_cues) const
{
    if (!impl_)
    {
        return std::unexpected(
            Error(GameDataErrorCode::ForeignService, "game-data service has no mounted source"));
    }
    const auto normalized_level = NormalizeLevelCode(level_code);
    if (!normalized_level)
        return std::unexpected(normalized_level.error());
    if (max_cues == 0U)
        return std::vector<retail::SubCueIR>{};

    constexpr std::uint32_t kMaxHogDepth = 3U;
    constexpr std::size_t kMaxScopeFiles = 1024U;
    constexpr std::size_t kMaxIndexedMembers = 16'384U;
    constexpr std::uint64_t kMaxMemberReadBytes = 4ULL * 1024ULL * 1024ULL;
    constexpr std::size_t kHardMaxCues = 4096U;
    const std::size_t target_max = std::min<std::size_t>(max_cues, kHardMaxCues);

    struct SubRef
    {
        std::string vfs_path;
        std::uint64_t offset = 0U;
        std::uint64_t size = 0U;
        std::string stem;
        bool from_shared_scope = false;
    };

    struct VfsReadContext
    {
        const vfs::VirtualFileSystem* files = nullptr;
        std::string path;
    };

    auto read_exact_cb = [](void* ctx_ptr, const std::uint64_t off,
                            const std::span<std::byte> out) -> std::expected<void, std::string> {
        const auto& ctx = *static_cast<const VfsReadContext*>(ctx_ptr);
        return ctx.files->ReadRange(ctx.path, off, out);
    };

    auto to_upper_ascii = [](const std::string_view sv) {
        std::string out;
        out.reserve(sv.size());
        for (const char ch : sv)
        {
            if (ch >= 'a' && ch <= 'z')
                out.push_back(static_cast<char>(ch - 'a' + 'A'));
            else
                out.push_back(ch);
        }
        return out;
    };

    auto extract_stem_and_ext = [&](const std::string_view raw_name, std::string& out_stem,
                                    std::string& out_ext) {
        std::string_view base = raw_name;
        const std::size_t slash = base.find_last_of("/\\");
        if (slash != std::string_view::npos)
            base.remove_prefix(slash + 1U);
        const std::size_t dot = base.find_last_of('.');
        if (dot == std::string_view::npos)
        {
            out_stem = to_upper_ascii(base);
            out_ext.clear();
        }
        else
        {
            out_stem = to_upper_ascii(base.substr(0U, dot));
            out_ext = to_upper_ascii(base.substr(dot));
        }
    };

    std::vector<SubRef> sub_refs;
    std::size_t total_indexed = 0U;

    auto record_member = [&](const std::string& vfs_path, const std::uint64_t off,
                             const std::uint64_t sz, const std::string_view name,
                             const bool from_shared_scope) {
        if (total_indexed >= kMaxIndexedMembers)
            return;
        std::string stem;
        std::string ext;
        extract_stem_and_ext(name, stem, ext);
        if (ext == ".SUB")
        {
            sub_refs.push_back(SubRef{vfs_path, off, sz, std::move(stem), from_shared_scope});
            ++total_indexed;
        }
    };

    auto scan_hog_recursive = [&](auto&& self, VfsReadContext& ctx, const std::uint64_t root_size,
                                  const std::uint64_t base_off, const std::uint64_t span_size,
                                  const std::uint32_t depth,
                                  const bool from_shared_scope) -> void {
        if (depth >= kMaxHogDepth || total_indexed >= kMaxIndexedMembers)
            return;
        const archive::HogReadSource read_src{
            .size = root_size,
            .context = &ctx,
            .read_exact = read_exact_cb,
        };
        auto idx = (depth == 0U)
                       ? archive::HogIndex::Open(read_src)
                       : archive::HogIndex::OpenRange(
                             read_src, archive::HogFileRange{.offset = base_off, .size = span_size});
        if (!idx)
            return;
        for (const archive::HogEntry& entry : idx->entries())
        {
            if (total_indexed >= kMaxIndexedMembers)
                break;
            if (entry.offset > span_size || entry.size > span_size - entry.offset)
                continue;
            const std::uint64_t child_off = base_off + entry.offset;
            std::string estem;
            std::string eext;
            extract_stem_and_ext(entry.name, estem, eext);
            if (eext == ".HOG")
                self(self, ctx, root_size, child_off, entry.size, depth + 1U, from_shared_scope);
            else
                record_member(ctx.path, child_off, entry.size, entry.name, from_shared_scope);
        }
    };

    auto scan_scope = [&](const std::string& scope_prefix, const bool from_shared_scope) {
        const auto listed = impl_->files.ListFileEntries(scope_prefix, kMaxScopeFiles);
        if (!listed)
            return;
        for (const vfs::VfsFileEntry& entry : *listed)
        {
            if (total_indexed >= kMaxIndexedMembers)
                break;
            if (entry.game_path.size() <= scope_prefix.size() ||
                entry.game_path[scope_prefix.size()] != '/')
            {
                continue;
            }
            std::string estem;
            std::string eext;
            extract_stem_and_ext(entry.game_path, estem, eext);
            if (eext == ".HOG")
            {
                VfsReadContext ctx{.files = &impl_->files, .path = entry.game_path};
                scan_hog_recursive(scan_hog_recursive, ctx, entry.byte_size, 0U, entry.byte_size,
                    0U, from_shared_scope);
            }
            else
            {
                record_member(
                    entry.game_path, 0U, entry.byte_size, entry.game_path, from_shared_scope);
            }
        }
    };

    try
    {
        scan_scope("GAMEDATA/" + *normalized_level, false);
        scan_scope("GAMEDATA/COMMON", true);
        scan_scope("GAMEDATA/FRONTEND", true);
        scan_scope("ZMEDIA", true);
        scan_scope("GAMEDATA/SHARED", true);

        if (sub_refs.empty())
            return std::vector<retail::SubCueIR>{};

        auto sub_tier = [&](const SubRef& ref) -> int {
            const bool matches_level =
                ref.stem == *normalized_level ||
                ref.stem.find(*normalized_level) != std::string::npos;
            if (!ref.from_shared_scope && matches_level)
                return 0;
            if (!ref.from_shared_scope)
                return 1;
            if (matches_level)
                return 2;
            return 3;
        };
        std::stable_sort(sub_refs.begin(), sub_refs.end(),
            [&](const SubRef& a, const SubRef& b) { return sub_tier(a) < sub_tier(b); });

        const asset::DecodeLimits decode_limits = impl_->config.decode_limits;
        for (const SubRef& ref : sub_refs)
        {
            if (ref.size == 0U || ref.size > kMaxMemberReadBytes)
                continue;
            std::vector<std::byte> buf(static_cast<std::size_t>(ref.size));
            if (!impl_->files.ReadRange(ref.vfs_path, ref.offset, buf))
                continue;
            const auto decoded = retail::DecodeSubScript(buf, decode_limits);
            if (!decoded || decoded->cues.empty())
                continue;
            std::vector<retail::SubCueIR> cues;
            const std::size_t count = std::min<std::size_t>(decoded->cues.size(), target_max);
            cues.reserve(count);
            for (std::size_t i = 0U; i < count; ++i)
                cues.push_back(decoded->cues[i]);
            return cues;
        }

        return std::vector<retail::SubCueIR>{};
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            Error(GameDataErrorCode::ReadFailed, "allocation failed while loading level subtitles"));
    }
}

std::expected<std::vector<retail::SubCueIR>, GameDataError>
GameDataService::LoadMovieSubtitles(
    const std::string_view movie_stem, const std::size_t max_cues) const
{
    if (!impl_)
    {
        return std::unexpected(
            Error(GameDataErrorCode::ForeignService, "game-data service has no mounted source"));
    }

    auto to_upper_ascii = [](const std::string_view sv) {
        std::string out;
        out.reserve(sv.size());
        for (const char ch : sv)
        {
            if (ch >= 'a' && ch <= 'z')
                out.push_back(static_cast<char>(ch - 'a' + 'A'));
            else
                out.push_back(ch);
        }
        return out;
    };

    auto normalize_movie_stem = [&to_upper_ascii](const std::string_view raw) -> std::string {
        if (raw.empty() ||
            raw.find('/') != std::string_view::npos ||
            raw.find('\\') != std::string_view::npos ||
            raw.find("..") != std::string_view::npos ||
            raw.find('\0') != std::string_view::npos)
        {
            return {};
        }
        for (const char ch : raw)
        {
            const unsigned char uch = static_cast<unsigned char>(ch);
            if (uch < 0x20U || uch >= 0x7FU)
                return {};
        }
        std::string out = to_upper_ascii(raw);
        if (out.ends_with(".PSS") || out.ends_with(".SUB"))
            out.resize(out.size() - 4U);
        if (out.empty() || out == ".")
            return {};
        return out;
    };

    const std::string target_stem = normalize_movie_stem(movie_stem);
    if (target_stem.empty() || max_cues == 0U)
        return std::vector<retail::SubCueIR>{};

    constexpr std::uint32_t kMaxHogDepth = 3U;
    constexpr std::size_t kMaxScopeFiles = 1024U;
    constexpr std::size_t kMaxIndexedMembers = 16'384U;
    constexpr std::uint64_t kMaxMemberReadBytes = 4ULL * 1024ULL * 1024ULL;
    constexpr std::size_t kHardMaxCues = 4096U;
    const std::size_t target_max = std::min<std::size_t>(max_cues, kHardMaxCues);

    struct SubRef
    {
        std::string vfs_path;
        std::uint64_t offset = 0U;
        std::uint64_t size = 0U;
    };

    struct VfsReadContext
    {
        const vfs::VirtualFileSystem* files = nullptr;
        std::string path;
    };

    auto read_exact_cb = [](void* ctx_ptr, const std::uint64_t off,
                            const std::span<std::byte> out) -> std::expected<void, std::string> {
        const auto& ctx = *static_cast<const VfsReadContext*>(ctx_ptr);
        return ctx.files->ReadRange(ctx.path, off, out);
    };

    auto extract_stem_and_ext = [&](const std::string_view raw_name, std::string& out_stem,
                                    std::string& out_ext) {
        std::string_view base = raw_name;
        const std::size_t slash = base.find_last_of("/\\");
        if (slash != std::string_view::npos)
            base.remove_prefix(slash + 1U);
        const std::size_t dot = base.find_last_of('.');
        if (dot == std::string_view::npos)
        {
            out_stem = to_upper_ascii(base);
            out_ext.clear();
        }
        else
        {
            out_stem = to_upper_ascii(base.substr(0U, dot));
            out_ext = to_upper_ascii(base.substr(dot));
        }
    };

    std::vector<SubRef> sub_refs;
    std::size_t total_indexed = 0U;

    auto record_member = [&](const std::string& vfs_path, const std::uint64_t off,
                             const std::uint64_t sz, const std::string_view name) {
        if (total_indexed >= kMaxIndexedMembers)
            return;
        std::string stem;
        std::string ext;
        extract_stem_and_ext(name, stem, ext);
        if (ext == ".SUB" && stem == target_stem)
        {
            sub_refs.push_back(SubRef{vfs_path, off, sz});
            ++total_indexed;
        }
    };

    auto scan_hog_recursive = [&](auto&& self, VfsReadContext& ctx, const std::uint64_t root_size,
                                  const std::uint64_t base_off, const std::uint64_t span_size,
                                  const std::uint32_t depth) -> void {
        if (depth >= kMaxHogDepth || total_indexed >= kMaxIndexedMembers)
            return;
        const archive::HogReadSource read_src{
            .size = root_size,
            .context = &ctx,
            .read_exact = read_exact_cb,
        };
        auto idx = (depth == 0U)
                       ? archive::HogIndex::Open(read_src)
                       : archive::HogIndex::OpenRange(
                             read_src, archive::HogFileRange{.offset = base_off, .size = span_size});
        if (!idx)
            return;
        for (const archive::HogEntry& entry : idx->entries())
        {
            if (total_indexed >= kMaxIndexedMembers)
                break;
            if (entry.offset > span_size || entry.size > span_size - entry.offset)
                continue;
            const std::uint64_t child_off = base_off + entry.offset;
            std::string estem;
            std::string eext;
            extract_stem_and_ext(entry.name, estem, eext);
            if (eext == ".HOG")
                self(self, ctx, root_size, child_off, entry.size, depth + 1U);
            else
                record_member(ctx.path, child_off, entry.size, entry.name);
        }
    };

    auto scan_scope = [&](const std::string& scope_prefix, const bool skip_opening_movie_hog) {
        const auto listed = impl_->files.ListFileEntries(scope_prefix, kMaxScopeFiles);
        if (!listed)
            return;
        for (const vfs::VfsFileEntry& entry : *listed)
        {
            if (total_indexed >= kMaxIndexedMembers)
                break;
            if (entry.game_path.size() <= scope_prefix.size() ||
                entry.game_path[scope_prefix.size()] != '/')
            {
                continue;
            }
            if (skip_opening_movie_hog && entry.game_path == kOpeningMovieArchiveGamePath)
                continue;
            std::string estem;
            std::string eext;
            extract_stem_and_ext(entry.game_path, estem, eext);
            if (eext == ".HOG")
            {
                VfsReadContext ctx{.files = &impl_->files, .path = entry.game_path};
                scan_hog_recursive(scan_hog_recursive, ctx, entry.byte_size, 0U, entry.byte_size,
                    0U);
            }
            else
            {
                record_member(entry.game_path, 0U, entry.byte_size, entry.game_path);
            }
        }
    };

    try
    {
        if (impl_->opening_movie_archive_state == OpeningMovieArchiveState::Ready)
        {
            const auto mounted_entries =
                impl_->files.ListFileEntries(kOpeningMovieArchiveMountRoot, kMaxScopeFiles);
            if (mounted_entries)
            {
                for (const vfs::VfsFileEntry& entry : *mounted_entries)
                {
                    if (total_indexed >= kMaxIndexedMembers)
                        break;
                    record_member(entry.game_path, 0U, entry.byte_size, entry.game_path);
                }
            }
        }

        scan_scope("ZMEDIA", impl_->opening_movie_archive_state == OpeningMovieArchiveState::Ready);
        scan_scope("GAMEDATA/FRONTEND", false);

        if (sub_refs.empty())
            return std::vector<retail::SubCueIR>{};

        const asset::DecodeLimits decode_limits = impl_->config.decode_limits;
        for (const SubRef& ref : sub_refs)
        {
            if (ref.size == 0U || ref.size > kMaxMemberReadBytes)
                continue;
            std::vector<std::byte> buf(static_cast<std::size_t>(ref.size));
            if (!impl_->files.ReadRange(ref.vfs_path, ref.offset, buf))
                continue;
            const auto decoded = retail::DecodeSubScript(buf, decode_limits);
            if (!decoded || decoded->cues.empty())
                continue;
            std::vector<retail::SubCueIR> cues;
            const std::size_t count = std::min<std::size_t>(decoded->cues.size(), target_max);
            cues.reserve(count);
            for (std::size_t i = 0U; i < count; ++i)
                cues.push_back(decoded->cues[i]);
            return cues;
        }

        return std::vector<retail::SubCueIR>{};
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            Error(GameDataErrorCode::ReadFailed, "allocation failed while loading movie subtitles"));
    }
}

std::expected<std::vector<LoadedWeaponCurve>, GameDataError>
GameDataService::LoadLevelWeaponCurves(
    const std::string_view level_code, const std::size_t max_weapons) const
{
    if (!impl_)
    {
        return std::unexpected(
            Error(GameDataErrorCode::ForeignService, "game-data service has no mounted source"));
    }
    const auto normalized_level = NormalizeLevelCode(level_code);
    if (!normalized_level)
        return std::unexpected(normalized_level.error());
    if (max_weapons == 0U)
        return std::vector<LoadedWeaponCurve>{};

    constexpr std::uint32_t kMaxHogDepth = 3U;
    constexpr std::size_t kMaxScopeFiles = 1024U;
    constexpr std::size_t kMaxIndexedMembers = 16'384U;
    constexpr std::uint64_t kMaxMemberReadBytes = 1ULL * 1024ULL * 1024ULL;
    constexpr std::size_t kHardMaxWeapons = 64U;
    constexpr std::size_t kMaxDecodedGunCandidates = 128U;
    const std::size_t target_max = std::min<std::size_t>(max_weapons, kHardMaxWeapons);

    struct GunRef
    {
        std::string vfs_path;
        std::uint64_t offset = 0U;
        std::uint64_t size = 0U;
        std::string stem;
        bool from_shared_scope = false;
    };

    struct VfsReadContext
    {
        const vfs::VirtualFileSystem* files = nullptr;
        std::string path;
    };

    auto read_exact_cb = [](void* ctx_ptr, const std::uint64_t off,
                            const std::span<std::byte> out) -> std::expected<void, std::string> {
        const auto& ctx = *static_cast<const VfsReadContext*>(ctx_ptr);
        return ctx.files->ReadRange(ctx.path, off, out);
    };

    auto to_upper_ascii = [](const std::string_view sv) {
        std::string out;
        out.reserve(sv.size());
        for (const char ch : sv)
        {
            if (ch >= 'a' && ch <= 'z')
                out.push_back(static_cast<char>(ch - 'a' + 'A'));
            else
                out.push_back(ch);
        }
        return out;
    };

    auto extract_stem_and_ext = [&](const std::string_view raw_name, std::string& out_stem,
                                    std::string& out_ext) {
        std::string_view base = raw_name;
        const std::size_t slash = base.find_last_of("/\\");
        if (slash != std::string_view::npos)
            base.remove_prefix(slash + 1U);
        const std::size_t dot = base.find_last_of('.');
        if (dot == std::string_view::npos)
        {
            out_stem = to_upper_ascii(base);
            out_ext.clear();
        }
        else
        {
            out_stem = to_upper_ascii(base.substr(0U, dot));
            out_ext = to_upper_ascii(base.substr(dot));
        }
    };

    std::vector<GunRef> gun_refs;
    std::size_t total_indexed = 0U;

    auto record_member = [&](const std::string& vfs_path, const std::uint64_t off,
                             const std::uint64_t sz, const std::string_view name,
                             const bool from_shared_scope) {
        if (total_indexed >= kMaxIndexedMembers)
            return;
        std::string stem;
        std::string ext;
        extract_stem_and_ext(name, stem, ext);
        if (ext == ".GUN" && !stem.empty())
        {
            gun_refs.push_back(GunRef{vfs_path, off, sz, std::move(stem), from_shared_scope});
            ++total_indexed;
        }
    };

    auto scan_hog_recursive = [&](auto&& self, VfsReadContext& ctx, const std::uint64_t root_size,
                                  const std::uint64_t base_off, const std::uint64_t span_size,
                                  const std::uint32_t depth,
                                  const bool from_shared_scope) -> void {
        if (depth >= kMaxHogDepth || total_indexed >= kMaxIndexedMembers)
            return;
        const archive::HogReadSource read_src{
            .size = root_size,
            .context = &ctx,
            .read_exact = read_exact_cb,
        };
        auto idx = (depth == 0U)
                       ? archive::HogIndex::Open(read_src)
                       : archive::HogIndex::OpenRange(
                             read_src, archive::HogFileRange{.offset = base_off, .size = span_size});
        if (!idx)
            return;
        for (const archive::HogEntry& entry : idx->entries())
        {
            if (total_indexed >= kMaxIndexedMembers)
                break;
            if (entry.offset > span_size || entry.size > span_size - entry.offset)
                continue;
            const std::uint64_t child_off = base_off + entry.offset;
            std::string estem;
            std::string eext;
            extract_stem_and_ext(entry.name, estem, eext);
            if (eext == ".HOG")
                self(self, ctx, root_size, child_off, entry.size, depth + 1U, from_shared_scope);
            else
                record_member(ctx.path, child_off, entry.size, entry.name, from_shared_scope);
        }
    };

    auto scan_scope = [&](const std::string& scope_prefix, const bool from_shared_scope) {
        const auto listed = impl_->files.ListFileEntries(scope_prefix, kMaxScopeFiles);
        if (!listed)
            return;
        for (const vfs::VfsFileEntry& entry : *listed)
        {
            if (total_indexed >= kMaxIndexedMembers)
                break;
            if (entry.game_path.size() <= scope_prefix.size() ||
                entry.game_path[scope_prefix.size()] != '/')
            {
                continue;
            }
            std::string estem;
            std::string eext;
            extract_stem_and_ext(entry.game_path, estem, eext);
            if (eext == ".HOG")
            {
                VfsReadContext ctx{.files = &impl_->files, .path = entry.game_path};
                scan_hog_recursive(scan_hog_recursive, ctx, entry.byte_size, 0U, entry.byte_size,
                    0U, from_shared_scope);
            }
            else
            {
                record_member(
                    entry.game_path, 0U, entry.byte_size, entry.game_path, from_shared_scope);
            }
        }
    };

    try
    {
        scan_scope("GAMEDATA/" + *normalized_level, false);
        scan_scope("GAMEDATA/COMMON", true);
        scan_scope("GAMEDATA/SHARED", true);

        if (gun_refs.empty())
            return std::vector<LoadedWeaponCurve>{};

        std::sort(gun_refs.begin(), gun_refs.end(), [](const GunRef& a, const GunRef& b) {
            if (a.from_shared_scope != b.from_shared_scope)
                return !a.from_shared_scope;
            if (a.stem != b.stem)
                return a.stem < b.stem;
            if (a.vfs_path != b.vfs_path)
                return a.vfs_path < b.vfs_path;
            return a.offset < b.offset;
        });

        struct CandidateCurve
        {
            LoadedWeaponCurve curve;
            std::uint8_t band = 0U;
        };

        auto map_span_to_curve = [](std::string stem, const float span,
                                    const std::size_t joint_count) -> CandidateCurve {
            LoadedWeaponCurve curve{};
            curve.stem = std::move(stem);
            curve.barrel_span = span;
            curve.archetype = ClassifyWeaponArchetypeFromBarrelSpan(span);
            const float rig_factor =
                std::clamp(static_cast<float>(joint_count) / 16.0F, 0.0F, 1.0F);
            std::uint8_t band = 2U;
            if (span < 1.85F)
            {
                curve.magazine_capacity = 15U;
                curve.max_reserve_ammo = 120U;
                curve.base_damage = 18.0F;
                curve.fire_interval_seconds = 0.24F;
                curve.spread_radians = 0.012F;
                curve.effective_range = 240.0F;
                curve.is_sidearm = true;
                curve.recoil_kick_radians =
                    std::clamp(0.022F + rig_factor * 0.006F, 0.008F, 0.065F);
                band = 0U;
            }
            else if (span < 2.28F)
            {
                curve.magazine_capacity = 32U;
                curve.max_reserve_ammo = 256U;
                curve.base_damage = 17.0F;
                curve.fire_interval_seconds = 0.095F;
                curve.spread_radians = 0.026F;
                curve.effective_range = 230.0F;
                curve.is_sidearm = false;
                curve.recoil_kick_radians =
                    std::clamp(0.014F + rig_factor * 0.004F, 0.008F, 0.065F);
                band = 1U;
            }
            else if (span <= 2.65F)
            {
                curve.magazine_capacity = 30U;
                curve.max_reserve_ammo = 240U;
                curve.base_damage = 23.0F;
                curve.fire_interval_seconds = 0.13F;
                curve.spread_radians = 0.016F;
                curve.effective_range = 360.0F;
                curve.is_sidearm = false;
                curve.recoil_kick_radians =
                    std::clamp(0.020F + rig_factor * 0.006F, 0.008F, 0.065F);
                band = 2U;
            }
            else
            {
                curve.magazine_capacity = 12U;
                curve.max_reserve_ammo = 96U;
                curve.base_damage = 36.0F;
                curve.fire_interval_seconds = 0.32F;
                curve.spread_radians = 0.005F;
                curve.effective_range = 480.0F;
                curve.is_sidearm = false;
                curve.recoil_kick_radians =
                    std::clamp(0.036F + rig_factor * 0.008F, 0.008F, 0.065F);
                band = 3U;
            }
            const float clamped_span =
                std::isfinite(span) ? std::clamp(span, 0.0F, 4.0F) : 0.0F;
            const float mag_factor =
                std::clamp(static_cast<float>(curve.magazine_capacity) / 32.0F, 0.0F, 1.0F);
            float base_reload = 1.60F;
            switch (curve.archetype)
            {
            case WeaponMeshArchetype::Sidearm:
                base_reload = 1.05F + (clamped_span / 1.85F) * 0.18F + mag_factor * 0.10F;
                break;
            case WeaponMeshArchetype::Gadget:
                base_reload = 1.10F;
                break;
            case WeaponMeshArchetype::Smg:
                base_reload =
                    1.30F + ((clamped_span - 1.85F) / (2.28F - 1.85F)) * 0.15F + mag_factor * 0.10F;
                break;
            case WeaponMeshArchetype::Carbine:
                base_reload =
                    1.55F + ((clamped_span - 2.28F) / (2.65F - 2.28F)) * 0.20F + mag_factor * 0.10F;
                break;
            case WeaponMeshArchetype::Marksman:
                base_reload =
                    1.85F + std::clamp((clamped_span - 2.65F) / 1.35F, 0.0F, 1.0F) * 0.32F +
                    mag_factor * 0.08F;
                break;
            case WeaponMeshArchetype::Unknown:
            default:
                base_reload = 1.60F;
                break;
            }
            curve.reload_duration_seconds = std::clamp(base_reload, 0.90F, 2.40F);
            return CandidateCurve{.curve = std::move(curve), .band = band};
        };

        const asset::DecodeLimits decode_limits = impl_->config.decode_limits;
        std::vector<CandidateCurve> candidates;
        std::set<std::string> seen_stems;
        for (const GunRef& ref : gun_refs)
        {
            if (candidates.size() >= kMaxDecodedGunCandidates)
                break;
            if (ref.size == 0U || ref.size > kMaxMemberReadBytes)
                continue;
            if (!seen_stems.insert(ref.stem).second)
                continue;
            std::vector<std::byte> buf(static_cast<std::size_t>(ref.size));
            if (!impl_->files.ReadRange(ref.vfs_path, ref.offset, buf))
                continue;
            const auto rig = retail::DecodeGunRig(buf, decode_limits);
            if (!rig)
                continue;
            const float span = retail::ComputeGunRigBarrelSpan(*rig);
            if (!std::isfinite(span) || span < 0.0F)
                continue;
            candidates.push_back(map_span_to_curve(ref.stem, span, rig->joints.size()));
        }

        if (candidates.empty())
            return std::vector<LoadedWeaponCurve>{};

        std::vector<LoadedWeaponCurve> out;
        out.reserve(std::min<std::size_t>(candidates.size(), target_max));
        if (candidates.size() <= target_max)
        {
            for (CandidateCurve& c : candidates)
                out.push_back(std::move(c.curve));
            return out;
        }

        // When more .GUN candidates exist than target_max, seed one representative from each
        // available geometry band (carbine, sidearm, SMG, marksman) before filling remaining
        // slots in deterministic sorted order, preserving sorted candidate order in output.
        std::vector<std::uint8_t> selected(candidates.size(), std::uint8_t{0U});
        std::size_t selected_count = 0U;
        for (const std::uint8_t preferred_band :
             {std::uint8_t{2U}, std::uint8_t{0U}, std::uint8_t{1U}, std::uint8_t{3U}})
        {
            if (selected_count >= target_max)
                break;
            for (std::size_t i = 0U; i < candidates.size(); ++i)
            {
                if (selected[i] == 0U && candidates[i].band == preferred_band)
                {
                    selected[i] = 1U;
                    ++selected_count;
                    break;
                }
            }
        }
        for (std::size_t i = 0U; i < candidates.size() && selected_count < target_max; ++i)
        {
            if (selected[i] == 0U)
            {
                selected[i] = 1U;
                ++selected_count;
            }
        }
        for (std::size_t i = 0U; i < candidates.size(); ++i)
        {
            if (selected[i] != 0U)
                out.push_back(std::move(candidates[i].curve));
        }
        return out;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(Error(
            GameDataErrorCode::ReadFailed, "allocation failed while loading level weapon curves"));
    }
}

namespace
{
enum class BnkBankRole : std::uint8_t
{
    Weapons = 0U,
    Shell = 1U,
    Other = 2U,
    Environ = 3U,
    Vox = 4U,
};

struct ScopedBnkRef
{
    std::string vfs_path;
    std::uint64_t offset = 0U;
    std::uint64_t size = 0U;
    std::string stem;
    std::uint8_t scope_rank = 0U;
    BnkBankRole role = BnkBankRole::Other;
};

[[nodiscard]] std::string BnkToUpperAscii(const std::string_view sv)
{
    std::string out;
    out.reserve(sv.size());
    for (const char ch : sv)
    {
        if (ch >= 'a' && ch <= 'z')
            out.push_back(static_cast<char>(ch - 'a' + 'A'));
        else
            out.push_back(ch);
    }
    return out;
}

void BnkExtractStemAndExt(
    const std::string_view raw_name, std::string& out_stem, std::string& out_ext)
{
    std::string_view base = raw_name;
    const std::size_t slash = base.find_last_of("/\\");
    if (slash != std::string_view::npos)
        base.remove_prefix(slash + 1U);
    const std::size_t dot = base.find_last_of('.');
    if (dot == std::string_view::npos)
    {
        out_stem = BnkToUpperAscii(base);
        out_ext.clear();
    }
    else
    {
        out_stem = BnkToUpperAscii(base.substr(0U, dot));
        out_ext = BnkToUpperAscii(base.substr(dot));
    }
}

[[nodiscard]] BnkBankRole ClassifyBnkBankRole(const std::string_view upper_stem) noexcept
{
    if (upper_stem == "VOX" || upper_stem.contains("VOX") ||
        upper_stem.contains("VOICE") || upper_stem.contains("SPEECH") ||
        upper_stem.contains("DIALOG"))
    {
        return BnkBankRole::Vox;
    }
    if (upper_stem == "WEPS" || upper_stem.contains("WEP") || upper_stem.contains("GUN") ||
        upper_stem.contains("COMBAT") || upper_stem.contains("SFX"))
    {
        return BnkBankRole::Weapons;
    }
    if (upper_stem == "SHELL" || upper_stem.contains("SHELL") || upper_stem == "UI" ||
        upper_stem.starts_with("UI_") || upper_stem.ends_with("_UI") ||
        upper_stem.contains("_UI_") || upper_stem.contains("MENU"))
    {
        return BnkBankRole::Shell;
    }
    if (upper_stem == "ENVIRON" || upper_stem.contains("ENV") || upper_stem.contains("AMB"))
        return BnkBankRole::Environ;
    return BnkBankRole::Other;
}

[[nodiscard]] bool ShouldSkipNonBnkHogStem(const std::string_view upper_stem) noexcept
{
    return upper_stem == "ZMOVIES" || upper_stem == "MUSIC" || upper_stem == "OBJECTS" ||
           upper_stem == "TEX" || upper_stem == "MAPTEX" ||
           upper_stem == "MANTEX" || upper_stem == "NPCTEX" || upper_stem == "MORPHTEX" ||
           upper_stem.starts_with("SNDVAG");
}

[[nodiscard]] std::int32_t PeakAbsPcm16(const asset::MonoPcm16IR& clip) noexcept
{
    std::int32_t peak_abs = 0;
    for (const std::int16_t s : clip.samples)
    {
        const std::int32_t v = static_cast<std::int32_t>(s);
        const std::int32_t abs_v = v < 0 ? -v : v;
        if (abs_v > peak_abs)
            peak_abs = abs_v;
    }
    return peak_abs;
}

[[nodiscard]] std::vector<ScopedBnkRef> DiscoverScopedSoundBanks(
    const vfs::VirtualFileSystem& files, const std::string_view normalized_level)
{
    constexpr std::uint32_t kMaxHogDepth = 3U;
    constexpr std::size_t kMaxScopeFiles = 1024U;
    constexpr std::size_t kMaxIndexedMembers = 16'384U;

    struct VfsReadContext
    {
        const vfs::VirtualFileSystem* files = nullptr;
        std::string path;
    };

    auto read_exact_cb = [](void* ctx_ptr, const std::uint64_t off,
                            const std::span<std::byte> out) -> std::expected<void, std::string> {
        const auto& ctx = *static_cast<const VfsReadContext*>(ctx_ptr);
        return ctx.files->ReadRange(ctx.path, off, out);
    };

    std::vector<ScopedBnkRef> bnk_refs;
    std::size_t total_indexed = 0U;

    auto record_member = [&](const std::string& vfs_path, const std::uint64_t off,
                             const std::uint64_t sz, const std::string_view name,
                             const std::uint8_t scope_rank) {
        if (total_indexed >= kMaxIndexedMembers)
            return;
        std::string stem;
        std::string ext;
        BnkExtractStemAndExt(name, stem, ext);
        if (ext == ".BNK")
        {
            const BnkBankRole role = ClassifyBnkBankRole(stem);
            bnk_refs.push_back(ScopedBnkRef{vfs_path, off, sz, std::move(stem), scope_rank, role});
            ++total_indexed;
        }
    };

    auto scan_hog_recursive = [&](auto&& self, VfsReadContext& ctx, const std::uint64_t root_size,
                                  const std::uint64_t base_off, const std::uint64_t span_size,
                                  const std::uint32_t depth,
                                  const std::uint8_t scope_rank,
                                  const bool top_level_only) -> void {
        if (depth >= kMaxHogDepth || total_indexed >= kMaxIndexedMembers)
            return;
        const archive::HogReadSource read_src{
            .size = root_size,
            .context = &ctx,
            .read_exact = read_exact_cb,
        };
        auto idx = (depth == 0U)
                       ? archive::HogIndex::Open(read_src)
                       : archive::HogIndex::OpenRange(
                             read_src, archive::HogFileRange{.offset = base_off, .size = span_size});
        if (!idx)
            return;
        for (const archive::HogEntry& entry : idx->entries())
        {
            if (total_indexed >= kMaxIndexedMembers)
                break;
            if (entry.offset > span_size || entry.size > span_size - entry.offset)
                continue;
            const std::uint64_t child_off = base_off + entry.offset;
            std::string estem;
            std::string eext;
            BnkExtractStemAndExt(entry.name, estem, eext);
            if (eext == ".HOG")
            {
                if (!top_level_only && !ShouldSkipNonBnkHogStem(estem))
                {
                    self(self, ctx, root_size, child_off, entry.size, depth + 1U, scope_rank,
                         false);
                }
            }
            else
            {
                record_member(ctx.path, child_off, entry.size, entry.name, scope_rank);
            }
        }
    };

    auto scan_scope = [&](const std::string& scope_prefix, const std::uint8_t scope_rank) {
        const auto listed = files.ListFileEntries(scope_prefix, kMaxScopeFiles);
        if (!listed)
            return;
        for (const vfs::VfsFileEntry& entry : *listed)
        {
            if (total_indexed >= kMaxIndexedMembers)
                break;
            if (entry.game_path.size() <= scope_prefix.size() ||
                entry.game_path[scope_prefix.size()] != '/')
            {
                continue;
            }
            std::string estem;
            std::string eext;
            BnkExtractStemAndExt(entry.game_path, estem, eext);
            if (eext == ".HOG")
            {
                if (ShouldSkipNonBnkHogStem(estem))
                    continue;
                VfsReadContext ctx{.files = &files, .path = entry.game_path};
                // Inspect DATA.HOG top-level entries for synthetic .BNK fixtures without
                // recursing into dozens of terrain cell .HOG archives on retail discs.
                const bool top_level_only = (estem == "DATA");
                scan_hog_recursive(scan_hog_recursive, ctx, entry.byte_size, 0U, entry.byte_size,
                    0U, scope_rank, top_level_only);
            }
            else
            {
                record_member(entry.game_path, 0U, entry.byte_size, entry.game_path, scope_rank);
            }
        }
    };

    scan_scope("GAMEDATA/" + std::string(normalized_level), 0U);
    scan_scope("GAMEDATA/COMMON", 1U);
    scan_scope("GAMEDATA/SHARED", 1U);
    scan_scope("GAMEDATA/FRONTEND", 2U);
    scan_scope("ZMEDIA", 3U);

    std::sort(bnk_refs.begin(), bnk_refs.end(), [&](const ScopedBnkRef& a, const ScopedBnkRef& b) {
        if (a.scope_rank != b.scope_rank)
            return a.scope_rank < b.scope_rank;
        if (a.role != b.role)
            return static_cast<std::uint8_t>(a.role) < static_cast<std::uint8_t>(b.role);
        const bool a_lvl =
            a.stem == normalized_level || a.stem.find(normalized_level) != std::string::npos;
        const bool b_lvl =
            b.stem == normalized_level || b.stem.find(normalized_level) != std::string::npos;
        if (a_lvl != b_lvl)
            return a_lvl;
        if (a.stem != b.stem)
            return a.stem < b.stem;
        if (a.vfs_path != b.vfs_path)
            return a.vfs_path < b.vfs_path;
        return a.offset < b.offset;
    });

    return bnk_refs;
}

enum class CombatCueSlot : std::size_t
{
    PrimaryFire = 0U,
    SidearmFire = 1U,
    Reload = 2U,
    DryFire = 3U,
    Hit = 4U,
    Footstep = 5U,
    UiSelect = 6U,
    Objective = 7U,
    Alert = 8U,
    Explosion = 9U,
    NpcDeath = 10U,
    NpcHit = 11U,
    Count = 12U,
};

[[nodiscard]] bool IsVocalCueName(const std::string_view upper_name) noexcept
{
    return upper_name.starts_with("V_") || upper_name.starts_with("VOX_") ||
           upper_name.contains("VOICE") || upper_name.contains("SCREAM") ||
           upper_name.contains("SPEECH");
}

[[nodiscard]] bool IsNonFirearmWeaponCue(const std::string_view n) noexcept
{
    return n.contains("RELOAD") || n.contains("DRY") || n.contains("EMPTY") ||
           n.contains("CLICK") || n.contains("GREN") || n.contains("EXP") ||
           n.contains("BLAST") || n.contains("KNIFE") || n.contains("TASER") ||
           n.contains("STAR") || n.contains("STUN") || n.contains("NECK") ||
           n.contains("TRAP") || n.contains("TOSS") || n.contains("PLACE") ||
           n.contains("BOUN") || n.contains("DET") || n.contains("BULLETBY") ||
           n.contains("SHELL") || n.contains("RICCO") || n.contains("RICHO") ||
           n.contains("FLAME") || n.contains("CROSSBOW") || n.contains("CLIP");
}

[[nodiscard]] bool IsSidearmCueName(const std::string_view n) noexcept
{
    if (n.contains("SHOT"))
        return false;
    return n.contains("PISTOL") || n.contains("HANDGUN") || n.contains("HGUN") ||
           n.contains("SIDEARM") || n.contains("BARETTA") || n.contains("BERETTA") ||
           n.contains("92F") || n.contains("93R") || n.contains("1934") ||
           n.contains("SIGSAUER") || n.contains("P229") || n.contains("COLT45") ||
           n.contains("GLOCK") || n.contains("DESERT") || n.contains("DEAGLE") ||
           n.contains("EAGLE") || n.contains("WALTHER") || n.contains("PPK") ||
           n.contains("MAKAROV") || n.contains("CZ_75") || n.contains("FIVE_SEVEN") ||
           n.contains("TANFOGLIO") || n.contains("YARYGIN") || n.contains("MAB_PA") ||
           n.contains("SOCOM") || n.contains("VEKTOR") || n.contains("PSM");
}

[[nodiscard]] bool IsShotgunCueName(const std::string_view n) noexcept
{
    return n.contains("SGUN") || n.contains("SHGUN") || n.contains("SHOTG") ||
           n.contains("SHOT") || n.contains("SPAS") || n.contains("BENELLI") ||
           n.contains("WINCHESTER") || n.contains("USAS") || n.contains("CAWS") ||
           n.contains("PANCOR") || n.contains("SUPER90") || n.contains("STYRKER") ||
           n.contains("BEANBAG");
}

[[nodiscard]] bool IsNonExplosionEquipmentCue(const std::string_view n) noexcept
{
    return n == "E_BACKPACK" || n == "E_FLASHLIGHT" || n == "E_SCOPE" || n == "E_ZOOM" ||
           n == "E_TIMER" || n == "E_ACTION" || n == "E_SHUTDOWN" ||
           n == "E_PLANT_BOMB" || n == "E_DISARM_BOMB" || n == "E_TRIGGER_BOMB" ||
           n.starts_with("E_WEP_") || n.starts_with("E_TAKE_") || n.starts_with("E_IR_") ||
           n.starts_with("E_RECEIVE_") || n.starts_with("E_THERMAL_");
}

[[nodiscard]] int ScoreCombatCueSlot(const CombatCueSlot slot, const std::string_view upper_name,
    const BnkBankRole bank_role) noexcept
{
    const bool vocal_name = IsVocalCueName(upper_name);
    const bool vocal_source = (bank_role == BnkBankRole::Vox) || vocal_name;

    if (slot == CombatCueSlot::NpcDeath)
    {
        if (!vocal_source)
            return 0;
        if (!vocal_name && (upper_name.starts_with("G_") || upper_name.starts_with("T_") ||
                               upper_name.starts_with("F_") || upper_name.starts_with("GS_")))
        {
            return 0;
        }
        const int bonus = (bank_role == BnkBankRole::Vox) ? 25 : 0;
        if ((upper_name.contains("DETH") || upper_name.contains("DEATH")) &&
            upper_name.contains("NPC"))
        {
            return 95 + bonus;
        }
        if (upper_name.contains("DETH") || upper_name.contains("DEATH"))
            return 80 + bonus;
        return 0;
    }
    if (slot == CombatCueSlot::NpcHit)
    {
        if (!vocal_source)
            return 0;
        if (!vocal_name && (upper_name.starts_with("G_") || upper_name.starts_with("T_") ||
                               upper_name.starts_with("F_") || upper_name.starts_with("GS_")))
        {
            return 0;
        }
        const int bonus = (bank_role == BnkBankRole::Vox) ? 25 : 0;
        const bool is_hit = upper_name.contains("HIT") || upper_name.contains("HURT") ||
                            upper_name.contains("PAIN");
        if (is_hit && upper_name.contains("NPC"))
            return 95 + bonus;
        if (is_hit)
            return 80 + bonus;
        return 0;
    }

    // Strict isolation: V_* cues and VOX.BNK entries never bind into non-vocal SFX/UI slots.
    if (vocal_source)
        return 0;

    const int wep_bonus = (bank_role == BnkBankRole::Weapons) ? 20 : 0;
    const int shell_bonus = (bank_role == BnkBankRole::Shell) ? 25 : 0;
    const int env_bonus = (bank_role == BnkBankRole::Environ) ? 25 : 0;

    switch (slot)
    {
    case CombatCueSlot::PrimaryFire:
    {
        if (!upper_name.starts_with("G_") || IsNonFirearmWeaponCue(upper_name) ||
            IsSidearmCueName(upper_name))
        {
            return 0;
        }
        if (upper_name == "G_AK_47")
            return 95 + wep_bonus;
        if (upper_name == "G_M16A2" || upper_name == "G_M16A1")
            return 92 + wep_bonus;
        if (upper_name == "G_M_4" || upper_name == "G_M4")
            return 90 + wep_bonus;
        if (upper_name.contains("RIFLE") || upper_name.contains("CARBINE") ||
            upper_name.contains("AK_") || upper_name.contains("AK47") ||
            upper_name.contains("M16") || upper_name.contains("M4_") ||
            upper_name.contains("M_4") || upper_name.contains("AR15") ||
            upper_name.contains("FAMAS") || upper_name.contains("GALIL") ||
            upper_name.contains("STEYR") || upper_name.contains("HK_33") ||
            upper_name.contains("HK53") || upper_name.contains("M14") ||
            upper_name.contains("SKS"))
        {
            return 85 + wep_bonus;
        }
        if (upper_name.contains("MP5") || upper_name.contains("SMG") ||
            upper_name.contains("UMP") || upper_name.contains("P90") ||
            upper_name.contains("BIZON") || upper_name.contains("UZI") ||
            upper_name.contains("MAC_10") || upper_name.contains("M249") ||
            upper_name.contains("RPK"))
        {
            return 75 + wep_bonus;
        }
        if (IsShotgunCueName(upper_name))
            return 60 + wep_bonus;
        return 65 + wep_bonus;
    }
    case CombatCueSlot::SidearmFire:
    {
        if (!upper_name.starts_with("G_") || IsNonFirearmWeaponCue(upper_name) ||
            !IsSidearmCueName(upper_name))
        {
            return 0;
        }
        if (upper_name.contains("PISTOL") || upper_name.contains("HANDGUN") ||
            upper_name.contains("HGUN") || upper_name.contains("SIDEARM"))
        {
            return 92 + wep_bonus;
        }
        if (upper_name == "G_BARETTA_92F" || upper_name == "G_BERETTA_92F" ||
            upper_name.contains("92F"))
        {
            return 90 + wep_bonus;
        }
        if (upper_name == "G_SIGSAUER_P229" || upper_name.contains("P229") ||
            upper_name.contains("COLT45") || upper_name.contains("GLOCK") ||
            upper_name.contains("DESERT") || upper_name.contains("WALTHER"))
        {
            return 85 + wep_bonus;
        }
        return 75 + wep_bonus;
    }
    case CombatCueSlot::Reload:
    {
        if (upper_name.starts_with("G_") && upper_name.contains("RELOAD") &&
            !upper_name.contains("NPC"))
        {
            if (upper_name.contains("RIFLE"))
                return 95 + wep_bonus;
            if (upper_name.contains("HGUN") || upper_name.contains("PISTOL"))
                return 90 + wep_bonus;
            return 85 + wep_bonus;
        }
        if (upper_name.contains("RELOAD"))
            return 70 + wep_bonus;
        if (upper_name.contains("CLIP"))
            return 60 + wep_bonus;
        return 0;
    }
    case CombatCueSlot::DryFire:
    {
        if (upper_name.starts_with("G_") && upper_name.contains("DRY"))
        {
            if (upper_name.contains("RIFLE"))
                return 95 + wep_bonus;
            return 90 + wep_bonus;
        }
        if (upper_name.contains("DRY"))
            return 80 + wep_bonus;
        if (upper_name.contains("EMPTY"))
            return 70 + wep_bonus;
        if (upper_name.contains("CLICK") && !upper_name.starts_with("GS_"))
            return 60 + wep_bonus;
        return 0;
    }
    case CombatCueSlot::Hit:
    {
        if (upper_name.starts_with("T_") &&
            (upper_name.contains("FLESH") || upper_name.contains("BODY")))
        {
            return 95 + wep_bonus;
        }
        if (upper_name.starts_with("B_HIT_NPC") || upper_name.starts_with("B_HIT_PC"))
            return 90 + wep_bonus;
        if (upper_name.starts_with("T_"))
            return 80 + wep_bonus;
        if (upper_name.starts_with("B_HIT_"))
            return 70 + wep_bonus;
        return 0;
    }
    case CombatCueSlot::Footstep:
    {
        if (!upper_name.starts_with("F_") || upper_name == "F_SNEAK" ||
            upper_name == "F_FIRESOLDIER")
        {
            return 0;
        }
        if (upper_name.contains("CONCRETE") || upper_name.contains("CONCRET"))
            return 95 + env_bonus;
        if (upper_name.contains("STONE") || upper_name.contains("TILE") ||
            upper_name.contains("PAVEMENT") || upper_name.contains("CEMENT"))
        {
            return 88 + env_bonus;
        }
        if (upper_name.contains("DIRT") || upper_name.contains("WOOD") ||
            upper_name.contains("METAL") || upper_name.contains("GRAVEL") ||
            upper_name.contains("CARPET") || upper_name.contains("GRASS") ||
            upper_name.contains("SAND"))
        {
            return 80 + env_bonus;
        }
        return 65 + env_bonus;
    }
    case CombatCueSlot::UiSelect:
    {
        if (!upper_name.starts_with("GS_"))
            return 0;
        if (upper_name.starts_with("GS_OBJ") || upper_name.starts_with("GS_ALERT") ||
            upper_name.starts_with("GS_WARN") || upper_name.starts_with("GS_ALARM") ||
            upper_name.contains("BACKGROUND"))
        {
            return 0;
        }
        if (upper_name.starts_with("GS_SELECT"))
            return 95 + shell_bonus;
        if (upper_name.starts_with("GS_CLICK"))
            return 92 + shell_bonus;
        if (upper_name.starts_with("GS_CONFIRM"))
            return 85 + shell_bonus;
        return 65 + shell_bonus;
    }
    case CombatCueSlot::Objective:
    {
        if (!upper_name.starts_with("GS_OBJ"))
            return 0;
        if (upper_name.contains("DONE"))
            return 95 + shell_bonus;
        return 90 + shell_bonus;
    }
    case CombatCueSlot::Alert:
    {
        if (upper_name.starts_with("GS_ALERT") || upper_name.starts_with("GS_ALARM") ||
            upper_name.starts_with("GS_WARN"))
        {
            return 95 + shell_bonus;
        }
        const int alert_bank_bonus =
            (bank_role == BnkBankRole::Environ || bank_role == BnkBankRole::Shell) ? 15 : 0;
        if (upper_name.contains("ALARM") && !upper_name.contains("SWITCH"))
            return 85 + alert_bank_bonus;
        if (upper_name.contains("ALERT"))
            return 82 + alert_bank_bonus;
        if (upper_name.contains("SIREN"))
            return 78 + alert_bank_bonus;
        if (upper_name.contains("WARN"))
            return 72 + alert_bank_bonus;
        if (upper_name.contains("ALARM"))
            return 65 + alert_bank_bonus;
        return 0;
    }
    case CombatCueSlot::Explosion:
    {
        if (upper_name.contains("BOUN") || upper_name.contains("PLACE") ||
            upper_name.contains("TOSS") || upper_name.contains("KNOCK") ||
            upper_name.contains("SMOKE") || upper_name.contains("TEAR") ||
            upper_name.contains("NERVE"))
        {
            return 0;
        }
        if (upper_name == "G_GREN_EXP" || upper_name == "G_GRENEXP_FRAG")
            return 96 + wep_bonus;
        if (upper_name.starts_with("G_GREN") &&
            (upper_name.contains("EXP") || upper_name.contains("BLAST")))
        {
            return 92 + wep_bonus;
        }
        if (upper_name.starts_with("EX_") || upper_name.contains("EXPLO"))
            return 90 + wep_bonus;
        if (upper_name.contains("_EXP") || upper_name.contains("BLAST"))
            return 82 + wep_bonus;
        if (upper_name.starts_with("G_GREN"))
            return 75 + wep_bonus;
        if (upper_name.starts_with("E_") && !IsNonExplosionEquipmentCue(upper_name))
            return 60 + wep_bonus;
        return 0;
    }
    case CombatCueSlot::NpcDeath:
    case CombatCueSlot::NpcHit:
    case CombatCueSlot::Count:
        return 0;
    }
    return 0;
}

[[nodiscard]] std::optional<asset::MonoPcm16IR>& SlotClipRef(
    LevelCombatAudioBankCues& cues, const CombatCueSlot slot) noexcept
{
    switch (slot)
    {
    case CombatCueSlot::PrimaryFire:
        return cues.primary_fire_clip;
    case CombatCueSlot::SidearmFire:
        return cues.sidearm_fire_clip;
    case CombatCueSlot::Reload:
        return cues.reload_clip;
    case CombatCueSlot::DryFire:
        return cues.dry_fire_clip;
    case CombatCueSlot::Hit:
        return cues.hit_clip;
    case CombatCueSlot::Footstep:
        return cues.footstep_clip;
    case CombatCueSlot::UiSelect:
        return cues.ui_select_clip;
    case CombatCueSlot::Objective:
        return cues.objective_clip;
    case CombatCueSlot::Alert:
        return cues.alert_clip;
    case CombatCueSlot::Explosion:
        return cues.explosion_clip;
    case CombatCueSlot::NpcDeath:
        return cues.npc_death_clip;
    case CombatCueSlot::NpcHit:
    case CombatCueSlot::Count:
        return cues.npc_hit_clip;
    }
    return cues.npc_hit_clip;
}
} // namespace

std::expected<std::vector<asset::MonoPcm16IR>, GameDataError>
GameDataService::LoadLevelSoundBankCues(
    const std::string_view level_code, const std::size_t max_cues) const
{
    if (!impl_)
    {
        return std::unexpected(
            Error(GameDataErrorCode::ForeignService, "game-data service has no mounted source"));
    }
    const auto normalized_level = NormalizeLevelCode(level_code);
    if (!normalized_level)
        return std::unexpected(normalized_level.error());
    if (max_cues == 0U)
        return std::vector<asset::MonoPcm16IR>{};

    constexpr std::uint64_t kMaxMemberReadBytes = 16ULL * 1024ULL * 1024ULL;
    constexpr std::size_t kHardMaxCues = 64U;
    constexpr std::size_t kMaxScannedBanks = 24U;
    constexpr std::size_t kMaxClipsPerBank = 48U;
    const std::size_t target_max = std::min<std::size_t>(max_cues, kHardMaxCues);

    try
    {
        const std::vector<ScopedBnkRef> bnk_refs =
            DiscoverScopedSoundBanks(impl_->files, *normalized_level);
        if (bnk_refs.empty())
            return std::vector<asset::MonoPcm16IR>{};

        const asset::DecodeLimits decode_limits = impl_->config.decode_limits;
        std::vector<asset::MonoPcm16IR> varied_cues;
        varied_cues.reserve(target_max);
        std::vector<asset::MonoPcm16IR> secondary_cues;
        std::set<std::uint64_t> seen_fine_signatures;
        std::set<std::uint64_t> seen_variety_buckets;

        std::size_t scanned_banks = 0U;
        for (const ScopedBnkRef& ref : bnk_refs)
        {
            if (varied_cues.size() >= target_max || scanned_banks >= kMaxScannedBanks)
                break;
            if (ref.role == BnkBankRole::Vox)
                continue;
            if (ref.size < retail::kBnkMinimumBytes || ref.size > kMaxMemberReadBytes)
                continue;

            std::vector<std::byte> buf(static_cast<std::size_t>(ref.size));
            if (!impl_->files.ReadRange(ref.vfs_path, ref.offset, buf))
                continue;
            ++scanned_banks;

            auto extracted =
                retail::ExtractBnkSoundBankClips(buf, kMaxClipsPerBank, 22050U, decode_limits);
            if (!extracted || extracted->empty())
                continue;

            for (asset::MonoPcm16IR& clip : *extracted)
            {
                if (varied_cues.size() >= target_max)
                    break;
                if (clip.sample_rate_hz == 0U || clip.samples.empty())
                    continue;
                // Strict <= 0.75s ceiling for short combat/UI cues (excludes truncated 600-block
                // ambient streams at 22050 Hz, which are 0.7619s).
                if (static_cast<std::uint64_t>(clip.samples.size()) * 4ULL >
                    static_cast<std::uint64_t>(clip.sample_rate_hz) * 3ULL)
                {
                    continue;
                }

                std::int32_t peak_abs = 0;
                std::uint64_t sum_abs = 0U;
                std::uint32_t zero_crossings = 0U;
                bool prev_neg = clip.samples.front() < 0;
                for (const std::int16_t s : clip.samples)
                {
                    const std::int32_t v = static_cast<std::int32_t>(s);
                    const std::int32_t abs_v = v < 0 ? -v : v;
                    if (abs_v > peak_abs)
                        peak_abs = abs_v;
                    sum_abs += static_cast<std::uint64_t>(abs_v);
                    const bool neg = s < 0;
                    if (neg != prev_neg)
                    {
                        ++zero_crossings;
                        prev_neg = neg;
                    }
                }
                if (peak_abs < retail::kBnkMinimumClipPeakSample)
                    continue;

                const std::uint64_t frame_blocks =
                    static_cast<std::uint64_t>(clip.samples.size() / 28U);
                const std::uint64_t mean_abs =
                    sum_abs / static_cast<std::uint64_t>(clip.samples.size());
                const std::uint64_t fine_sig =
                    ((frame_blocks & 0xFFFFULL) << 48U) |
                    ((static_cast<std::uint64_t>(peak_abs >> 4) & 0xFFFFULL) << 32U) |
                    (((mean_abs >> 3U) & 0xFFFFULL) << 16U) |
                    (static_cast<std::uint64_t>(zero_crossings >> 1U) & 0xFFFFULL);
                if (!seen_fine_signatures.insert(fine_sig).second)
                    continue;

                const std::uint64_t dur_bucket = frame_blocks / 4ULL;
                const std::uint64_t energy_bucket = static_cast<std::uint64_t>(peak_abs / 2048);
                const std::uint64_t zcr_bucket =
                    (static_cast<std::uint64_t>(zero_crossings) * 8ULL) /
                    static_cast<std::uint64_t>(clip.samples.size());
                const std::uint64_t variety_sig =
                    (dur_bucket << 16U) | ((energy_bucket & 0xFFULL) << 8U) | (zcr_bucket & 0xFFULL);

                if (seen_variety_buckets.insert(variety_sig).second)
                {
                    varied_cues.push_back(std::move(clip));
                }
                else if (secondary_cues.size() < target_max)
                {
                    secondary_cues.push_back(std::move(clip));
                }
            }
        }

        for (asset::MonoPcm16IR& fallback_clip : secondary_cues)
        {
            if (varied_cues.size() >= target_max)
                break;
            varied_cues.push_back(std::move(fallback_clip));
        }
        return varied_cues;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(Error(
            GameDataErrorCode::ReadFailed, "allocation failed while loading sound bank cues"));
    }
}

std::expected<LevelCombatAudioBankCues, GameDataError>
GameDataService::LoadLevelCombatSoundBankCues(const std::string_view level_code) const
{
    if (!impl_)
    {
        return std::unexpected(
            Error(GameDataErrorCode::ForeignService, "game-data service has no mounted source"));
    }
    const auto normalized_level = NormalizeLevelCode(level_code);
    if (!normalized_level)
        return std::unexpected(normalized_level.error());

    constexpr std::uint64_t kMaxMemberReadBytes = 16ULL * 1024ULL * 1024ULL;
    constexpr std::size_t kMaxScannedBanks = 24U;
    constexpr std::size_t kSlotCount = static_cast<std::size_t>(CombatCueSlot::Count);

    struct SlotState
    {
        int score = 0;
        std::uint8_t scope_rank = 255U;
        bool populated = false;
        std::size_t bank_index = static_cast<std::size_t>(-1);
        std::uint32_t adpcm_offset = 0U;
        std::uint32_t adpcm_length = 0U;
    };

    auto is_better = [](const int new_score, const std::uint8_t new_scope,
                        const SlotState& cur) noexcept -> bool {
        if (new_score <= 0)
            return false;
        if (!cur.populated)
            return true;
        if (new_scope > cur.scope_rank)
            return cur.score < 80 && new_score >= 90;
        if (new_scope < cur.scope_rank)
            return true;
        return new_score > cur.score;
    };

    try
    {
        const std::vector<ScopedBnkRef> bnk_refs =
            DiscoverScopedSoundBanks(impl_->files, *normalized_level);
        if (bnk_refs.empty())
            return LevelCombatAudioBankCues{};

        const asset::DecodeLimits decode_limits = impl_->config.decode_limits;
        LevelCombatAudioBankCues result{};
        std::array<SlotState, kSlotCount> slot_states{};
        std::vector<std::size_t> unnamed_non_vox_banks;
        bool any_named_non_vocal_match = false;

        auto all_slots_strong_level = [&]() noexcept -> bool {
            for (const SlotState& st : slot_states)
            {
                if (!st.populated || st.scope_rank != 0U || st.score < 90)
                    return false;
            }
            return true;
        };

        std::size_t scanned_banks = 0U;
        for (std::size_t bank_idx = 0U; bank_idx < bnk_refs.size(); ++bank_idx)
        {
            if (scanned_banks >= kMaxScannedBanks || all_slots_strong_level())
                break;

            const ScopedBnkRef& ref = bnk_refs[bank_idx];
            if (ref.size < retail::kBnkMinimumBytes || ref.size > kMaxMemberReadBytes)
                continue;

            std::vector<std::byte> buf(static_cast<std::size_t>(ref.size));
            if (!impl_->files.ReadRange(ref.vfs_path, ref.offset, buf))
                continue;
            ++scanned_banks;

            const auto named_cues = retail::InspectBnkNamedCues(buf, decode_limits);
            if (!named_cues)
                continue;
            if (named_cues->empty())
            {
                if (ref.role != BnkBankRole::Vox)
                    unnamed_non_vox_banks.push_back(bank_idx);
                continue;
            }

            std::vector<std::string> upper_names;
            upper_names.reserve(named_cues->size());
            for (const retail::BnkNamedCueEntry& entry : *named_cues)
                upper_names.push_back(BnkToUpperAscii(entry.name));

            struct RankedCandidate
            {
                std::size_t cue_index = 0U;
                int score = 0;
            };

            // Process PrimaryFire before SidearmFire and UiSelect before Objective so the second
            // slot in each pair can prefer a distinct ADPCM waveform when multiple matches exist.
            for (std::size_t si = 0U; si < kSlotCount; ++si)
            {
                const auto slot = static_cast<CombatCueSlot>(si);
                std::vector<RankedCandidate> candidates;
                for (std::size_t ci = 0U; ci < named_cues->size(); ++ci)
                {
                    int score = ScoreCombatCueSlot(slot, upper_names[ci], ref.role);
                    if (score <= 0)
                        continue;

                    if (slot == CombatCueSlot::SidearmFire)
                    {
                        const SlotState& primary_st =
                            slot_states[static_cast<std::size_t>(CombatCueSlot::PrimaryFire)];
                        if (primary_st.populated && primary_st.bank_index == bank_idx &&
                            ((*named_cues)[ci].adpcm_byte_offset != primary_st.adpcm_offset ||
                                (*named_cues)[ci].adpcm_byte_length != primary_st.adpcm_length))
                        {
                            score += 8;
                        }
                    }
                    else if (slot == CombatCueSlot::Objective)
                    {
                        const SlotState& ui_st =
                            slot_states[static_cast<std::size_t>(CombatCueSlot::UiSelect)];
                        if (ui_st.populated && ui_st.bank_index == bank_idx &&
                            ((*named_cues)[ci].adpcm_byte_offset != ui_st.adpcm_offset ||
                                (*named_cues)[ci].adpcm_byte_length != ui_st.adpcm_length))
                        {
                            score += 6;
                        }
                    }

                    if (is_better(score, ref.scope_rank, slot_states[si]))
                        candidates.push_back(RankedCandidate{.cue_index = ci, .score = score});
                }

                if (candidates.empty())
                    continue;

                std::stable_sort(candidates.begin(), candidates.end(),
                    [](const RankedCandidate& a, const RankedCandidate& b) {
                        return a.score > b.score;
                    });

                for (const RankedCandidate& cand : candidates)
                {
                    const retail::BnkNamedCueEntry& entry = (*named_cues)[cand.cue_index];
                    auto decoded = retail::DecodeBnkNamedCue(buf, entry, 22050U, decode_limits);
                    if (!decoded || decoded->sample_rate_hz == 0U || decoded->samples.empty())
                        continue;
                    if (PeakAbsPcm16(*decoded) < retail::kBnkMinimumClipPeakSample)
                        continue;

                    SlotClipRef(result, slot) = std::move(*decoded);
                    if (slot == CombatCueSlot::PrimaryFire)
                        result.primary_fire_cue_name = entry.name;
                    else if (slot == CombatCueSlot::SidearmFire)
                        result.sidearm_fire_cue_name = entry.name;

                    slot_states[si] = SlotState{
                        .score = cand.score,
                        .scope_rank = ref.scope_rank,
                        .populated = true,
                        .bank_index = bank_idx,
                        .adpcm_offset = entry.adpcm_byte_offset,
                        .adpcm_length = entry.adpcm_byte_length,
                    };
                    result.matched_named_cue = true;
                    if (slot != CombatCueSlot::NpcDeath && slot != CombatCueSlot::NpcHit)
                        any_named_non_vocal_match = true;
                    break;
                }
            }
        }

        // Clean fallback for synthetic/minimal non-VOX banks carrying no SBlk v3 name table.
        if (!any_named_non_vocal_match && !unnamed_non_vox_banks.empty())
        {
            for (const std::size_t bank_idx : unnamed_non_vox_banks)
            {
                const ScopedBnkRef& ref = bnk_refs[bank_idx];
                if (ref.role == BnkBankRole::Vox || ref.size < retail::kBnkMinimumBytes ||
                    ref.size > kMaxMemberReadBytes)
                {
                    continue;
                }

                std::vector<std::byte> buf(static_cast<std::size_t>(ref.size));
                if (!impl_->files.ReadRange(ref.vfs_path, ref.offset, buf))
                    continue;

                auto extracted =
                    retail::ExtractBnkSoundBankClips(buf, 8U, 22050U, decode_limits);
                if (!extracted || extracted->empty())
                    continue;

                for (asset::MonoPcm16IR& clip : *extracted)
                {
                    if (clip.sample_rate_hz == 0U || clip.samples.empty() ||
                        PeakAbsPcm16(clip) < retail::kBnkMinimumClipPeakSample)
                    {
                        continue;
                    }
                    if (ref.role == BnkBankRole::Shell)
                    {
                        if (!result.ui_select_clip)
                            result.ui_select_clip = std::move(clip);
                        else if (!result.objective_clip)
                            result.objective_clip = std::move(clip);
                    }
                    else if (ref.role == BnkBankRole::Environ)
                    {
                        if (!result.footstep_clip)
                            result.footstep_clip = std::move(clip);
                    }
                    else
                    {
                        if (!result.primary_fire_clip)
                            result.primary_fire_clip = std::move(clip);
                        else if (!result.sidearm_fire_clip)
                            result.sidearm_fire_clip = std::move(clip);
                        else if (!result.reload_clip)
                            result.reload_clip = std::move(clip);
                        else if (!result.hit_clip)
                            result.hit_clip = std::move(clip);
                    }
                }
            }
        }

        return result;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "allocation failed while loading combat sound bank cues"));
    }
}

std::expected<LevelObjectsBundleIR, GameDataError> GameDataService::LoadLevelObjectsBundle(
    const std::string_view level_code, const std::size_t max_nested_archives) const
{
    if (!impl_)
    {
        return std::unexpected(
            Error(GameDataErrorCode::ForeignService, "game-data service has no mounted source"));
    }
    const auto normalized_level = NormalizeLevelCode(level_code);
    if (!normalized_level)
        return std::unexpected(normalized_level.error());
    if (max_nested_archives == 0U)
        return LevelObjectsBundleIR{};

    const std::string objects_hog_path = "GAMEDATA/" + *normalized_level + "/OBJECTS.HOG";
    if (!impl_->files.Contains(objects_hog_path))
        return LevelObjectsBundleIR{};

    const auto file_size = impl_->files.FileSize(objects_hog_path);
    if (!file_size)
    {
        return std::unexpected(
            Error(GameDataErrorCode::ReadFailed, "unable to inspect level OBJECTS.HOG size"));
    }
    if (*file_size > impl_->config.maximum_data_hog_bytes)
    {
        return std::unexpected(DecodeFailure(
            "unable to open level OBJECTS.HOG",
            AssetError(asset::DecodeErrorCode::LimitExceeded,
                       "OBJECTS.HOG exceeds maximum_data_hog_bytes")));
    }

    const asset::DecodeLimits decode_limits = impl_->config.decode_limits;
    if (sizeof(LevelObjectsBundleIR) > decode_limits.maximum_output_bytes)
    {
        return std::unexpected(DecodeFailure(
            "unable to initialize OBJECTS.HOG bundle decode",
            AssetError(asset::DecodeErrorCode::LimitExceeded,
                       "OBJECTS.HOG bundle exceeds maximum_output_bytes")));
    }

    constexpr std::size_t kHardMaxNestedArchives = 256U;
    constexpr std::size_t kMaxObjectMeshes = 512U;
    constexpr std::size_t kMaxObjectTextures = 1024U;
    constexpr std::uint64_t kMaxMemberReadBytes = 16ULL * 1024ULL * 1024ULL;
    constexpr std::uint32_t kObjectsArchiveDepth = 2U;
    const std::size_t nested_cap = std::min(max_nested_archives, kHardMaxNestedArchives);

    std::uint64_t remaining_input_bytes = decode_limits.maximum_input_bytes;
    std::uint64_t remaining_output_bytes =
        decode_limits.maximum_output_bytes - sizeof(LevelObjectsBundleIR);
    std::uint64_t remaining_items = decode_limits.maximum_items;

    auto consume_budget = [&](const std::uint64_t input_cost, const std::uint64_t item_cost,
                              const std::uint64_t output_cost,
                              const std::string_view context) -> std::expected<void, GameDataError> {
        if (input_cost > remaining_input_bytes)
        {
            return std::unexpected(DecodeFailure(
                "unable to load OBJECTS.HOG bundle",
                AssetError(asset::DecodeErrorCode::LimitExceeded,
                           std::string(context) + " exceeds shared maximum_input_bytes")));
        }
        if (item_cost > remaining_items)
        {
            return std::unexpected(DecodeFailure(
                "unable to load OBJECTS.HOG bundle",
                AssetError(asset::DecodeErrorCode::LimitExceeded,
                           std::string(context) + " exceeds shared maximum_items")));
        }
        if (output_cost > remaining_output_bytes)
        {
            return std::unexpected(DecodeFailure(
                "unable to load OBJECTS.HOG bundle",
                AssetError(asset::DecodeErrorCode::LimitExceeded,
                           std::string(context) + " exceeds shared maximum_output_bytes")));
        }
        remaining_input_bytes -= input_cost;
        remaining_items -= item_cost;
        remaining_output_bytes -= output_cost;
        return {};
    };

    auto make_child_limits = [&]() noexcept {
        asset::DecodeLimits child = decode_limits;
        child.maximum_input_bytes = remaining_input_bytes;
        child.maximum_output_bytes = remaining_output_bytes;
        child.maximum_items = remaining_items;
        child.maximum_nesting_depth =
            kObjectsArchiveDepth > decode_limits.maximum_nesting_depth
                ? 0U
                : decode_limits.maximum_nesting_depth - kObjectsArchiveDepth;
        return child;
    };

    struct VfsReadContext
    {
        const vfs::VirtualFileSystem* files = nullptr;
        std::string path;
    };

    auto read_exact_cb = [](void* ctx_ptr, const std::uint64_t off,
                            const std::span<std::byte> out) -> std::expected<void, std::string> {
        const auto& ctx = *static_cast<const VfsReadContext*>(ctx_ptr);
        return ctx.files->ReadRange(ctx.path, off, out);
    };

    auto to_lower_ascii = [](const std::string_view sv) {
        std::string out;
        out.reserve(sv.size());
        for (const char ch : sv)
        {
            if (ch >= 'A' && ch <= 'Z')
                out.push_back(static_cast<char>(ch - 'A' + 'a'));
            else
                out.push_back(ch);
        }
        return out;
    };

    try
    {
        VfsReadContext ctx{.files = &impl_->files, .path = objects_hog_path};
        const archive::HogReadSource read_src{
            .size = *file_size,
            .context = &ctx,
            .read_exact = read_exact_cb,
        };
        auto outer_idx = archive::HogIndex::Open(read_src);
        if (!outer_idx)
        {
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                                         "invalid level OBJECTS.HOG: " + outer_idx.error()));
        }
        if (auto dir_budget = consume_budget(0U, outer_idx->entries().size(), 0U,
                                             "OBJECTS.HOG directory");
            !dir_budget)
        {
            return std::unexpected(dir_budget.error());
        }

        LevelObjectsBundleIR result{};
        std::set<std::string> seen_vums;
        std::set<std::string> seen_tdxs;

        for (const archive::HogEntry& outer_entry : outer_idx->entries())
        {
            if (result.nested_hog_count >= nested_cap)
                break;
            const std::string outer_lower = to_lower_ascii(outer_entry.name);
            if (!outer_lower.ends_with(".hog"))
                continue;
            if (decode_limits.maximum_nesting_depth < kObjectsArchiveDepth)
            {
                return std::unexpected(DecodeFailure(
                    "unable to open nested OBJECTS.HOG archive",
                    AssetError(asset::DecodeErrorCode::LimitExceeded,
                               "OBJECTS.HOG nesting depth exceeds maximum_nesting_depth")));
            }
            if (outer_entry.offset > *file_size ||
                outer_entry.size > *file_size - outer_entry.offset)
            {
                return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                                             "OBJECTS.HOG nested entry extends past archive EOF"));
            }
            if (outer_entry.size > impl_->config.maximum_nested_hog_bytes)
            {
                return std::unexpected(DecodeFailure(
                    "unable to open nested OBJECTS.HOG archive",
                    AssetError(asset::DecodeErrorCode::LimitExceeded,
                               "nested OBJECTS.HOG entry exceeds maximum_nested_hog_bytes")));
            }

            auto nested_idx = archive::HogIndex::OpenRange(
                read_src,
                archive::HogFileRange{.offset = outer_entry.offset, .size = outer_entry.size},
                impl_->config.maximum_nested_hog_bytes);
            if (!nested_idx)
            {
                return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                                             "invalid nested OBJECTS.HOG archive: " +
                                                 nested_idx.error()));
            }
            if (auto nested_dir_budget = consume_budget(
                    0U, nested_idx->entries().size(), 0U, "nested OBJECTS.HOG directory");
                !nested_dir_budget)
            {
                return std::unexpected(nested_dir_budget.error());
            }
            ++result.nested_hog_count;

            for (const archive::HogEntry& member : nested_idx->entries())
            {
                if (member.offset > outer_entry.size ||
                    member.size > outer_entry.size - member.offset)
                {
                    return std::unexpected(
                        Error(GameDataErrorCode::MalformedArchive,
                              "nested OBJECTS.HOG member extends past container EOF"));
                }
                if (member.size == 0U)
                    continue;

                const std::string member_lower = to_lower_ascii(member.name);
                const bool is_vum = member_lower.ends_with(".vum");
                const bool is_tdx = !is_vum && member_lower.ends_with(".tdx");
                if (!is_vum && !is_tdx)
                    continue;
                if (is_vum && (result.meshes.size() >= kMaxObjectMeshes ||
                               seen_vums.contains(member_lower)))
                {
                    continue;
                }
                if (is_tdx && (result.textures.size() >= kMaxObjectTextures ||
                               seen_tdxs.contains(member_lower)))
                {
                    continue;
                }
                if (member_lower.size() > decode_limits.maximum_string_bytes)
                {
                    return std::unexpected(DecodeFailure(
                        "unable to load OBJECTS.HOG member",
                        AssetError(asset::DecodeErrorCode::LimitExceeded,
                                   "OBJECTS.HOG member name exceeds maximum_string_bytes")));
                }
                if (member.size > kMaxMemberReadBytes || member.size > remaining_input_bytes)
                {
                    return std::unexpected(DecodeFailure(
                        "unable to load OBJECTS.HOG member",
                        AssetError(asset::DecodeErrorCode::LimitExceeded,
                                   "OBJECTS.HOG member exceeds shared input budget")));
                }
                if (member.size > decode_limits.maximum_scratch_bytes)
                {
                    return std::unexpected(DecodeFailure(
                        "unable to load OBJECTS.HOG member",
                        AssetError(asset::DecodeErrorCode::LimitExceeded,
                                   "OBJECTS.HOG member exceeds maximum_scratch_bytes")));
                }

                std::vector<std::byte> buf(static_cast<std::size_t>(member.size));
                if (!impl_->files.ReadRange(
                        objects_hog_path, outer_entry.offset + member.offset, buf))
                {
                    if (is_vum)
                        ++result.skipped_vum_count;
                    else
                        ++result.skipped_tdx_count;
                    continue;
                }

                if (is_vum)
                {
                    const asset::DecodeLimits child_limits = make_child_limits();
                    auto geom = retail::DecodeVumVisualGeometry(buf, child_limits);
                    if (!geom)
                    {
                        if (geom.error().code == asset::DecodeErrorCode::LimitExceeded ||
                            geom.error().code == asset::DecodeErrorCode::Overflow)
                        {
                            return std::unexpected(DecodeFailure(
                                "unable to decode OBJECTS.HOG visual geometry", geom.error()));
                        }
                        ++result.skipped_vum_count;
                        continue;
                    }

                    std::uint64_t geom_items = 0U;
                    std::uint64_t geom_output = sizeof(LevelObjectMeshEntry) + member_lower.size();
                    for (const auto& mesh : geom->meshes)
                    {
                        std::uint64_t pos_b = 0U;
                        std::uint64_t uv_b = 0U;
                        std::uint64_t col_b = 0U;
                        std::uint64_t idx_b = 0U;
                        if (!Add(geom_items, 1U, geom_items) ||
                            !Add(geom_items, mesh.positions.size(), geom_items) ||
                            !Add(geom_items, mesh.uvs.size(), geom_items) ||
                            !Add(geom_items, mesh.colors.size(), geom_items) ||
                            !Add(geom_items, mesh.triangle_indices.size(), geom_items) ||
                            !Multiply(mesh.positions.size(), sizeof(asset::Float3IR), pos_b) ||
                            !Multiply(mesh.uvs.size(), sizeof(std::array<float, 2>), uv_b) ||
                            !Multiply(mesh.colors.size(), sizeof(asset::Float3IR), col_b) ||
                            !Multiply(mesh.triangle_indices.size(), sizeof(std::uint32_t), idx_b) ||
                            !Add(geom_output, sizeof(retail::VumVisualMeshIR), geom_output) ||
                            !Add(geom_output, pos_b, geom_output) ||
                            !Add(geom_output, uv_b, geom_output) ||
                            !Add(geom_output, col_b, geom_output) ||
                            !Add(geom_output, idx_b, geom_output))
                        {
                            return std::unexpected(DecodeFailure(
                                "unable to account OBJECTS.HOG visual geometry",
                                AssetError(asset::DecodeErrorCode::Overflow,
                                           "OBJECTS.HOG mesh size overflows")));
                        }
                    }

                    auto catalog = retail::DecodeVumMaterialCatalogMeasured(buf, child_limits);
                    if (!catalog)
                    {
                        if (catalog.error().code == asset::DecodeErrorCode::LimitExceeded ||
                            catalog.error().code == asset::DecodeErrorCode::Overflow)
                        {
                            return std::unexpected(DecodeFailure(
                                "unable to decode OBJECTS.HOG material catalog",
                                catalog.error()));
                        }
                        ++result.skipped_vum_count;
                        continue;
                    }

                    std::uint64_t total_items = 0U;
                    std::uint64_t total_output = 0U;
                    if (!Add(geom_items, catalog->decoded_items, total_items) ||
                        !Add(total_items, 1U, total_items) ||
                        !Add(geom_output, catalog->logical_output_bytes, total_output))
                    {
                        return std::unexpected(DecodeFailure(
                            "unable to account OBJECTS.HOG mesh entry",
                            AssetError(asset::DecodeErrorCode::Overflow,
                                       "OBJECTS.HOG mesh entry size overflows")));
                    }
                    if (auto charged = consume_budget(
                            member.size, total_items, total_output, "OBJECTS.HOG .VUM entry");
                        !charged)
                    {
                        return std::unexpected(charged.error());
                    }

                    seen_vums.insert(member_lower);
                    result.meshes.push_back(LevelObjectMeshEntry{
                        .vum_name = member_lower,
                        .geometry = std::move(*geom),
                        .material_catalog = std::move(catalog->catalog),
                    });
                }
                else
                {
                    auto tex = retail::DecodeTdxTextureStorageMeasured(buf, make_child_limits());
                    if (!tex)
                    {
                        if (tex.error().code == asset::DecodeErrorCode::LimitExceeded ||
                            tex.error().code == asset::DecodeErrorCode::Overflow)
                        {
                            return std::unexpected(DecodeFailure(
                                "unable to decode OBJECTS.HOG texture", tex.error()));
                        }
                        ++result.skipped_tdx_count;
                        continue;
                    }

                    std::uint64_t total_items = 0U;
                    std::uint64_t total_output = 0U;
                    if (!Add(tex->decoded_items, 1U, total_items) ||
                        !Add(tex->logical_output_bytes,
                             sizeof(LevelObjectTextureEntry) + member_lower.size(),
                             total_output))
                    {
                        return std::unexpected(DecodeFailure(
                            "unable to account OBJECTS.HOG texture entry",
                            AssetError(asset::DecodeErrorCode::Overflow,
                                       "OBJECTS.HOG texture entry size overflows")));
                    }
                    if (auto charged = consume_budget(
                            member.size, total_items, total_output, "OBJECTS.HOG .TDX entry");
                        !charged)
                    {
                        return std::unexpected(charged.error());
                    }

                    seen_tdxs.insert(member_lower);
                    result.textures.push_back(LevelObjectTextureEntry{
                        .tdx_name = member_lower,
                        .texture = std::move(tex->storage),
                    });
                }
            }
        }
        return result;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(Error(
            GameDataErrorCode::ReadFailed, "allocation failed while loading OBJECTS.HOG bundle"));
    }
}

namespace
{
constexpr std::string_view kWeaponsDatabaseGamePath = "GAMEDATA/COMMON/WEAPONS.WDB";
constexpr std::size_t kWeaponsDatabaseHeaderBytes = 16U;
constexpr std::size_t kWeaponsDatabaseRecordBytes = 320U;
constexpr std::uint32_t kWeaponsDatabaseExpectedVersion = 4U;
constexpr std::uint32_t kWeaponsDatabaseMaximumRecords = 1024U;
constexpr std::uint64_t kMaxFrontEndTextAssetBytes = 256ULL * 1024ULL;
constexpr std::size_t kMaxCustomizationSlotOptions = 250U;

[[nodiscard]] std::string ContentToUpperAscii(const std::string_view input)
{
    std::string out;
    out.reserve(input.size());
    for (const char ch : input)
    {
        if (ch >= 'a' && ch <= 'z')
            out.push_back(static_cast<char>(ch - 'a' + 'A'));
        else
            out.push_back(ch);
    }
    return out;
}

void SplitUpperStemAndExt(
    const std::string_view raw_path, std::string& out_stem, std::string& out_ext)
{
    std::string upper = ContentToUpperAscii(raw_path);
    if (const std::size_t slash = upper.find_last_of("/\\"); slash != std::string::npos)
        upper.erase(0U, slash + 1U);
    const std::size_t dot = upper.rfind('.');
    if (dot == std::string::npos || dot == 0U)
    {
        out_stem = std::move(upper);
        out_ext.clear();
    }
    else
    {
        out_stem = upper.substr(0U, dot);
        out_ext = upper.substr(dot);
    }
}

[[nodiscard]] std::string SanitizeCp1252TextForUi(
    const std::string_view raw, const bool preserve_newlines)
{
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0U; i < raw.size(); ++i)
    {
        const auto byte = static_cast<unsigned char>(raw[i]);
        if (byte == '\r')
        {
            if (i + 1U < raw.size() && raw[i + 1U] == '\n')
                ++i;
            out.push_back(preserve_newlines ? '\n' : ' ');
            continue;
        }
        if (byte == '\n')
        {
            out.push_back(preserve_newlines ? '\n' : ' ');
            continue;
        }
        if (byte == '\t')
        {
            out.push_back(' ');
            continue;
        }
        if (byte >= 0x20U && byte <= 0x7EU)
        {
            out.push_back(static_cast<char>(byte));
            continue;
        }
        switch (byte)
        {
        case 0x85U:
            out += "...";
            break;
        case 0x91U:
        case 0x92U:
            out.push_back('\'');
            break;
        case 0x93U:
        case 0x94U:
            out.push_back('"');
            break;
        case 0x95U:
        case 0x96U:
        case 0x97U:
            out.push_back('-');
            break;
        case 0xA0U:
            out.push_back(' ');
            break;
        default:
            if (byte >= 0xC0U && byte <= 0xC5U)
                out.push_back('A');
            else if (byte == 0xC7U)
                out.push_back('C');
            else if (byte >= 0xC8U && byte <= 0xCBU)
                out.push_back('E');
            else if (byte >= 0xCCU && byte <= 0xCFU)
                out.push_back('I');
            else if (byte == 0xD1U)
                out.push_back('N');
            else if ((byte >= 0xD2U && byte <= 0xD6U) || byte == 0xD8U)
                out.push_back('O');
            else if (byte >= 0xD9U && byte <= 0xDCU)
                out.push_back('U');
            else if (byte == 0xDDU)
                out.push_back('Y');
            else if (byte >= 0xE0U && byte <= 0xE5U)
                out.push_back('a');
            else if (byte == 0xE7U)
                out.push_back('c');
            else if (byte >= 0xE8U && byte <= 0xEBU)
                out.push_back('e');
            else if (byte >= 0xECU && byte <= 0xEFU)
                out.push_back('i');
            else if (byte == 0xF1U)
                out.push_back('n');
            else if ((byte >= 0xF2U && byte <= 0xF6U) || byte == 0xF8U)
                out.push_back('o');
            else if (byte >= 0xF9U && byte <= 0xFCU)
                out.push_back('u');
            else if (byte == 0xFDU || byte == 0xFFU)
                out.push_back('y');
            break;
        }
    }

    auto is_trim_ws = [preserve_newlines](const char ch) noexcept {
        return ch == ' ' || (!preserve_newlines && ch == '\n');
    };
    while (!out.empty() && is_trim_ws(out.back()))
        out.pop_back();
    if (!preserve_newlines)
    {
        std::size_t lead = 0U;
        while (lead < out.size() && out[lead] == ' ')
            ++lead;
        if (lead > 0U)
            out.erase(0U, lead);
    }
    return out;
}

[[nodiscard]] asset::DecodeResult<std::string> ExtractFixedAsciiField(
    const std::span<const std::byte> field, const std::uint64_t maximum_string_bytes)
{
    std::size_t len = 0U;
    while (len < field.size() && field[len] != std::byte{0})
        ++len;
    if (len > maximum_string_bytes)
    {
        return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
            "weapons database string field exceeds string limit"));
    }
    std::string out;
    out.reserve(len);
    for (std::size_t i = 0U; i < len; ++i)
    {
        const auto ch = std::to_integer<unsigned char>(field[i]);
        if (ch < 0x20U || ch > 0x7EU)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::Malformed,
                "weapons database string field contains non-printable byte"));
        }
        out.push_back(static_cast<char>(ch));
    }
    return out;
}

[[nodiscard]] std::string FormatWeaponKeyDisplayName(const std::string_view key)
{
    std::string out;
    out.reserve(key.size());
    bool prev_space = true;
    for (const char ch : key)
    {
        const char mapped = (ch == '_') ? ' ' : ch;
        if (mapped == ' ')
        {
            if (!prev_space)
            {
                out.push_back(' ');
                prev_space = true;
            }
        }
        else
        {
            out.push_back(mapped);
            prev_space = false;
        }
    }
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    return out;
}

[[nodiscard]] WeaponMeshArchetype ClassifyWeaponDatabaseEntry(
    const std::uint32_t category_id,
    const std::uint32_t max_range,
    const std::uint32_t magazine_capacity,
    bool& out_is_sidearm) noexcept
{
    out_is_sidearm = false;
    switch (category_id)
    {
    case 3U:
        out_is_sidearm = true;
        return WeaponMeshArchetype::Sidearm;
    case 5U:
        return WeaponMeshArchetype::Smg;
    case 2U:
        if (max_range >= 230U && magazine_capacity > 0U && magazine_capacity <= 12U)
            return WeaponMeshArchetype::Marksman;
        return WeaponMeshArchetype::Carbine;
    case 6U:
    case 7U:
    case 8U:
    case 9U:
        return WeaponMeshArchetype::Gadget;
    default:
        return WeaponMeshArchetype::Unknown;
    }
}

[[nodiscard]] std::string MakeCustomizationOptionLabel(
    const std::string_view skm_stem, const std::string_view tdx_stem)
{
    std::string style;
    if (skm_stem.size() >= 9U)
        style.assign(skm_stem.substr(6U, 3U));
    std::string color;
    if (tdx_stem.size() >= 11U)
    {
        std::string_view tail = tdx_stem.substr(10U);
        if (!tail.empty() && tail.back() >= '0' && tail.back() <= '9')
            tail.remove_suffix(1U);
        while (!tail.empty() && tail.back() == '-')
            tail.remove_suffix(1U);
        color.assign(tail);
    }
    if (style.empty())
        return color;
    if (color.empty())
        return style;
    return style + " " + color;
}

[[nodiscard]] std::string CanonicalToneTextureKey(const std::string_view tdx_stem)
{
    std::string key(tdx_stem);
    if (key.size() >= 10U && key[9U] >= '1' && key[9U] <= '4')
        key[9U] = '#';
    return key;
}

[[nodiscard]] std::vector<AgentMeshTexOption> BuildCustomizationSlotOptions(
    const char gender_prefix,
    const std::string_view slot_tag,
    const std::vector<std::string>& all_skms,
    const std::vector<std::string>& all_tdxs,
    const bool optional_slot,
    const std::string_view default_skm,
    const std::string_view default_tdx)
{
    std::vector<std::string> slot_skms;
    for (const std::string& stem : all_skms)
    {
        if (stem.size() >= 10U && stem[0U] == gender_prefix &&
            stem.compare(1U, 4U, slot_tag) == 0 && stem.compare(6U, 3U, "BLA") != 0)
        {
            slot_skms.push_back(stem);
        }
    }
    std::sort(slot_skms.begin(), slot_skms.end());
    slot_skms.erase(std::unique(slot_skms.begin(), slot_skms.end()), slot_skms.end());

    std::vector<std::string> slot_tdxs;
    for (const std::string& stem : all_tdxs)
    {
        if (stem.size() >= 10U && (stem[0U] == gender_prefix || stem[0U] == '_') &&
            stem.compare(1U, 4U, slot_tag) == 0)
        {
            slot_tdxs.push_back(stem);
        }
    }
    std::sort(slot_tdxs.begin(), slot_tdxs.end());
    slot_tdxs.erase(std::unique(slot_tdxs.begin(), slot_tdxs.end()), slot_tdxs.end());

    std::vector<AgentMeshTexOption> options;
    std::set<std::pair<std::string, std::string>> seen_pairs;

    auto push_option = [&](const std::string& skm, const std::string& tdx) {
        if (options.size() >= kMaxCustomizationSlotOptions)
            return;
        const std::pair<std::string, std::string> key{skm, CanonicalToneTextureKey(tdx)};
        if (!seen_pairs.insert(key).second)
            return;
        options.push_back(AgentMeshTexOption{
            .label = MakeCustomizationOptionLabel(skm, tdx),
            .skm_stem = skm,
            .tdx_stem = tdx,
        });
    };

    if (optional_slot)
    {
        options.push_back(AgentMeshTexOption{
            .label = "NONE",
            .skm_stem = {},
            .tdx_stem = {},
        });
    }
    else if (!default_skm.empty())
    {
        push_option(std::string(default_skm), std::string(default_tdx));
    }

    auto matching_tdxs_for_style = [&](const std::string_view style) -> std::vector<std::string> {
        std::vector<std::string> matches;
        std::set<std::string> seen_canon;
        for (const std::string& tdx : slot_tdxs)
        {
            if (tdx.compare(6U, 3U, style) != 0)
                continue;
            const std::string canon = CanonicalToneTextureKey(tdx);
            if (seen_canon.insert(canon).second)
                matches.push_back(tdx);
        }
        return matches;
    };

    auto pick_primary_tdx = [](const std::vector<std::string>& matches) -> std::string {
        if (matches.empty())
            return {};
        for (const std::string_view pref : {"BLAC", "BROW", "OLIV", "DEFA"})
        {
            for (const std::string& tdx : matches)
            {
                if (tdx.find(pref) != std::string::npos)
                    return tdx;
            }
        }
        return matches.front();
    };

    // Pass 1: one primary colorway per distinct 3D mesh silhouette so early clicks change shape.
    std::vector<std::vector<std::string>> matches_by_skm;
    matches_by_skm.reserve(slot_skms.size());
    for (const std::string& skm : slot_skms)
    {
        std::vector<std::string> matches = matching_tdxs_for_style(std::string_view(skm).substr(6U, 3U));
        if (skm != default_skm || optional_slot)
            push_option(skm, pick_primary_tdx(matches));
        matches_by_skm.push_back(std::move(matches));
    }

    // Pass 2: remaining distinct colorways across all discovered meshes.
    for (std::size_t i = 0U; i < slot_skms.size(); ++i)
    {
        for (const std::string& tdx : matches_by_skm[i])
        {
            if (options.size() >= kMaxCustomizationSlotOptions)
                return options;
            push_option(slot_skms[i], tdx);
        }
    }

    return options;
}

[[nodiscard]] bool OpenFrontEndHogMemberNames(
    const vfs::VirtualFileSystem& files,
    const std::string_view game_path,
    std::vector<std::string>& out_names)
{
    const auto file_size = files.FileSize(game_path);
    if (!file_size || *file_size == 0U)
        return false;

    struct ReadCtx final
    {
        const vfs::VirtualFileSystem* vfs = nullptr;
        std::string path;
    };
    ReadCtx ctx{.vfs = &files, .path = std::string(game_path)};
    const archive::HogReadSource src{
        .size = *file_size,
        .context = &ctx,
        .read_exact = [](void* raw_ctx, const std::uint64_t off,
                         const std::span<std::byte> out) -> std::expected<void, std::string> {
            const auto& c = *static_cast<const ReadCtx*>(raw_ctx);
            return c.vfs->ReadRange(c.path, off, out);
        },
    };
    const auto index = archive::HogIndex::Open(src);
    if (!index)
        return false;

    out_names.clear();
    out_names.reserve(index->entries().size());
    for (const archive::HogEntry& entry : index->entries())
        out_names.push_back(entry.name);
    return true;
}
} // namespace

asset::DecodeResult<std::vector<LoadedWeaponDatabaseEntry>> ParseWeaponsDatabase(
    const std::span<const std::byte> bytes, const asset::DecodeLimits limits)
{
    try
    {
        if (bytes.size() > limits.maximum_input_bytes)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "weapons database exceeds decoder input byte limit"));
        }
        if (bytes.size() < kWeaponsDatabaseHeaderBytes)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::Truncated,
                "weapons database header is truncated"));
        }

        const std::uint32_t version = ReadU32(bytes, 0U);
        const std::uint32_t count = ReadU32(bytes, 4U);
        if (version != kWeaponsDatabaseExpectedVersion)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::UnsupportedVariant,
                "weapons database version is unsupported"));
        }
        if (count > kWeaponsDatabaseMaximumRecords || count > limits.maximum_items)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "weapons database record count exceeds limit"));
        }

        std::uint64_t payload_bytes = 0U;
        std::uint64_t expected_bytes = 0U;
        if (!Multiply(count, kWeaponsDatabaseRecordBytes, payload_bytes) ||
            !Add(kWeaponsDatabaseHeaderBytes, payload_bytes, expected_bytes))
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                "weapons database byte length overflows"));
        }
        if (bytes.size() < expected_bytes)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::Truncated,
                "weapons database payload is truncated"));
        }
        if (bytes.size() > expected_bytes)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::Malformed,
                "weapons database contains unexpected trailing bytes"));
        }

        std::uint64_t estimated_output = 0U;
        if (!Multiply(count, sizeof(LoadedWeaponDatabaseEntry), estimated_output))
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::Overflow,
                "weapons database output size overflows"));
        }
        if (estimated_output > limits.maximum_output_bytes)
        {
            return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
                "weapons database output exceeds decoder output byte limit"));
        }

        std::vector<LoadedWeaponDatabaseEntry> entries;
        entries.reserve(count);
        for (std::uint32_t i = 0U; i < count; ++i)
        {
            const std::span<const std::byte> rec = bytes.subspan(
                kWeaponsDatabaseHeaderBytes + static_cast<std::size_t>(i) * kWeaponsDatabaseRecordBytes,
                kWeaponsDatabaseRecordBytes);

            auto model_skl = ExtractFixedAsciiField(rec.subspan(0U, 16U), limits.maximum_string_bytes);
            if (!model_skl)
                return std::unexpected(model_skl.error());
            auto fire_cue = ExtractFixedAsciiField(rec.subspan(16U, 16U), limits.maximum_string_bytes);
            if (!fire_cue)
                return std::unexpected(fire_cue.error());
            auto reload_cue = ExtractFixedAsciiField(rec.subspan(32U, 16U), limits.maximum_string_bytes);
            if (!reload_cue)
                return std::unexpected(reload_cue.error());
            auto name_key = ExtractFixedAsciiField(rec.subspan(128U, 16U), limits.maximum_string_bytes);
            if (!name_key)
                return std::unexpected(name_key.error());

            const std::uint32_t category_id = ReadU32(rec, 48U);
            const std::uint32_t damage = ReadU32(rec, 52U);
            const std::uint32_t effective_range = ReadU32(rec, 56U);
            const std::uint32_t max_range = ReadU32(rec, 60U);
            const float fire_rate_param = std::bit_cast<float>(ReadU32(rec, 80U));
            const float reload_duration = std::bit_cast<float>(ReadU32(rec, 84U));
            if (!std::isfinite(fire_rate_param) || !std::isfinite(reload_duration))
            {
                return std::unexpected(AssetError(asset::DecodeErrorCode::Malformed,
                    "weapons database record contains non-finite float field"));
            }
            const std::uint32_t magazine_capacity = ReadU32(rec, 112U);
            const std::uint32_t reserve_magazines = ReadU32(rec, 116U);

            bool is_sidearm = false;
            const WeaponMeshArchetype archetype = ClassifyWeaponDatabaseEntry(
                category_id, max_range, magazine_capacity, is_sidearm);

            entries.push_back(LoadedWeaponDatabaseEntry{
                .record_index = static_cast<std::uint16_t>(i),
                .model_skl = std::move(*model_skl),
                .fire_sound_cue = std::move(*fire_cue),
                .reload_sound_cue = std::move(*reload_cue),
                .display_name = FormatWeaponKeyDisplayName(*name_key),
                .category_id = category_id,
                .damage = damage,
                .effective_range = effective_range,
                .max_range = max_range,
                .magazine_capacity = magazine_capacity,
                .reserve_magazines = reserve_magazines,
                .fire_rate_param = fire_rate_param,
                .reload_duration_seconds = reload_duration,
                .archetype = archetype,
                .is_sidearm = is_sidearm,
            });
        }
        return entries;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(AssetError(asset::DecodeErrorCode::LimitExceeded,
            "weapons database allocation failed"));
    }
}

std::expected<AgentCustomizationCatalog, GameDataError>
GameDataService::DiscoverAgentCustomizationCatalog() const
{
    if (!impl_)
    {
        return std::unexpected(Error(GameDataErrorCode::ForeignService,
            "game-data service has no mounted source"));
    }

    constexpr std::string_view kManSkmPath = "GAMEDATA/FRONTEND/MANSKM.HOG";
    constexpr std::string_view kManTexPath = "GAMEDATA/FRONTEND/MANTEX.HOG";
    constexpr std::string_view kMaleSklPath = "GAMEDATA/FRONTEND/MALE.SKL";
    constexpr std::string_view kFemaleSklPath = "GAMEDATA/FRONTEND/FEMALE.SKL";
    constexpr std::string_view kManSortPath = "GAMEDATA/FRONTEND/MANSORT2.TXT";
    constexpr std::string_view kManLightPath = "GAMEDATA/FRONTEND/MANLIGHT.TXT";

    try
    {
        if (!impl_->files.Contains(kManSkmPath) || !impl_->files.Contains(kManTexPath))
            return AgentCustomizationCatalog{};

        std::vector<std::string> skm_archive_members;
        std::vector<std::string> tex_archive_members;
        if (!OpenFrontEndHogMemberNames(impl_->files, kManSkmPath, skm_archive_members) ||
            !OpenFrontEndHogMemberNames(impl_->files, kManTexPath, tex_archive_members))
        {
            return std::unexpected(Error(GameDataErrorCode::MalformedArchive,
                "front-end agent customization archive is malformed"));
        }

        std::vector<std::string> all_skms;
        std::set<std::string> bon_stems;
        for (const std::string& name : skm_archive_members)
        {
            std::string stem;
            std::string ext;
            SplitUpperStemAndExt(name, stem, ext);
            if (stem.empty())
                continue;
            if (ext == ".SKM")
                all_skms.push_back(std::move(stem));
            else if (ext == ".BON")
                bon_stems.insert(std::move(stem));
        }
        std::sort(all_skms.begin(), all_skms.end());
        all_skms.erase(std::unique(all_skms.begin(), all_skms.end()), all_skms.end());

        std::vector<std::string> all_tdxs;
        all_tdxs.reserve(tex_archive_members.size());
        for (const std::string& name : tex_archive_members)
        {
            std::string stem;
            std::string ext;
            SplitUpperStemAndExt(name, stem, ext);
            if (!stem.empty() && ext == ".TDX")
                all_tdxs.push_back(std::move(stem));
        }
        std::sort(all_tdxs.begin(), all_tdxs.end());
        all_tdxs.erase(std::unique(all_tdxs.begin(), all_tdxs.end()), all_tdxs.end());

        auto has_tdx = [&](const std::string_view stem) -> bool {
            return std::binary_search(all_tdxs.begin(), all_tdxs.end(), std::string(stem));
        };

        AgentCustomizationCatalog catalog{};
        catalog.body_shape_bon_stems.push_back({});
        if (bon_stems.contains("PC_JACKED"))
            catalog.body_shape_bon_stems.emplace_back("PC_JACKED");
        if (bon_stems.contains("PC_SKINNY"))
            catalog.body_shape_bon_stems.emplace_back("PC_SKINNY");

        const std::array<std::string_view, 2U> skl_paths{kMaleSklPath, kFemaleSklPath};
        const std::array<std::string_view, 2U> skl_stems{"MALE", "FEMALE"};
        const std::array<char, 2U> gender_prefixes{'1', '2'};

        bool any_gender_present = false;
        for (std::size_t g_idx = 0U; g_idx < 2U; ++g_idx)
        {
            if (!impl_->files.Contains(skl_paths[g_idx]))
                continue;
            const auto skl_bytes = impl_->files.Read(skl_paths[g_idx], kMaxFrontEndTextAssetBytes);
            if (!skl_bytes)
                continue;
            const auto manifest = retail::DecodeSklManifest(*skl_bytes, impl_->config.decode_limits);
            if (!manifest)
                continue;

            any_gender_present = true;
            const char g_char = gender_prefixes[g_idx];
            AgentGenderCatalog& gc = catalog.genders[g_idx];
            gc.base_skl_stem = std::string(skl_stems[g_idx]);
            gc.skeleton_filename = ContentToUpperAscii(manifest->skel_filename);

            std::string default_hair_skm;
            std::string default_hair_tdx;
            std::string default_eye_tdx;
            std::string default_shirt_skm;
            std::string default_shirt_tdx;
            std::string default_pants_skm;
            std::string default_pants_tdx;
            std::string default_boots_skm;
            std::string default_boots_tdx;
            bool has_beard_part = false;

            for (const retail::SklPartBinding& part : manifest->parts)
            {
                std::string mstem;
                std::string mext;
                std::string tstem;
                std::string text;
                SplitUpperStemAndExt(part.skm_name, mstem, mext);
                SplitUpperStemAndExt(part.tdx_name, tstem, text);
                if (mstem.size() < 5U || mstem[0U] != g_char)
                    continue;
                const std::string_view slot = std::string_view(mstem).substr(1U, 4U);
                if (slot == "HAIR")
                {
                    default_hair_skm = std::move(mstem);
                    default_hair_tdx = std::move(tstem);
                }
                else if (slot == "EYE-")
                {
                    default_eye_tdx = std::move(tstem);
                }
                else if (slot == "BEAR")
                {
                    has_beard_part = true;
                }
                else if (slot == "SHIR")
                {
                    default_shirt_skm = std::move(mstem);
                    default_shirt_tdx = std::move(tstem);
                }
                else if (slot == "LEGS")
                {
                    default_pants_skm = std::move(mstem);
                    default_pants_tdx = std::move(tstem);
                }
                else if (slot == "BOOT")
                {
                    default_boots_skm = std::move(mstem);
                    default_boots_tdx = std::move(tstem);
                }
            }

            // Faces, neck, and hand skin-tone textures (tones '1'..'4').
            const std::string head_prefix = std::string(1U, g_char) + "HEAD_PLA";
            const std::string neck_prefix = std::string(1U, g_char) + "NECK_PLA";
            const std::string hand_prefix = std::string(1U, g_char) + "HAND_BAR";
            for (const std::string& tdx : all_tdxs)
            {
                if (tdx.size() >= 10U && tdx.starts_with(head_prefix) &&
                    tdx[9U] >= '1' && tdx[9U] <= '4')
                {
                    const auto tone = static_cast<std::size_t>(tdx[9U] - '1');
                    gc.face_tdx_by_tone[tone].push_back(tdx);
                }
                else if (tdx.size() >= 10U && tdx.starts_with(neck_prefix) &&
                         tdx[9U] >= '1' && tdx[9U] <= '4')
                {
                    const auto tone = static_cast<std::size_t>(tdx[9U] - '1');
                    if (gc.neck_tdx_by_tone[tone].empty() ||
                        tdx == (neck_prefix + tdx[9U] + "----0"))
                    {
                        gc.neck_tdx_by_tone[tone] = tdx;
                    }
                }
                else if (tdx.size() >= 10U && tdx.starts_with(hand_prefix) &&
                         tdx[9U] >= '1' && tdx[9U] <= '4')
                {
                    const auto tone = static_cast<std::size_t>(tdx[9U] - '1');
                    if (gc.hand_tdx_by_tone[tone].empty() ||
                        tdx == (hand_prefix + tdx[9U] + "----0"))
                    {
                        gc.hand_tdx_by_tone[tone] = tdx;
                    }
                }
            }

            // Hair styles (<G>HAIR_<STYLE>_HAIR0 + _HAT-0) and matching colors (<G>HAIR_<STYLE>_*).
            const std::string hair_prefix = std::string(1U, g_char) + "HAIR_";
            std::map<std::string, AgentHairOption> hair_by_style;
            for (const std::string& skm : all_skms)
            {
                if (skm.size() < 10U || !skm.starts_with(hair_prefix))
                    continue;
                const std::string style = skm.substr(6U, 3U);
                if (style == "BLA")
                    continue;
                AgentHairOption& opt = hair_by_style[style];
                opt.style_code = style;
                if (skm.find("_HAT") != std::string::npos)
                    opt.hat_hair_skm = skm;
                else
                    opt.hair_skm = skm;
            }
            std::string default_hair_style;
            if (default_hair_skm.size() >= 9U && default_hair_skm.starts_with(hair_prefix))
                default_hair_style = default_hair_skm.substr(6U, 3U);

            auto finalize_hair_option = [&](AgentHairOption& opt, const bool is_default) {
                const std::string cprefix = hair_prefix + opt.style_code + "_";
                for (const std::string& tdx : all_tdxs)
                {
                    if (tdx.starts_with(cprefix))
                        opt.color_tdx_stems.push_back(tdx);
                }
                if (is_default && !default_hair_tdx.empty())
                {
                    const auto it = std::find(
                        opt.color_tdx_stems.begin(), opt.color_tdx_stems.end(), default_hair_tdx);
                    if (it != opt.color_tdx_stems.end())
                        std::rotate(opt.color_tdx_stems.begin(), it, it + 1);
                }
            };

            if (!default_hair_style.empty())
            {
                if (const auto it = hair_by_style.find(default_hair_style);
                    it != hair_by_style.end())
                {
                    AgentHairOption def_opt = it->second;
                    finalize_hair_option(def_opt, true);
                    gc.hair_styles.push_back(std::move(def_opt));
                }
            }
            for (auto& [style, opt] : hair_by_style)
            {
                if (style == default_hair_style)
                    continue;
                AgentHairOption copy = opt;
                finalize_hair_option(copy, false);
                gc.hair_styles.push_back(std::move(copy));
            }
            gc.hair_styles.push_back(AgentHairOption{
                .style_code = "NONE",
                .hair_skm = {},
                .hat_hair_skm = {},
                .color_tdx_stems = {},
            });

            // Eye colors: default gender eye first, then shared _EYE-_PLA_*.
            if (!default_eye_tdx.empty() && has_tdx(default_eye_tdx))
                gc.eye_tdx_stems.push_back(default_eye_tdx);
            for (const std::string& tdx : all_tdxs)
            {
                if (tdx.starts_with("_EYE-_PLA_") && tdx != default_eye_tdx)
                    gc.eye_tdx_stems.push_back(tdx);
            }

            // Beards (present on genders carrying a BEAR part in base SKL).
            if (has_beard_part)
            {
                if (has_tdx("_BEAR_BLA_NONE0"))
                    gc.beard_tdx_stems.emplace_back("_BEAR_BLA_NONE0");
                else
                    gc.beard_tdx_stems.emplace_back();
                const std::string g_bear_prefix = std::string(1U, g_char) + "BEAR_";
                for (const std::string& tdx : all_tdxs)
                {
                    if ((tdx.starts_with("_BEAR_") || tdx.starts_with(g_bear_prefix)) &&
                        tdx != "_BEAR_BLA_NONE0")
                    {
                        gc.beard_tdx_stems.push_back(tdx);
                    }
                }
            }

            // Makeup / scars / facepaint (_MAKE_* + <G>MAKE_*).
            if (has_tdx("_MAKE_BLA_NONE0"))
                gc.makeup_tdx_stems.emplace_back("_MAKE_BLA_NONE0");
            else
                gc.makeup_tdx_stems.emplace_back();
            const std::string g_make_prefix = std::string(1U, g_char) + "MAKE_";
            for (const std::string& tdx : all_tdxs)
            {
                if (tdx.starts_with("_MAKE_") && tdx != "_MAKE_BLA_NONE0")
                    gc.makeup_tdx_stems.push_back(tdx);
            }
            for (const std::string& tdx : all_tdxs)
            {
                if (tdx.starts_with(g_make_prefix))
                    gc.makeup_tdx_stems.push_back(tdx);
            }

            // Modular headgear, eyewear, and outfit slots.
            gc.hats = BuildCustomizationSlotOptions(
                g_char, "HAT-", all_skms, all_tdxs, true, {}, {});
            gc.eyewear = BuildCustomizationSlotOptions(
                g_char, "GLAS", all_skms, all_tdxs, true, {}, {});
            gc.shirts = BuildCustomizationSlotOptions(
                g_char, "SHIR", all_skms, all_tdxs, false, default_shirt_skm, default_shirt_tdx);
            gc.vests = BuildCustomizationSlotOptions(
                g_char, "VEST", all_skms, all_tdxs, true, {}, {});
            gc.pants = BuildCustomizationSlotOptions(
                g_char, "LEGS", all_skms, all_tdxs, false, default_pants_skm, default_pants_tdx);
            gc.boots = BuildCustomizationSlotOptions(
                g_char, "BOOT", all_skms, all_tdxs, false, default_boots_skm, default_boots_tdx);
        }

        if (!any_gender_present)
            return AgentCustomizationCatalog{};

        if (impl_->files.Contains(kManSortPath))
        {
            if (const auto bytes = impl_->files.Read(kManSortPath, kMaxFrontEndTextAssetBytes))
            {
                const std::string_view text(
                    reinterpret_cast<const char*>(bytes->data()), bytes->size());
                catalog.camera_presets = ParseManSortCameraPresets(text);
            }
        }
        if (impl_->files.Contains(kManLightPath))
        {
            if (const auto bytes = impl_->files.Read(kManLightPath, kMaxFrontEndTextAssetBytes))
            {
                const std::string_view text(
                    reinterpret_cast<const char*>(bytes->data()), bytes->size());
                catalog.studio_lighting = ParseManLightStudioLighting(text);
            }
        }

        catalog.available = true;
        return catalog;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "allocation failed while discovering agent customization catalog"));
    }
}

std::expected<LoadedSkinnedActorBundle, GameDataError> GameDataService::LoadCustomAgentBundle(
    const std::string_view level_code,
    const AgentAppearanceSpec& spec,
    const ActorClipSource clips,
    const AgentCustomizationCatalog* const cached_catalog) const
{
    if (!impl_)
    {
        return std::unexpected(Error(GameDataErrorCode::ForeignService,
            "game-data service has no mounted source"));
    }
    const auto normalized_level = NormalizeLevelCode(level_code);
    if (!normalized_level)
        return std::unexpected(normalized_level.error());

    std::optional<AgentCustomizationCatalog> local_catalog;
    const AgentCustomizationCatalog* catalog = cached_catalog;
    if (catalog == nullptr)
    {
        auto discovered = DiscoverAgentCustomizationCatalog();
        if (!discovered)
            return std::unexpected(discovered.error());
        local_catalog.emplace(std::move(*discovered));
        catalog = &*local_catalog;
    }

    if (!catalog->available)
    {
        return LoadSkinnedActorBundle(
            *normalized_level, {},
            PackAgentVariant(spec.gender == AgentGender::Female ? 1U : 0U, spec.face_index),
            clips);
    }

    const AgentAppearanceSpec norm = NormalizeAgentAppearance(spec, *catalog);
    const std::size_t g_idx = (norm.gender == AgentGender::Female) ? 1U : 0U;
    const AgentGenderCatalog& gc = catalog->genders[g_idx];
    if (gc.base_skl_stem.empty())
    {
        return LoadSkinnedActorBundle(
            *normalized_level, {},
            PackAgentVariant(norm.gender == AgentGender::Female ? 1U : 0U, norm.face_index),
            clips);
    }

    CustomAgentAssemblyOverrides overrides{};
    overrides.spec = norm;

    const auto body_idx = static_cast<std::size_t>(norm.body_shape);
    if (body_idx < catalog->body_shape_bon_stems.size())
        overrides.bon_stem = catalog->body_shape_bon_stems[body_idx];

    if (norm.skin_tone < gc.face_tdx_by_tone.size())
    {
        const auto& tone_faces = gc.face_tdx_by_tone[norm.skin_tone];
        if (norm.face_index < tone_faces.size())
            overrides.face_tdx_stem = tone_faces[norm.face_index];
        overrides.neck_tdx_stem = gc.neck_tdx_by_tone[norm.skin_tone];
        overrides.hand_tdx_stem = gc.hand_tdx_by_tone[norm.skin_tone];
    }

    const bool has_hat = norm.hat_index > 0U && norm.hat_index < gc.hats.size() &&
                         !gc.hats[norm.hat_index].skm_stem.empty();
    if (has_hat)
    {
        overrides.hat_skm_stem = gc.hats[norm.hat_index].skm_stem;
        overrides.hat_tdx_stem = gc.hats[norm.hat_index].tdx_stem;
    }

    if (norm.eyewear_index > 0U && norm.eyewear_index < gc.eyewear.size() &&
        !gc.eyewear[norm.eyewear_index].skm_stem.empty())
    {
        overrides.eyewear_skm_stem = gc.eyewear[norm.eyewear_index].skm_stem;
        overrides.eyewear_tdx_stem = gc.eyewear[norm.eyewear_index].tdx_stem;
    }

    if (norm.hair_style < gc.hair_styles.size())
    {
        const AgentHairOption& hopt = gc.hair_styles[norm.hair_style];
        if (hopt.hair_skm.empty() && hopt.hat_hair_skm.empty())
        {
            overrides.omit_hair = true;
        }
        else
        {
            overrides.hair_skm_stem =
                (has_hat && !hopt.hat_hair_skm.empty())
                    ? hopt.hat_hair_skm
                    : (!hopt.hair_skm.empty() ? hopt.hair_skm : hopt.hat_hair_skm);
            if (norm.hair_color < hopt.color_tdx_stems.size())
                overrides.hair_tdx_stem = hopt.color_tdx_stems[norm.hair_color];
        }
    }

    if (norm.eye_color < gc.eye_tdx_stems.size())
        overrides.eye_tdx_stem = gc.eye_tdx_stems[norm.eye_color];

    if (norm.beard_index < gc.beard_tdx_stems.size())
    {
        if (gc.beard_tdx_stems[norm.beard_index].empty())
            overrides.omit_beard = true;
        else
            overrides.beard_tdx_stem = gc.beard_tdx_stems[norm.beard_index];
    }

    if (norm.makeup_index > 0U && norm.makeup_index < gc.makeup_tdx_stems.size())
    {
        const std::string& mstem = gc.makeup_tdx_stems[norm.makeup_index];
        if (!mstem.empty() && mstem.find("_NONE") == std::string::npos)
            overrides.makeup_tdx_stem = mstem;
    }

    if (norm.shirt_index < gc.shirts.size() && !gc.shirts[norm.shirt_index].skm_stem.empty())
    {
        overrides.shirt_skm_stem = gc.shirts[norm.shirt_index].skm_stem;
        overrides.shirt_tdx_stem = gc.shirts[norm.shirt_index].tdx_stem;
    }

    if (norm.vest_index > 0U && norm.vest_index < gc.vests.size() &&
        !gc.vests[norm.vest_index].skm_stem.empty())
    {
        overrides.vest_skm_stem = gc.vests[norm.vest_index].skm_stem;
        overrides.vest_tdx_stem = gc.vests[norm.vest_index].tdx_stem;
    }

    if (norm.pants_index < gc.pants.size() && !gc.pants[norm.pants_index].skm_stem.empty())
    {
        overrides.pants_skm_stem = gc.pants[norm.pants_index].skm_stem;
        overrides.pants_tdx_stem = gc.pants[norm.pants_index].tdx_stem;
    }

    if (norm.boots_index < gc.boots.size() && !gc.boots[norm.boots_index].skm_stem.empty())
    {
        overrides.boots_skm_stem = gc.boots[norm.boots_index].skm_stem;
        overrides.boots_tdx_stem = gc.boots[norm.boots_index].tdx_stem;
    }

    return impl_->LoadActorFromScopes(
        *normalized_level, {}, 0U, gc.base_skl_stem, clips, &overrides);
}

std::expected<LevelBriefingMetadata, GameDataError>
GameDataService::LoadLevelBriefingMetadata(const std::string_view level_code) const
{
    if (!impl_)
    {
        return std::unexpected(Error(GameDataErrorCode::ForeignService,
            "game-data service has no mounted source"));
    }
    const auto normalized_level = NormalizeLevelCode(level_code);
    if (!normalized_level)
        return std::unexpected(normalized_level.error());

    LevelBriefingMetadata metadata{};
    metadata.level_code = *normalized_level;

    try
    {
        const std::string strings_path = "GAMEDATA/" + *normalized_level + "/STRINGS.DAT";
        if (!impl_->files.Contains(strings_path))
            return metadata;

        const std::uint64_t max_bytes = std::min<std::uint64_t>(
            retail::kRetailStringTableMaximumInputBytes,
            impl_->config.decode_limits.maximum_input_bytes);
        const auto raw_bytes = impl_->files.Read(strings_path, max_bytes);
        if (!raw_bytes)
        {
            return std::unexpected(Error(GameDataErrorCode::ReadFailed,
                "level string table could not be read"));
        }

        const auto table = retail::ParseRetailStringTable(*raw_bytes, impl_->config.decode_limits);
        if (!table)
            return std::unexpected(DecodeFailure("level string table decode failed", table.error()));

        if (const auto* entry = table->Find("level_name"))
            metadata.level_name = SanitizeCp1252TextForUi(entry->value, false);
        if (const auto* entry = table->Find("level_techname1"))
            metadata.location_line = SanitizeCp1252TextForUi(entry->value, false);
        if (const auto* entry = table->Find("level_techname2"))
            metadata.sublocation_line = SanitizeCp1252TextForUi(entry->value, false);
        if (const auto* entry = table->Find("level_briefing"))
            metadata.briefing_text = SanitizeCp1252TextForUi(entry->value, true);
        metadata.from_strings_dat = true;
        return metadata;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "allocation failed while loading level briefing metadata"));
    }
}

std::expected<std::vector<LoadedWeaponDatabaseEntry>, GameDataError>
GameDataService::LoadWeaponsDatabase() const
{
    if (!impl_)
    {
        return std::unexpected(Error(GameDataErrorCode::ForeignService,
            "game-data service has no mounted source"));
    }

    try
    {
        if (!impl_->files.Contains(kWeaponsDatabaseGamePath))
            return std::vector<LoadedWeaponDatabaseEntry>{};

        constexpr std::uint64_t kMaxWdbBytes =
            kWeaponsDatabaseHeaderBytes +
            static_cast<std::uint64_t>(kWeaponsDatabaseMaximumRecords) *
                kWeaponsDatabaseRecordBytes;
        const std::uint64_t read_limit = std::min<std::uint64_t>(
            kMaxWdbBytes, impl_->config.decode_limits.maximum_input_bytes);
        const auto wdb_bytes = impl_->files.Read(kWeaponsDatabaseGamePath, read_limit);
        if (!wdb_bytes)
        {
            return std::unexpected(Error(GameDataErrorCode::ReadFailed,
                "weapons database could not be read"));
        }

        auto parsed = ParseWeaponsDatabase(*wdb_bytes, impl_->config.decode_limits);
        if (!parsed)
            return std::unexpected(DecodeFailure("weapons database decode failed", parsed.error()));

        // Resolve human-friendly display names against COMMON/STRINGS.DAT when available.
        if (!parsed->empty() && impl_->files.Contains(kStringTableGamePath))
        {
            const std::uint64_t max_str_bytes = std::min<std::uint64_t>(
                retail::kRetailStringTableMaximumInputBytes,
                impl_->config.decode_limits.maximum_input_bytes);
            if (const auto str_bytes = impl_->files.Read(kStringTableGamePath, max_str_bytes))
            {
                if (const auto table =
                        retail::ParseRetailStringTable(*str_bytes, impl_->config.decode_limits))
                {
                    for (std::size_t i = 0U; i < parsed->size(); ++i)
                    {
                        const std::span<const std::byte> key_field = std::span<const std::byte>(
                            *wdb_bytes).subspan(
                            kWeaponsDatabaseHeaderBytes + i * kWeaponsDatabaseRecordBytes + 128U,
                            16U);
                        std::size_t key_len = 0U;
                        while (key_len < key_field.size() && key_field[key_len] != std::byte{0})
                            ++key_len;
                        if (key_len == 0U)
                            continue;
                        const std::string_view key_view(
                            reinterpret_cast<const char*>(key_field.data()), key_len);
                        if (const auto* localized = table->Find(key_view))
                        {
                            std::string clean = SanitizeCp1252TextForUi(localized->value, false);
                            if (!clean.empty())
                                (*parsed)[i].display_name = std::move(clean);
                        }
                    }
                }
            }
        }

        return std::move(*parsed);
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "allocation failed while loading weapons database"));
    }
}

std::expected<std::optional<asset::MonoPcm16IR>, GameDataError>
GameDataService::LoadLevelNamedSoundBankCue(
    const std::string_view level_code, const std::string_view cue_name) const
{
    if (!impl_)
    {
        return std::unexpected(Error(GameDataErrorCode::ForeignService,
            "game-data service has no mounted source"));
    }
    const auto normalized_level = NormalizeLevelCode(level_code);
    if (!normalized_level)
        return std::unexpected(normalized_level.error());

    std::string_view trimmed = cue_name;
    while (!trimmed.empty() && (trimmed.front() == ' ' || trimmed.front() == '\t'))
        trimmed.remove_prefix(1U);
    while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t'))
        trimmed.remove_suffix(1U);
    if (trimmed.empty() || trimmed.size() > 64U)
        return std::optional<asset::MonoPcm16IR>{std::nullopt};

    constexpr std::uint64_t kMaxMemberReadBytes = 16ULL * 1024ULL * 1024ULL;
    constexpr std::size_t kMaxScannedBanks = 24U;

    try
    {
        const std::string upper_cue = BnkToUpperAscii(trimmed);
        const bool allow_vox =
            upper_cue.starts_with("V_") || upper_cue.starts_with("VOX_");

        const std::vector<ScopedBnkRef> bnk_refs =
            DiscoverScopedSoundBanks(impl_->files, *normalized_level);
        if (bnk_refs.empty())
            return std::optional<asset::MonoPcm16IR>{std::nullopt};

        const asset::DecodeLimits decode_limits = impl_->config.decode_limits;
        std::size_t scanned_banks = 0U;
        for (const ScopedBnkRef& ref : bnk_refs)
        {
            if (scanned_banks >= kMaxScannedBanks)
                break;
            if (!allow_vox && ref.role == BnkBankRole::Vox)
                continue;
            if (ref.size < retail::kBnkMinimumBytes || ref.size > kMaxMemberReadBytes)
                continue;

            std::vector<std::byte> buf(static_cast<std::size_t>(ref.size));
            if (!impl_->files.ReadRange(ref.vfs_path, ref.offset, buf))
                continue;
            ++scanned_banks;

            const auto named_cues = retail::InspectBnkNamedCues(buf, decode_limits);
            if (!named_cues || named_cues->empty())
                continue;

            for (const retail::BnkNamedCueEntry& entry : *named_cues)
            {
                if (BnkToUpperAscii(entry.name) != upper_cue)
                    continue;
                auto decoded = retail::DecodeBnkNamedCue(buf, entry, 22050U, decode_limits);
                if (!decoded || decoded->sample_rate_hz == 0U || decoded->samples.empty())
                    continue;
                if (PeakAbsPcm16(*decoded) < retail::kBnkMinimumClipPeakSample)
                    continue;
                return std::optional<asset::MonoPcm16IR>{std::move(*decoded)};
            }
        }
        return std::optional<asset::MonoPcm16IR>{std::nullopt};
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(Error(GameDataErrorCode::ReadFailed,
            "allocation failed while loading named sound bank cue"));
    }
}
} // namespace omega::content
