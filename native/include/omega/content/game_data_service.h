#pragma once

#include "omega/asset/audio_ir.h"
#include "omega/asset/cooked_asset_container.h"
#include "omega/asset/decode.h"
#include "omega/asset/level_content_ir.h"
#include "omega/asset/level_ir.h"
#include "omega/asset/level_material_catalogs_ir.h"
#include "omega/asset/level_spatial_ir.h"
#include "omega/asset/material_catalog_ir.h"
#include "omega/asset/model_ir.h"
#include "omega/asset/opening_movie_source.h"
#include "omega/asset/source_locator.h"
#include "omega/asset/texture_storage_ir.h"
#include "omega/content/agent_appearance.h"
#include "omega/content/front_end_screen_bundle.h"
#include "omega/content/level_render_bridge.h"
#include "omega/content/model_member_source.h"
#include "omega/content/player_clip_roles.h"
#include "omega/retail/pop_game_objects_decoder.h"
#include "omega/retail/sub_script_decoder.h"
#include "omega/retail/vum_visual_geometry_decoder.h"

#include <array>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace omega::content
{
class LevelTextureStore;
struct GameDataServiceTestAccess;

enum class RetailBuild
{
    NtscUScus97264,
};

[[nodiscard]] std::string_view RetailBuildName(RetailBuild build) noexcept;

struct GameDataIdentity
{
    RetailBuild build = RetailBuild::NtscUScus97264;
    std::string boot_executable;
};

struct AvailableLevelInfo
{
    std::string level_code;
    bool is_known_retail_level = false;
    bool has_pop = false;
    bool has_data_hog = false;
    bool has_tex_hog = false;
    bool has_maptex_hog = false;

    [[nodiscard]] bool is_complete() const noexcept
    {
        return has_pop && has_data_hog && has_tex_hog && has_maptex_hog;
    }
    [[nodiscard]] bool operator==(const AvailableLevelInfo&) const = default;
};

struct OpeningMovieMemberInfo
{
    std::string member_name;
    std::uint64_t byte_size = 0U;

    [[nodiscard]] bool operator==(const OpeningMovieMemberInfo&) const = default;
};

// PROVISIONAL / EXPERIMENTAL: Per-terrain-cell visual geometry decoded from VUM VIF batches.
// Carries no proven retail rendering parity and remains outside the canonical omega::asset IR.
struct LevelVisualGeometryIR
{
    std::vector<retail::VumVisualGeometryIR> terrain_cells;

    [[nodiscard]] bool operator==(const LevelVisualGeometryIR&) const = default;
};

// PROVISIONAL / EXPERIMENTAL: Bounded fail-soft diagnostic result from
// GameDataService::LoadLevelVisualGeometryDiagnostic. Carries zero retail rendering parity
// claims and remains outside the canonical omega::asset IR.
struct LevelVisualGeometryDiagnosticReport
{
    // Decoded provisional cell geometries in manifest order for cells that
    // succeeded within budget (one entry per decoded cell, preserving cell index).
    LevelVisualGeometryIR geometry;
    std::vector<std::uint32_t> decoded_cell_indices;
    std::uint32_t total_manifest_cells = 0U;
    std::uint32_t cells_attempted = 0U;
    std::uint32_t decoded_cells = 0U;
    std::uint32_t unsupported_variant_cells = 0U;
    std::uint32_t malformed_cells = 0U;
    std::uint32_t limit_skipped_cells = 0U;
    bool truncated_by_budget = false;

    [[nodiscard]] bool operator==(const LevelVisualGeometryDiagnosticReport&) const = default;
};

struct LevelObjectMeshEntry
{
    std::string vum_name;
    retail::VumVisualGeometryIR geometry;
    asset::MaterialCatalogIR material_catalog;

    bool operator==(const LevelObjectMeshEntry&) const = default;
};

struct LevelObjectTextureEntry
{
    std::string tdx_name;
    asset::TextureStorageIR texture;

    bool operator==(const LevelObjectTextureEntry&) const = default;
};

// PROVISIONAL / EXPERIMENTAL: Bounded nested OBJECTS.HOG visual meshes and textures
// decoded from GAMEDATA/<CODE>/OBJECTS.HOG -> nested .HOG -> (.VUM, .TDX). Returns an
// empty bundle cleanly when OBJECTS.HOG is absent. Carries zero retail rendering parity claims.
struct LevelObjectsBundleIR
{
    std::vector<LevelObjectMeshEntry> meshes;
    std::vector<LevelObjectTextureEntry> textures;
    std::uint32_t nested_hog_count = 0U;
    std::uint32_t skipped_vum_count = 0U;
    std::uint32_t skipped_tdx_count = 0U;

    bool operator==(const LevelObjectsBundleIR&) const = default;
};

inline constexpr std::size_t kDefaultMaximumLevelAudioClips = 32U;
inline constexpr std::size_t kHardMaximumLevelAudioClips = 512U;

struct LevelAudioClipEntry
{
    std::string normalized_member_name;
    asset::MonoPcm16IR pcm;

    [[nodiscard]] bool operator==(const LevelAudioClipEntry&) const = default;
};

struct LevelAudioCatalogIR
{
    std::vector<LevelAudioClipEntry> clips;
    bool truncated_by_max_clips = false;

    [[nodiscard]] bool operator==(const LevelAudioCatalogIR&) const = default;
};

// Ordered, immutable references to one mounted level. No encoded data,
// decoder state or PCM is retained. Only the owning service can resolve them.
class LevelAudioIndex final
{
public:
    [[nodiscard]] std::size_t size() const noexcept { return clips_.size(); }
    [[nodiscard]] bool truncated() const noexcept { return truncated_; }

private:
    friend class GameDataService;
    struct Clip
    {
        std::string path;
        std::uint64_t offset;
        std::uint64_t bytes;
        std::uint32_t depth;
    };
    std::weak_ptr<const void> source_;
    std::vector<Clip> clips_;
    bool truncated_ = false;
};

// Owned viewer candidates. Examined/eligible/truncated describe only the last
// successful window. Decoded also includes successful decodes in a later
// window that failed. The two totals never count a clip twice.
struct LevelAudioCues
{
    std::vector<asset::MonoPcm16IR> clips;
    std::uint32_t examined = 0;
    std::uint32_t eligible = 0;
    std::uint32_t decoded = 0;
    bool truncated = false;
    bool read_failed = false;
};

// Owned combat, UI, environment, and NPC vocal cues resolved by SBlk v3 cue name from mounted
// .BNK sound banks (with raw non-VOX fallback when banks carry no SBlk v3 name table).
// Vocal cues (V_* / VOX.BNK) are strictly isolated to npc_death_clip and npc_hit_clip.
struct LevelCombatAudioBankCues
{
    std::optional<asset::MonoPcm16IR> primary_fire_clip;
    std::optional<asset::MonoPcm16IR> sidearm_fire_clip;
    std::optional<asset::MonoPcm16IR> reload_clip;
    std::optional<asset::MonoPcm16IR> dry_fire_clip;
    std::optional<asset::MonoPcm16IR> hit_clip;
    std::optional<asset::MonoPcm16IR> footstep_clip;
    std::optional<asset::MonoPcm16IR> ui_select_clip;
    std::optional<asset::MonoPcm16IR> objective_clip;
    std::optional<asset::MonoPcm16IR> alert_clip;
    std::optional<asset::MonoPcm16IR> explosion_clip;
    std::optional<asset::MonoPcm16IR> npc_death_clip;
    std::optional<asset::MonoPcm16IR> npc_hit_clip;

    std::string primary_fire_cue_name;
    std::string sidearm_fire_cue_name;
    bool matched_named_cue = false;

    [[nodiscard]] bool operator==(const LevelCombatAudioBankCues&) const = default;
};

struct LoadedActorPartRange
{
    std::size_t first_index = 0U;
    std::size_t index_count = 0U;
    std::size_t texture_index = static_cast<std::size_t>(-1);

    [[nodiscard]] constexpr bool operator==(const LoadedActorPartRange&) const noexcept = default;
};

// Only the creation turntable requests a dedicated menu idle.
enum class ActorClipSource : std::uint8_t
{
    Gameplay,
    CreationPreview,
};

// Owned skinned/animated actor bundle decoded dynamically from mounted retail archives
// (.SKL -> .SKEL/.BON/.SKM/.TDX + bounded .SKA animation clips). Provisional diagnostic
// reconstruction; makes zero retail gameplay or rendering parity claims.
struct LoadedSkinnedActorBundle
{
    asset::ModelIR model;
    std::vector<asset::CookedAnimationClipIR> clips;
    std::optional<OwnedRgba8Texture> texture;
    std::vector<std::array<float, 2>> part_uvs;
    std::vector<LoadedActorPartRange> part_ranges;
    std::vector<OwnedRgba8Texture> part_textures;
    std::size_t decoded_part_count = 0U;
    std::size_t total_triangles = 0U;
    bool has_skeleton = false;
    std::vector<asset::Float3IR> part_normals;
    // Only an unshared, matching hair binding on a complete creation preset.
    std::optional<std::size_t> creation_hair_slot;
    PlayerClipSlots player_clips{};
};

enum class WeaponMeshArchetype : std::uint8_t
{
    Unknown = 0U,
    Carbine = 1U,
    Smg = 2U,
    Marksman = 3U,
    Sidearm = 4U,
    Gadget = 5U,
};

[[nodiscard]] constexpr WeaponMeshArchetype ClassifyWeaponArchetypeFromBarrelSpan(
    const float barrel_span) noexcept
{
    if (!(barrel_span >= 0.0F) || barrel_span > 1.0e6F)
        return WeaponMeshArchetype::Unknown;
    if (barrel_span < 1.85F)
        return WeaponMeshArchetype::Sidearm;
    if (barrel_span < 2.28F)
        return WeaponMeshArchetype::Smg;
    if (barrel_span <= 2.65F)
        return WeaponMeshArchetype::Carbine;
    return WeaponMeshArchetype::Marksman;
}

enum class RetailUiScreenKey : std::uint8_t
{
    CommandCenter,
    InGameBaseShell,
    InGamePauseMenu,
    MissionSummary,
    OptionsMenu,
    AgentMenu,
    ShellModal,
    MpJoinLobby,
    Briefing,
    Dossiers,
    EquipSetup,
    EquipModify,
    OptionsAdvanced,
    Medals,
    Ranks,
    Stats,
};

struct RetailArcadeHudBundle
{
    asset::FrontendWidgetDocumentIR widgets;
    asset::FrontendVisualDocumentIR visuals;
    FrontEndScreenBundle::TextureMap textures;

    [[nodiscard]] const FrontEndTextureBinding* FindTexture(
        const std::string_view member) const noexcept
    {
        for (const auto& [normalized_member, texture] : textures)
        {
            if (detail::FrontEndAsciiCaseEqual(normalized_member, member))
                return &texture;
            const std::size_t dot = normalized_member.rfind('.');
            if (dot != std::string::npos &&
                detail::FrontEndAsciiCaseEqual(
                    std::string_view(normalized_member).substr(0U, dot), member))
            {
                return &texture;
            }
        }
        return nullptr;
    }
};

// Owned compact handheld weapon/equipment visual mesh decoded from a non-humanoid standalone .SKM
// or .GUN-referenced .SKL (with optional matching .TDX texture) in mounted level or shared
// archives. Provisional diagnostic reconstruction; makes zero retail gameplay or rendering parity
// claims.
struct LoadedWeaponMesh
{
    asset::ModelIR model;
    std::vector<std::array<float, 2>> uvs;
    std::optional<OwnedRgba8Texture> texture;
    std::string stem;
    std::vector<asset::Float3IR> normals;
    WeaponMeshArchetype archetype = WeaponMeshArchetype::Unknown;
    bool standalone_exact_rig = false;
};

inline constexpr std::uint32_t kMaxAgentBodyVariants = 12U;
inline constexpr std::uint32_t kMaxAgentHeadVariants = 12U;

[[nodiscard]] constexpr std::uint32_t PackAgentVariant(
    const std::uint32_t body_index, const std::uint32_t head_index) noexcept
{
    return ((head_index & 0xFFU) << 8U) | (body_index & 0xFFU);
}

[[nodiscard]] constexpr std::uint32_t UnpackAgentBodyVariant(
    const std::uint32_t packed_variant) noexcept
{
    return packed_variant & 0xFFU;
}

[[nodiscard]] constexpr std::uint32_t UnpackAgentHeadVariant(
    const std::uint32_t packed_variant) noexcept
{
    return (packed_variant >> 8U) & 0xFFU;
}

struct LoadedWeaponCurve
{
    std::string stem;
    float barrel_span = 0.0F;
    std::uint16_t magazine_capacity = 30U;
    std::uint16_t max_reserve_ammo = 240U;
    float base_damage = 22.0F;
    float fire_interval_seconds = 0.14F;
    float spread_radians = 0.014F;
    float effective_range = 360.0F;
    bool is_sidearm = false;
    WeaponMeshArchetype archetype = WeaponMeshArchetype::Unknown;
    float recoil_kick_radians = 0.0F;
    float reload_duration_seconds = 1.60F;

    [[nodiscard]] bool operator==(const LoadedWeaponCurve&) const = default;
};

// Owned localized level briefing fields decoded dynamically from GAMEDATA/<LEVEL>/STRINGS.DAT.
struct LevelBriefingMetadata
{
    std::string level_code;
    std::string level_name;
    std::string location_line;
    std::string sublocation_line;
    std::string briefing_text;
    bool from_strings_dat = false;

    [[nodiscard]] bool operator==(const LevelBriefingMetadata&) const = default;
};

// Owned weapon database record decoded dynamically from GAMEDATA/COMMON/WEAPONS.WDB.
struct LoadedWeaponDatabaseEntry
{
    std::uint16_t record_index = 0U;
    std::string model_skl;
    std::string fire_sound_cue;
    std::string reload_sound_cue;
    std::string display_name;
    std::uint32_t category_id = 0U;
    std::uint32_t damage = 0U;
    std::uint32_t effective_range = 0U;
    std::uint32_t max_range = 0U;
    std::uint32_t magazine_capacity = 0U;
    std::uint32_t reserve_magazines = 0U;
    float fire_rate_param = 0.0F;
    float reload_duration_seconds = 0.0F;
    WeaponMeshArchetype archetype = WeaponMeshArchetype::Unknown;
    bool is_sidearm = false;

    [[nodiscard]] bool operator==(const LoadedWeaponDatabaseEntry&) const = default;
};

// [any worker thread; stateless/reentrant] Parses a binary WEAPONS.WDB payload
// (16-byte header: version == 4, count <= 1024; followed by count * 320-byte fixed records)
// into owned LoadedWeaponDatabaseEntry items. Fails closed on truncation, trailing bytes,
// unsupported version, oversized count, non-finite floats, or DecodeLimits breaches.
[[nodiscard]] asset::DecodeResult<std::vector<LoadedWeaponDatabaseEntry>> ParseWeaponsDatabase(
    std::span<const std::byte> bytes, asset::DecodeLimits limits = {});

// A duration filter for diagnostic playback. It assigns no event identity.
[[nodiscard]] bool IsShortLevelAudioCue(const asset::MonoPcm16IR& clip) noexcept;

enum class GameDataErrorCode
{
    InvalidConfiguration,
    ForeignService,
    MountFailed,
    MissingRequiredFile,
    UnsupportedBuild,
    InvalidLevelCode,
    ReadFailed,
    MalformedArchive,
    DecodeFailed,
};

[[nodiscard]] std::string_view GameDataErrorCodeName(GameDataErrorCode code) noexcept;

struct GameDataError
{
    GameDataErrorCode code = GameDataErrorCode::InvalidConfiguration;
    // Never contains an owner-supplied host filesystem path or a lower-level VFS diagnostic.
    // Validated project-relative identifiers may be named where they are needed for recovery.
    std::string message;
    std::optional<asset::DecodeError> decode_error;
};

struct GameDataServiceConfig
{
    // Owner-supplied extracted-data directory or regular .iso image. The source remains outside
    // project storage and is mounted read-only.
    std::filesystem::path root;
    // Bound archive input/copy workspace independently from semantic DecodeLimits scratch.
    std::uint64_t maximum_system_config_bytes = 4096;
    std::uint64_t maximum_pop_bytes = 64ULL * 1024ULL * 1024ULL;
    std::uint64_t maximum_data_hog_bytes = 64ULL * 1024ULL * 1024ULL;
    std::uint64_t maximum_nested_hog_bytes = 64ULL * 1024ULL * 1024ULL;
    // Whole-level spatial/material composition is corpus-confirmed at 72 MiB of cumulative input;
    // standalone asset decoders retain their narrower 64 MiB default.
    asset::DecodeLimits decode_limits{.maximum_input_bytes = 72ULL * 1024ULL * 1024ULL};
    // One front-end screen composes many independently bounded indexed images. Its aggregate
    // operation count is therefore larger than a standalone texture decoder's default even though
    // retained output remains smaller. Callers may tighten every field; the service also applies
    // equal or narrower fixed ceilings before any read or decode.
    asset::DecodeLimits front_end_decode_limits{
        .maximum_input_bytes = 64ULL * 1024ULL * 1024ULL,
        .maximum_output_bytes = 128ULL * 1024ULL * 1024ULL,
        .maximum_scratch_bytes = 128ULL * 1024ULL * 1024ULL,
        .maximum_items = 64ULL * 1024ULL * 1024ULL,
        .maximum_string_bytes = 4096U,
        .maximum_nesting_depth = 16U,
    };
};

// Non-hot-reloadable game-data service. OmegaApp is the sole owner; future AssetService instances
// receive a non-owning reference. The mounted VFS is immutable after Open(), so concurrent level
// bootstrap reads do not mutate shared state.
class GameDataService final
{
public:
    // [game thread] Validates and freezes one owner-supplied NTSC-U retail directory or ISO9660
    // image. Failure diagnostics never interpolate the source or lower-level host details.
    [[nodiscard]] static std::expected<GameDataService, GameDataError> Open(
        GameDataServiceConfig config);

    // [game thread, with no concurrent readers; destruction after all readers have joined]
    ~GameDataService();
    GameDataService(GameDataService&&) noexcept;
    GameDataService& operator=(GameDataService&&) noexcept;
    GameDataService(const GameDataService&) = delete;
    GameDataService& operator=(const GameDataService&) = delete;

    // [any thread after Open(); immutable]
    [[nodiscard]] const GameDataIdentity& identity() const noexcept;

    // [any worker thread after Open(); thread-safe] Enumerates normalized level directories under
    // GAMEDATA/ that contain at least one canonical level file (DATA.POP, DATA.HOG, TEX.HOG, or
    // MAPTEX.HOG), sorted ascending by level_code. Works identically on extracted directories and
    // mounted ISO9660 images.
    [[nodiscard]] std::expected<std::vector<AvailableLevelInfo>, GameDataError>
    ListAvailableLevels() const;

    // [any worker thread after Open(); reentrant] Passive model-container
    // counts for one mounted level. Returns no member names or payloads.
    // Both inventory methods use format-specific string ceilings at the
    // generic default, including the 5155-byte SKAS envelope. A non-default
    // string limit tightens those ceilings. Read and archive caps also apply.
    [[nodiscard]] std::expected<MountedModelInventory, GameDataError>
    InspectLevelModels(std::string_view level_code) const;

    // [any worker thread after Open(); reentrant, immutable] Inspects only the fixed
    // GAMEDATA/COMMON scope. MissingRequiredFile means no indexed files below that
    // scope; non-model files establish availability even when model counts are zero.
    // Returns scalar-owned counts by value; no names, payloads or ownership transfers.
    [[nodiscard]] std::expected<MountedModelInventory, GameDataError>
    InspectCommonModels() const;

    // [any worker thread after Open; reentrant] Fixed whole-source scope.
    // Small cohorts return an empty success rather than partial statistics.
    [[nodiscard]] ModelNameResult InspectModelNameCoverage() const;

    // [any worker thread after Open; reentrant] Fixed model stream check.
    // No commands are executed and no member details survive in the result.
    [[nodiscard]] ModelStreamResult InspectModelStreamCoverage() const;

    // [any worker thread after Open; reentrant] Anonymous fixed-scope
    // counts only. See docs/Model-Array-Coverage.md.
    [[nodiscard]] ModelArrayResult InspectModelArrayCoverage() const;

    // [any worker thread after Open(); thread-safe] Lists normalized member names and byte sizes
    // from the mounted opening-movie archive without materializing the archive payload.
    [[nodiscard]] std::expected<std::vector<OpeningMovieMemberInfo>, GameDataError>
    ListOpeningMovieMembers() const;

    // [game/main thread after Open(); no concurrent mutation] Resolves exactly one explicitly
    // selected member from the fixed opening-movie archive. The returned move-only value owns only
    // bounded bytes; neither it nor any failure diagnostic retains a path or member name.
    [[nodiscard]] std::expected<asset::OpeningMovieSource, GameDataError>
    LoadOpeningMovieSource(std::string_view member_name) const;

    // [any worker thread after Open(); thread-safe] Resolves one fixed canonical
    // retail front-end route and returns only fully owned decoded presentation
    // data. Every texture, font, atlas, and localized string table is derived
    // from references in that route; a missing or unsupported dependency fails
    // the entire operation without a fabricated fallback.
    [[nodiscard]] std::expected<FrontEndScreenBundle, GameDataError>
    LoadFrontEndScreen(FrontEndScreenKey key) const;

    // [any worker thread after Open(); thread-safe] Resolves extended UI
    // screen bundles from GAMEDATA/FRONTEND/NTSC.HOG (CMDCENTR, GAME, INGAMENU,
    // SUMMARY, GAMEOPT, AGENTOPN, SHELL, JOINMIS, BRIEFING, DOSSIERS, EQSETUP,
    // EQMODIFY, GAMEOPT2, MEDALS, RANKS, STATS), retaining all decodable primary
    // .TDX assets plus bound scopes.
    [[nodiscard]] std::expected<FrontEndScreenBundle, GameDataError>
    LoadRetailUiScreen(RetailUiScreenKey key) const;

    // [any worker thread after Open(); thread-safe] Decodes the genuine
    // retail in-game HUD bundle from GAMEDATA/COMMON/IARCADEN.HOG.
    [[nodiscard]] std::expected<RetailArcadeHudBundle, GameDataError>
    LoadRetailArcadeHudBundle() const;

    // [any worker thread after Open(); thread-safe] Returns canonical owned data only. The caller
    // never receives archive views or retail-format storage.
    [[nodiscard]] std::expected<asset::LevelManifestIR, GameDataError> LoadLevelManifest(
        std::string_view level_code) const;

    // [any worker thread after Open(); thread-safe] Resolves the manifest's common archive and
    // every cell HOG, then returns one owned neutral spatial mesh per terrain cell. Archive objects,
    // retail offsets, and byte spans remain local to this call.
    [[nodiscard]] std::expected<asset::LevelSpatialIR, GameDataError> LoadLevelSpatial(
        const asset::LevelManifestIR& manifest) const;

    // [any worker thread after Open(); thread-safe] Resolves the manifest's common archive and
    // every cell HOG, then returns the unique VUM member's owned semantic material/name catalog per
    // terrain cell. Output follows manifest order; names retain no assigned role or asset binding.
    [[nodiscard]] std::expected<asset::LevelMaterialCatalogsIR, GameDataError>
    LoadLevelMaterialCatalogs(const asset::LevelManifestIR& manifest) const;

    // [any worker thread after Open(); thread-safe] Resolves each archive and cell once, then
    // returns both canonical spatial meshes and material/name catalogs as one all-or-error value
    // under one shared operation budget. Parallel vector positions preserve manifest order but
    // imply no binding.
    [[nodiscard]] std::expected<asset::LevelContentIR, GameDataError> LoadLevelContent(
        const asset::LevelManifestIR& manifest) const;

    // [any worker thread after Open(); thread-safe]
    // PROVISIONAL / EXPERIMENTAL: Decodes candidate post-terrain game-object sections from
    // GAMEDATA/<CODE>/DATA.POP. No retail gameplay parity is claimed.
    [[nodiscard]] std::expected<retail::PopGameObjectsIR, GameDataError>
    LoadLevelGameObjects(std::string_view level_code) const;

    // [any worker thread after Open(); thread-safe]
    // PROVISIONAL / EXPERIMENTAL: Resolves the manifest's common archive and every cell HOG, then
    // decodes candidate visual geometry meshes from each cell's unique VUM member under one shared
    // operation budget. Preserves manifest cell order with zero partial publication on failure; no
    // retail rendering parity is claimed.
    [[nodiscard]] std::expected<LevelVisualGeometryIR, GameDataError>
    LoadLevelVisualGeometry(const asset::LevelManifestIR& manifest) const;

    // [any worker thread after Open(); thread-safe] PROVISIONAL / EXPERIMENTAL.
    // Fail-soft diagnostic variant of LoadLevelVisualGeometry for large multi-cell levels:
    // still fails closed on missing/unreadable/malformed archive containers, but skips individual
    // cell VUM payloads that report UnsupportedVariant, Malformed, or per-cell/cumulative budget
    // limits rather than discarding all decoded cells. `max_cells == 0` inspects all manifest
    // cells. Always records honest per-category cell counts (never reporting a floor as a total).
    // Carries zero retail rendering parity claims.
    [[nodiscard]] std::expected<LevelVisualGeometryDiagnosticReport, GameDataError>
    LoadLevelVisualGeometryDiagnostic(
        const asset::LevelManifestIR& manifest, std::size_t max_cells = 0U) const;

    // [any worker thread after Open(); thread-safe] Scans a level directory (direct .VAG files and
    // non-texture .HOG containers up to one nested .HOG level) in deterministic sorted order and
    // decodes bounded canonical mono PCM16 clips. Stops early with truncated_by_max_clips = true if
    // more clips exist than max_clips.
    [[nodiscard]] std::expected<LevelAudioCatalogIR, GameDataError> LoadLevelAudioClips(
        std::string_view level_code,
        std::size_t max_clips = kDefaultMaximumLevelAudioClips) const;

    // [any worker thread after Open; reentrant] Widen from 8 to 32 and 128
    // only when more clips exist and fewer than two short cues were found.
    // Retains at most eight clips. A failed expansion preserves the previous
    // successful window's eligible cues. The initial failure stays an error.
    [[nodiscard]] std::expected<LevelAudioCues, GameDataError> LoadLevelAudioCues(
        std::string_view level_code) const;

    // [any worker after Open; reentrant] Same windows, order, rollback and
    // decode limits as LoadLevelAudioCues. Retain only eligible audio, up
    // to kDefaultMaximumLevelAudioClips, for offline inspection.
    [[nodiscard]] std::expected<LevelAudioCues, GameDataError> LoadLevelAudioPreviews(
        std::string_view level_code) const;

    // [any worker after Open; reentrant] Directory-only discovery. A later
    // read checks the mount and ordinal and decodes only the chosen range.
    // Malformed clip payloads fail at selection, not at index creation.
    [[nodiscard]] std::expected<LevelAudioIndex, GameDataError> IndexLevelAudio(
        std::string_view level_code, std::size_t max_clips = kHardMaximumLevelAudioClips) const;
    [[nodiscard]] std::expected<asset::MonoPcm16IR, GameDataError> LoadIndexedLevelAudio(
        const LevelAudioIndex& index, std::size_t ordinal) const;

    // [any worker thread after Open(); thread-safe]
    // Decodes mounted actor data (.SKL -> .SKEL/.BON/.SKM/.TDX + up to 8 .SKA clips).
    // Gameplay players may also reserve a crouched stride and up to seven
    // directional or running cycles (16 clips maximum).
    // Empty model_stem selects a player variant. Bodies 0 and 1 prefer complete
    // front-end presets with numbered face materials for alternate heads.
    // Other bodies, fallback and explicit names resolve against level and shared data.
    [[nodiscard]] std::expected<LoadedSkinnedActorBundle, GameDataError>
    LoadSkinnedActorBundle(std::string_view level_code,
                           std::string_view model_stem = {},
                           std::uint32_t agent_variant_index = 0U,
                           ActorClipSource clips = ActorClipSource::Gameplay) const;

    // [any worker thread after Open(); thread-safe]
    // Discovers modular player agent customization options dynamically from GAMEDATA/FRONTEND/
    // (MALE.SKL, FEMALE.SKL, MANSKM.HOG, MANTEX.HOG, MANSORT2.TXT, MANLIGHT.TXT). Returns
    // {.available = false} cleanly without error when customization assets are absent.
    [[nodiscard]] std::expected<AgentCustomizationCatalog, GameDataError>
    DiscoverAgentCustomizationCatalog() const;

    // [any worker thread after Open(); thread-safe]
    // Assembles a customized player agent from GAMEDATA/FRONTEND/ assets (applying physique .BON,
    // skin tone across HEAD/NECK/HAND, face, hair style with automatic _HAT-0 selection when
    // headgear is equipped, hair color, eye color, beard, makeup/scar alpha compositing onto HEAD,
    // hat, eyewear, shirt, vest, pants, and boots). Accepts an optional pre-discovered
    // `cached_catalog` to avoid rescanning FRONTEND archives on rapid turntable edits. Delegates
    // cleanly to LoadSkinnedActorBundle when FRONTEND customization assets are unavailable.
    [[nodiscard]] std::expected<LoadedSkinnedActorBundle, GameDataError>
    LoadCustomAgentBundle(std::string_view level_code,
                          const AgentAppearanceSpec& spec,
                          ActorClipSource clips = ActorClipSource::Gameplay,
                          const AgentCustomizationCatalog* cached_catalog = nullptr) const;

    // [any worker thread after Open(); thread-safe]
    // Decodes localized briefing metadata from GAMEDATA/<LEVEL>/STRINGS.DAT via
    // retail::ParseRetailStringTable. Returns {.level_code = normalized, .from_strings_dat = false}
    // cleanly when STRINGS.DAT is absent for the requested level.
    [[nodiscard]] std::expected<LevelBriefingMetadata, GameDataError>
    LoadLevelBriefingMetadata(std::string_view level_code) const;

    // [any worker thread after Open(); thread-safe]
    // Loads and parses GAMEDATA/COMMON/WEAPONS.WDB, resolving display names against
    // GAMEDATA/COMMON/STRINGS.DAT when present. Returns an empty vector cleanly when absent.
    [[nodiscard]] std::expected<std::vector<LoadedWeaponDatabaseEntry>, GameDataError>
    LoadWeaponsDatabase() const;

    // [any worker thread after Open(); thread-safe]
    // Looks up one exact case-insensitive SBlk v3 cue name across the level and shared .BNK sound
    // banks (excluding VOX banks unless cue_name starts with V_ / VOX_) and decodes only that
    // single matched cue via DecodeBnkNamedCue. Returns std::nullopt cleanly when unmatched.
    [[nodiscard]] std::expected<std::optional<asset::MonoPcm16IR>, GameDataError>
    LoadLevelNamedSoundBankCue(std::string_view level_code,
                               std::string_view cue_name) const;

    // [any worker thread after Open(); thread-safe]
    // Discovers and decodes up to `max_weapons` compact non-humanoid standalone .SKM meshes
    // (with optional matching .TDX texture) from mounted level or shared archives. Returns an
    // empty vector cleanly when no matching standalone weapon meshes are present.
    [[nodiscard]] std::expected<std::vector<LoadedWeaponMesh>, GameDataError>
    LoadWeaponPreviewMeshes(std::string_view level_code, std::size_t max_weapons = 3U) const;

    // [any worker thread after Open(); thread-safe]
    // Discovers and decodes a timed .SUB subtitle script for `level_code` (preferring a stem
    // matching the normalized level code, falling back to the first valid .SUB in level/shared
    // scopes), returning up to `max_cues` cues. Returns an empty vector cleanly when no valid
    // .SUB script is present.
    [[nodiscard]] std::expected<std::vector<retail::SubCueIR>, GameDataError>
    LoadLevelSubtitles(std::string_view level_code, std::size_t max_cues = 64U) const;

    // [any worker thread after Open(); thread-safe]
    // Normalizes `movie_stem` (rejecting empty or path-traversal inputs cleanly with an empty
    // vector, stripping optional trailing .PSS/.SUB, ASCII uppercasing) and resolves an exact
    // case-insensitive `<STEM>.SUB` cue script from ZMEDIA/ZMOVIES.HOG (with direct ZMEDIA/ and
    // GAMEDATA/FRONTEND/ fallbacks), returning up to `max_cues` decoded cues.
    [[nodiscard]] std::expected<std::vector<retail::SubCueIR>, GameDataError>
    LoadMovieSubtitles(std::string_view movie_stem, std::size_t max_cues = 128U) const;

    // [any worker thread after Open(); thread-safe]
    // Decodes level + shared .GUN rig tables via DecodeGunRig, computes ComputeGunRigBarrelSpan,
    // and maps clean-room geometry bands deterministically into up to `max_weapons` weapon curves.
    // Returns an empty vector cleanly when no decodable .GUN rigs are present.
    [[nodiscard]] std::expected<std::vector<LoadedWeaponCurve>, GameDataError>
    LoadLevelWeaponCurves(std::string_view level_code, std::size_t max_weapons = 8U) const;

    // [any worker thread after Open(); thread-safe]
    // Bounded on-demand scan of level + shared .BNK sound bank entries returning up to `max_cues`
    // distinct short non-silent combat/UI PCM16 clips (<= 0.75s, deduplicated by duration/energy
    // signature). Returns an empty vector cleanly when no .BNK entries are present.
    [[nodiscard]] std::expected<std::vector<asset::MonoPcm16IR>, GameDataError>
    LoadLevelSoundBankCues(std::string_view level_code, std::size_t max_cues = 8U) const;

    // [any worker thread after Open(); thread-safe]
    // Bounded on-demand scan of level, COMMON, FRONTEND, and ZMEDIA .BNK sound banks using SBlk v3
    // cue-name tables to resolve distinct non-silent combat, weapon, UI, environment, and NPC vocal
    // PCM16 cues. Decodes only matched cues via DecodeBnkNamedCue; strictly isolates V_* / VOX.BNK
    // vocal cues to npc_death_clip and npc_hit_clip. Falls back to raw non-VOX .BNK extraction
    // only when no named SBlk cue matched across scanned banks.
    [[nodiscard]] std::expected<LevelCombatAudioBankCues, GameDataError>
    LoadLevelCombatSoundBankCues(std::string_view level_code) const;

    // [any worker thread after Open(); thread-safe]
    // PROVISIONAL / EXPERIMENTAL: Bounded loader for GAMEDATA/<CODE>/OBJECTS.HOG -> nested .HOG
    // archives, decoding static/prop .VUM meshes (visual geometry + material catalog) and .TDX
    // textures under shared DecodeLimits. Returns empty bundle cleanly when OBJECTS.HOG is absent.
    [[nodiscard]] std::expected<LevelObjectsBundleIR, GameDataError>
    LoadLevelObjectsBundle(std::string_view level_code,
                           std::size_t max_nested_archives = 128U) const;

private:
    struct CueSearch;
    [[nodiscard]] std::expected<FrontEndScreenBundle, GameDataError>
    LoadFrontEndScreenRoute(FrontEndScreenKey nominal_key, std::string_view scope,
        std::string_view archive_member, std::string_view gui_member,
        std::string_view visual_member, bool allow_extended_ui_records,
        bool retain_all_primary_tdx) const;
    [[nodiscard]] std::expected<LevelAudioCues, GameDataError> DiscoverLevelAudio(
        std::string_view level_code, bool previews) const;
    [[nodiscard]] std::expected<LevelAudioCatalogIR, GameDataError> ScanLevelAudio(
        std::string_view level_code, std::size_t max_clips, CueSearch* search,
        LevelAudioIndex* index = nullptr) const;

    // Opaque non-owning source identity. It follows the service implementation across moves but
    // cannot keep the service or its VFS alive.
    struct SourceBinding
    {
        std::weak_ptr<const void> identity;
    };

    // Owned terminal bytes plus work already performed while resolving ancestor containers. The
    // terminal member is deliberately not charged here: an Open caller charges it as a container,
    // while a Load caller charges it once as decoder input. Scratch is the deterministic logical
    // peak of resident normalized-locator storage plus one sequential normalized ancestor
    // directory; parser storage, backing VFS reads, allocator metadata, and spare hash capacity are
    // excluded. A terminal .HOG component still obeys the service's nested-HOG byte cap before it
    // crosses this boundary.
    struct ResolvedSourceLocator
    {
        std::vector<std::byte> terminal_bytes;
        std::uint64_t ancestor_input_bytes = 0;
        std::uint64_t ancestor_directory_items = 0;
        std::uint32_t archive_depth = 0;
        std::uint64_t peak_scratch_bytes = 0;
    };

    // [any worker thread after Open(); thread-safe] The expected binding is checked before any VFS
    // query or read. All returned storage is independently owned.
    [[nodiscard]] SourceBinding source_binding() const noexcept;
    [[nodiscard]] std::expected<ResolvedSourceLocator, GameDataError> ResolveSourceLocator(
        const SourceBinding& expected_source, const asset::SourceLocator& locator,
        asset::DecodeLimits caller_limits) const;

    struct Impl;
    explicit GameDataService(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;

    friend class LevelTextureStore;
    friend struct GameDataServiceTestAccess;
};
} // namespace omega::content
