#include "compat_diff_commands.h"

#include "omega/asset/cooked_asset_container.h"
#include "omega/compat/ps2_memory_card_filesystem.h"
#include "omega/compat/ps2_memory_card_image.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <map>
#include <new>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace omega::tool
{
namespace
{
constexpr std::uint64_t kMaxPs2MemcardFileBytes = 9ULL * 1024ULL * 1024ULL;
constexpr int kExitIdenticalOrOk = 0;
constexpr int kExitDiffFound = 1;
constexpr int kExitError = 2;

[[nodiscard]] bool IsReparsePoint(const std::filesystem::path& p) noexcept
{
#ifdef _WIN32
    const DWORD attrs = ::GetFileAttributesW(p.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0U;
#else
    (void)p;
    return false;
#endif
}

[[nodiscard]] std::expected<void, std::string> VerifySafeRegularFilePathChain(
    const std::filesystem::path& raw_path)
{
    if (raw_path.empty())
        return std::unexpected("input path is empty");

    for (const auto& part : raw_path)
    {
        if (part == "..")
            return std::unexpected("parent-directory traversal ('..') is not allowed");
    }

    std::error_code ec;
    std::filesystem::path abs_path = raw_path;
    if (!abs_path.is_absolute())
    {
        const auto cwd = std::filesystem::current_path(ec);
        if (ec)
            return std::unexpected("failed to resolve current working directory");
        abs_path = cwd / abs_path;
    }

    std::vector<std::filesystem::path> components;
    for (const auto& part : abs_path.relative_path())
    {
        if (part == "..")
            return std::unexpected("parent-directory traversal ('..') is not allowed");
        if (!part.empty() && part != ".")
            components.push_back(part);
    }
    if (components.empty())
        return std::unexpected("input path must name a regular file");

    std::filesystem::path current = abs_path.root_path();
    for (std::size_t i = 0U; i + 1U < components.size(); ++i)
    {
        current /= components[i];
        ec.clear();
        const auto st = std::filesystem::symlink_status(current, ec);
        if (ec)
            return std::unexpected("failed to stat ancestor directory");
        if (st.type() == std::filesystem::file_type::symlink || IsReparsePoint(current))
            return std::unexpected("symbolic-link or reparse-point ancestors are not allowed");
        if (st.type() != std::filesystem::file_type::directory)
            return std::unexpected("ancestor path component is not a directory");
    }

    current /= components.back();
    ec.clear();
    const auto leaf_st = std::filesystem::symlink_status(current, ec);
    if (ec)
        return std::unexpected("failed to stat input path");
    if (leaf_st.type() == std::filesystem::file_type::symlink || IsReparsePoint(current))
        return std::unexpected("symbolic-link or reparse-point inputs are not allowed");
    if (leaf_st.type() != std::filesystem::file_type::regular)
        return std::unexpected("input path must be a regular file");
    return {};
}

[[nodiscard]] std::expected<std::vector<std::byte>, std::string> ReadSafeRegularFile(
    const std::filesystem::path& path, const std::uint64_t max_bytes)
{
    if (auto safe = VerifySafeRegularFilePathChain(path); !safe)
        return std::unexpected(std::move(safe.error()));

    std::error_code ec;
    const std::uint64_t file_size = std::filesystem::file_size(path, ec);
    if (ec)
        return std::unexpected("failed to query input file size");
    if (file_size > max_bytes)
        return std::unexpected("input file exceeds safety byte budget");

    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        return std::unexpected("failed to open input file");

    std::vector<std::byte> bytes(static_cast<std::size_t>(file_size));
    if (file_size > 0U)
    {
        stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(file_size));
        if (!stream || static_cast<std::uint64_t>(stream.gcount()) != file_size)
            return std::unexpected("failed to read complete input file");
    }
    char extra = '\0';
    if (stream.read(&extra, 1))
        return std::unexpected("input file grew concurrently during read");
    return bytes;
}

void AppendJsonEscaped(std::ostringstream& oss, const std::string_view text)
{
    static constexpr char kHex[] = "0123456789abcdef";
    oss << '"';
    for (const char ch : text)
    {
        const auto uch = static_cast<unsigned char>(ch);
        switch (ch)
        {
        case '"':
            oss << "\\\"";
            break;
        case '\\':
            oss << "\\\\";
            break;
        case '\b':
            oss << "\\b";
            break;
        case '\f':
            oss << "\\f";
            break;
        case '\n':
            oss << "\\n";
            break;
        case '\r':
            oss << "\\r";
            break;
        case '\t':
            oss << "\\t";
            break;
        default:
            if (uch < 0x20U)
                oss << "\\u00" << kHex[(uch >> 4U) & 0x0FU] << kHex[uch & 0x0FU];
            else
                oss << ch;
            break;
        }
    }
    oss << '"';
}

[[nodiscard]] std::string HexEncode(const std::span<const std::byte> bytes)
{
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2U);
    for (const std::byte b : bytes)
    {
        const auto v = std::to_integer<std::uint8_t>(b);
        out.push_back(kHex[(v >> 4U) & 0x0FU]);
        out.push_back(kHex[v & 0x0FU]);
    }
    return out;
}

[[nodiscard]] std::string_view LayoutName(const compat::Ps2MemoryCardImageLayout layout) noexcept
{
    switch (layout)
    {
    case compat::Ps2MemoryCardImageLayout::Logical512:
        return "logical512";
    case compat::Ps2MemoryCardImageLayout::Raw528:
        return "raw528";
    }
    return "unknown";
}

[[nodiscard]] std::string_view ChunkKindName(const asset::CookedChunkKind kind) noexcept
{
    switch (kind)
    {
    case asset::CookedChunkKind::SpatialMesh:
        return "spatial_mesh";
    case asset::CookedChunkKind::MaterialCatalog:
        return "material_catalog";
    case asset::CookedChunkKind::TextureStorage:
        return "texture_storage";
    case asset::CookedChunkKind::MonoPcm16:
        return "mono_pcm16";
    case asset::CookedChunkKind::Model:
        return "model";
    case asset::CookedChunkKind::AnimationClip:
        return "animation_clip";
    case asset::CookedChunkKind::SceneManifest:
        return "scene_manifest";
    case asset::CookedChunkKind::UiLayout:
        return "ui_layout";
    }
    return "other";
}

struct ChunkKindCounts final
{
    std::uint64_t spatial_mesh = 0U;
    std::uint64_t material_catalog = 0U;
    std::uint64_t texture_storage = 0U;
    std::uint64_t mono_pcm16 = 0U;
    std::uint64_t model = 0U;
    std::uint64_t animation_clip = 0U;
    std::uint64_t scene_manifest = 0U;
    std::uint64_t ui_layout = 0U;
};

void TallyChunkKind(const asset::CookedChunkKind kind, ChunkKindCounts& counts) noexcept
{
    switch (kind)
    {
    case asset::CookedChunkKind::SpatialMesh:
        ++counts.spatial_mesh;
        return;
    case asset::CookedChunkKind::MaterialCatalog:
        ++counts.material_catalog;
        return;
    case asset::CookedChunkKind::TextureStorage:
        ++counts.texture_storage;
        return;
    case asset::CookedChunkKind::MonoPcm16:
        ++counts.mono_pcm16;
        return;
    case asset::CookedChunkKind::Model:
        ++counts.model;
        return;
    case asset::CookedChunkKind::AnimationClip:
        ++counts.animation_clip;
        return;
    case asset::CookedChunkKind::SceneManifest:
        ++counts.scene_manifest;
        return;
    case asset::CookedChunkKind::UiLayout:
        ++counts.ui_layout;
        return;
    }
}

void WriteChunkCountsJson(std::ostringstream& oss, const ChunkKindCounts& c)
{
    oss << "{\"spatial_mesh\":" << c.spatial_mesh
        << ",\"material_catalog\":" << c.material_catalog
        << ",\"texture_storage\":" << c.texture_storage
        << ",\"mono_pcm16\":" << c.mono_pcm16
        << ",\"model\":" << c.model
        << ",\"animation_clip\":" << c.animation_clip
        << ",\"scene_manifest\":" << c.scene_manifest
        << ",\"ui_layout\":" << c.ui_layout << '}';
}

struct ChunkKey final
{
    asset::CookedChunkKind kind = asset::CookedChunkKind::SpatialMesh;
    std::string key;

    [[nodiscard]] bool operator<(const ChunkKey& other) const noexcept
    {
        if (static_cast<std::uint8_t>(kind) != static_cast<std::uint8_t>(other.kind))
            return static_cast<std::uint8_t>(kind) < static_cast<std::uint8_t>(other.kind);
        return key < other.key;
    }
};

struct IndexedPackage final
{
    std::uint32_t source_version = 0U;
    bool migrated = false;
    std::uint32_t skipped_unknown_chunks = 0U;
    std::uint64_t chunk_count = 0U;
    ChunkKindCounts counts{};
    std::map<ChunkKey, std::array<std::byte, 32U>> chunk_digests;
};

[[nodiscard]] std::expected<IndexedPackage, std::string> LoadAndIndexCookedPackage(
    const std::filesystem::path& path, const asset::CookedContainerLimits& limits)
{
    auto raw = ReadSafeRegularFile(path, limits.maximum_package_bytes);
    if (!raw)
        return std::unexpected(raw.error());

    auto decoded = asset::DeserializeCookedPackageWithMigration(*raw, limits);
    if (!decoded)
        return std::unexpected("cooked package decode failed: " + std::string(decoded.error().message));

    IndexedPackage indexed{};
    indexed.source_version = decoded->source_version;
    indexed.migrated = decoded->migrated;
    indexed.skipped_unknown_chunks = decoded->skipped_unknown_chunks;
    indexed.chunk_count = static_cast<std::uint64_t>(decoded->package.chunks.size());

    for (const asset::CookedAssetChunk& chunk : decoded->package.chunks)
    {
        const asset::CookedChunkKind kind = asset::CookedChunkKindOf(chunk.payload);
        TallyChunkKind(kind, indexed.counts);

        asset::CookedAssetPackage single{};
        single.chunks.push_back(chunk);
        const auto single_bytes = asset::SerializeCookedPackage(single, limits);
        if (!single_bytes)
            return std::unexpected("failed to canonicalize chunk for digest comparison");
        const auto digest = asset::ComputeCookedSha256(*single_bytes);
        indexed.chunk_digests.emplace(ChunkKey{.kind = kind, .key = chunk.key}, digest);
    }

    return indexed;
}

void WriteSideSummaryJson(std::ostringstream& oss, const IndexedPackage& pkg)
{
    oss << "{\"source_version\":" << pkg.source_version
        << ",\"migrated\":" << (pkg.migrated ? "true" : "false")
        << ",\"skipped_unknown_chunks\":" << pkg.skipped_unknown_chunks
        << ",\"chunk_count\":" << pkg.chunk_count
        << ",\"chunk_counts\":";
    WriteChunkCountsJson(oss, pkg.counts);
    oss << '}';
}

void WriteKeyListJson(std::ostringstream& oss, const std::vector<ChunkKey>& keys)
{
    oss << '[';
    for (std::size_t i = 0U; i < keys.size(); ++i)
    {
        if (i > 0U)
            oss << ',';
        oss << "{\"kind\":\"" << ChunkKindName(keys[i].kind) << "\",\"key\":";
        AppendJsonEscaped(oss, keys[i].key);
        oss << '}';
    }
    oss << ']';
}
} // namespace

int Ps2MemcardInspect(
    const std::filesystem::path& image_path,
    const std::optional<std::string_view> save_dir_name,
    std::ostream& out,
    std::ostream& err)
{
    try
    {
        const auto raw = ReadSafeRegularFile(image_path, kMaxPs2MemcardFileBytes);
        if (!raw)
        {
            err << "ps2-memcard-inspect: " << raw.error() << '\n';
            return kExitError;
        }

        const auto desc = compat::InspectPs2MemoryCardImage(*raw);
        if (!desc)
        {
            err << "ps2-memcard-inspect: invalid PS2 memory-card image (code="
                << static_cast<unsigned>(desc.error().code) << ", offset=" << desc.error().offset
                << ")\n";
            return kExitError;
        }

        std::optional<std::pair<std::uint64_t, std::uint64_t>> save_summary;
        if (save_dir_name.has_value())
        {
            const compat::Ps2MemoryCardReadLimits read_limits{};
            const auto save_dir =
                compat::ReadPs2MemoryCardSaveDirectory(*raw, *save_dir_name, read_limits);
            if (!save_dir)
            {
                err << "ps2-memcard-inspect: save directory read failed (code="
                    << static_cast<unsigned>(save_dir.error().code)
                    << ", logical_offset=" << save_dir.error().logical_offset << ")\n";
                return kExitError;
            }
            std::uint64_t total_file_bytes = 0U;
            for (const compat::Ps2MemoryCardOpaqueFile& file : save_dir->files)
                total_file_bytes += static_cast<std::uint64_t>(file.bytes.size());
            save_summary = std::pair<std::uint64_t, std::uint64_t>{
                static_cast<std::uint64_t>(save_dir->files.size()),
                total_file_bytes,
            };
        }

        std::ostringstream oss;
        oss << "{\"schema_version\":1,\"command\":\"ps2-memcard-inspect\""
            << ",\"layout\":\"" << LayoutName(desc->layout) << "\""
            << ",\"stored_page_bytes\":" << desc->stored_page_bytes
            << ",\"logical_page_bytes\":" << desc->logical_page_bytes
            << ",\"pages_per_cluster\":" << desc->pages_per_cluster
            << ",\"pages_per_erase_block\":" << desc->pages_per_erase_block
            << ",\"page_count\":" << desc->page_count
            << ",\"clusters_per_card\":" << desc->clusters_per_card
            << ",\"allocation_offset\":" << desc->allocation_offset
            << ",\"allocation_end\":" << desc->allocation_end
            << ",\"root_directory_cluster\":" << desc->root_directory_cluster
            << ",\"backup_block_1\":" << desc->backup_block_1
            << ",\"backup_block_2\":" << desc->backup_block_2;
        if (save_summary.has_value())
        {
            oss << ",\"save_directory\":{\"file_count\":" << save_summary->first
                << ",\"total_bytes\":" << save_summary->second << '}';
        }
        oss << "}\n";
        out << oss.str();
        return kExitIdenticalOrOk;
    }
    catch (const std::bad_alloc&)
    {
        err << "ps2-memcard-inspect: allocation failed\n";
        return kExitError;
    }
    catch (...)
    {
        err << "ps2-memcard-inspect: internal error\n";
        return kExitError;
    }
}

int DiffCookedPackages(
    const std::filesystem::path& left_path,
    const std::filesystem::path& right_path,
    std::ostream& out,
    std::ostream& err)
{
    try
    {
        const asset::CookedContainerLimits limits{};
        const auto left = LoadAndIndexCookedPackage(left_path, limits);
        if (!left)
        {
            err << "diff-cooked: left package error: " << left.error() << '\n';
            return kExitError;
        }
        const auto right = LoadAndIndexCookedPackage(right_path, limits);
        if (!right)
        {
            err << "diff-cooked: right package error: " << right.error() << '\n';
            return kExitError;
        }

        std::vector<ChunkKey> added;
        std::vector<ChunkKey> removed;
        struct ChangedEntry final
        {
            ChunkKey key;
            std::string left_sha256;
            std::string right_sha256;
        };
        std::vector<ChangedEntry> changed;
        std::vector<ChunkKey> unchanged;

        for (const auto& [k, ldigest] : left->chunk_digests)
        {
            const auto rit = right->chunk_digests.find(k);
            if (rit == right->chunk_digests.end())
            {
                removed.push_back(k);
            }
            else if (rit->second != ldigest)
            {
                changed.push_back(ChangedEntry{
                    .key = k,
                    .left_sha256 = HexEncode(ldigest),
                    .right_sha256 = HexEncode(rit->second),
                });
            }
            else
            {
                unchanged.push_back(k);
            }
        }
        for (const auto& [k, rdigest] : right->chunk_digests)
        {
            (void)rdigest;
            if (!left->chunk_digests.contains(k))
                added.push_back(k);
        }

        const bool identical = added.empty() && removed.empty() && changed.empty() &&
                               left->source_version == right->source_version &&
                               left->skipped_unknown_chunks == right->skipped_unknown_chunks;

        std::ostringstream oss;
        oss << "{\"schema_version\":1,\"command\":\"diff-cooked\""
            << ",\"identical\":" << (identical ? "true" : "false")
            << ",\"left\":";
        WriteSideSummaryJson(oss, *left);
        oss << ",\"right\":";
        WriteSideSummaryJson(oss, *right);
        oss << ",\"summary\":{\"added\":" << added.size()
            << ",\"removed\":" << removed.size()
            << ",\"changed\":" << changed.size()
            << ",\"unchanged\":" << unchanged.size() << "}"
            << ",\"added\":";
        WriteKeyListJson(oss, added);
        oss << ",\"removed\":";
        WriteKeyListJson(oss, removed);
        oss << ",\"changed\":[";
        for (std::size_t i = 0U; i < changed.size(); ++i)
        {
            if (i > 0U)
                oss << ',';
            oss << "{\"kind\":\"" << ChunkKindName(changed[i].key.kind) << "\",\"key\":";
            AppendJsonEscaped(oss, changed[i].key.key);
            oss << ",\"left_sha256\":\"" << changed[i].left_sha256 << "\""
                << ",\"right_sha256\":\"" << changed[i].right_sha256 << "\"}";
        }
        oss << "],\"unchanged\":";
        WriteKeyListJson(oss, unchanged);
        oss << "}\n";
        out << oss.str();

        return identical ? kExitIdenticalOrOk : kExitDiffFound;
    }
    catch (const std::bad_alloc&)
    {
        err << "diff-cooked: allocation failed\n";
        return kExitError;
    }
    catch (...)
    {
        err << "diff-cooked: internal error\n";
        return kExitError;
    }
}
} // namespace omega::tool
