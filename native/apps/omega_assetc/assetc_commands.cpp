#include "assetc_commands.h"

#include "omega/asset/cooked_asset_container.h"
#include "omega/asset/decode.h"
#include "omega/asset/interchange_exporters.h"
#include "omega/asset/project_scene_source.h"
#include "omega/content/asset_importer.h"
#include "omega/content/game_data_service.h"
#include "omega/content/level_texture_store.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <new>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace omega::assetc
{
namespace
{
constexpr std::size_t kMaxWalkDepth = 32U;
constexpr std::size_t kMaxDiscoveredFiles = 65536U;
constexpr std::uint64_t kMaxSourceFileBytes = 64ULL * 1024ULL * 1024ULL;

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
    std::uint64_t other = 0U;
};

[[nodiscard]] bool IsNonLinkRegularType(const std::filesystem::file_status status) noexcept
{
    return status.type() == std::filesystem::file_type::regular;
}

[[nodiscard]] bool IsNonLinkDirectoryType(const std::filesystem::file_status status) noexcept
{
    return status.type() == std::filesystem::file_type::directory;
}

[[nodiscard]] std::string PathToUtf8Generic(const std::filesystem::path& path)
{
    const std::u8string u8 = path.generic_u8string();
    std::string out;
    out.reserve(u8.size());
    for (const char8_t ch : u8)
        out.push_back(static_cast<char>(ch));
    return out;
}

// Walks every existing ancestor component of `raw_path` from root downward
// using `symlink_status` (without following symlinks/junctions). Rejects any
// `..` traversal segment, symlink, junction, reparse point, or non-directory
// intermediate component.
[[nodiscard]] bool VerifyPathChain(
    const std::filesystem::path& raw_path,
    const bool allow_missing_leaf,
    const bool expect_directory_if_exists) noexcept
{
    try
    {
        if (raw_path.empty())
            return false;

        for (const auto& part : raw_path)
        {
            if (part == "..")
                return false;
        }

        std::error_code ec;
        std::filesystem::path abs_path = raw_path;
        if (!abs_path.is_absolute())
        {
            const auto cwd = std::filesystem::current_path(ec);
            if (ec)
                return false;
            abs_path = cwd / abs_path;
        }

        std::vector<std::filesystem::path> components;
        for (const auto& part : abs_path.relative_path())
        {
            if (part == "..")
                return false;
            if (!part.empty() && part != ".")
                components.push_back(part);
        }

        std::filesystem::path current = abs_path.root_path();
        if (components.empty())
        {
            if (!expect_directory_if_exists)
                return false;
            const auto st = std::filesystem::symlink_status(current, ec);
            return !ec && IsNonLinkDirectoryType(st);
        }

        for (std::size_t i = 0U; i + 1U < components.size(); ++i)
        {
            current /= components[i];
            ec.clear();
            const auto st = std::filesystem::symlink_status(current, ec);
            if (ec || !IsNonLinkDirectoryType(st))
                return false;
        }

        current /= components.back();
        ec.clear();
        const auto leaf_status = std::filesystem::symlink_status(current, ec);
        if (ec)
        {
            return allow_missing_leaf && ec == std::errc::no_such_file_or_directory;
        }
        if (leaf_status.type() == std::filesystem::file_type::not_found)
            return allow_missing_leaf;
        return expect_directory_if_exists ? IsNonLinkDirectoryType(leaf_status)
                                          : IsNonLinkRegularType(leaf_status);
    }
    catch (...)
    {
        return false;
    }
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

[[nodiscard]] std::string FormatChunkFileStem(const std::size_t index)
{
    std::ostringstream oss;
    oss << "chunk_" << std::setw(4) << std::setfill('0') << index;
    return oss.str();
}

[[nodiscard]] std::string Format4Digits(const std::size_t index)
{
    std::ostringstream oss;
    oss << std::setw(4) << std::setfill('0') << index;
    return oss.str();
}

[[nodiscard]] bool ParseBoundedUint(
    const std::string_view text,
    const std::size_t max_value,
    std::size_t& out) noexcept
{
    if (text.empty())
        return false;
    std::size_t value = 0U;
    for (const char ch : text)
    {
        if (ch < '0' || ch > '9')
            return false;
        const auto digit = static_cast<std::size_t>(ch - '0');
        if (digit > max_value || value > (max_value - digit) / 10U)
            return false;
        value = value * 10U + digit;
    }
    out = value;
    return true;
}

[[nodiscard]] std::string_view ChunkKindJsonName(const asset::CookedChunkKind kind) noexcept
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

void AppendJsonEscapedString(std::ostringstream& oss, const std::string_view value)
{
    static constexpr char kHex[] = "0123456789abcdef";
    oss << '"';
    for (const char ch : value)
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
            {
                oss << "\\u00" << kHex[(uch >> 4U) & 0x0FU] << kHex[uch & 0x0FU];
            }
            else
            {
                oss << ch;
            }
            break;
        }
    }
    oss << '"';
}

void TallyChunkKind(const asset::CookedChunkPayload& payload, ChunkKindCounts& counts) noexcept
{
    switch (asset::CookedChunkKindOf(payload))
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
    ++counts.other;
}

void WriteChunkCountsJson(std::ostringstream& oss, const ChunkKindCounts& counts)
{
    oss << "{\"spatial_mesh\":" << counts.spatial_mesh
        << ",\"material_catalog\":" << counts.material_catalog
        << ",\"texture_storage\":" << counts.texture_storage
        << ",\"mono_pcm16\":" << counts.mono_pcm16
        << ",\"model\":" << counts.model
        << ",\"animation_clip\":" << counts.animation_clip
        << ",\"scene_manifest\":" << counts.scene_manifest
        << ",\"ui_layout\":" << counts.ui_layout
        << ",\"other\":" << counts.other << '}';
}

[[nodiscard]] std::uint64_t SaturatingAdd(const std::uint64_t lhs, const std::uint64_t rhs) noexcept
{
    if (rhs > std::numeric_limits<std::uint64_t>::max() - lhs)
        return std::numeric_limits<std::uint64_t>::max();
    return lhs + rhs;
}

[[nodiscard]] std::uint64_t SaturatingMul(const std::uint64_t lhs, const std::uint64_t rhs) noexcept
{
    if (lhs != 0ULL && rhs > std::numeric_limits<std::uint64_t>::max() / lhs)
        return std::numeric_limits<std::uint64_t>::max();
    return lhs * rhs;
}

// Computes an exact lower-bound wire payload byte estimate for a decoded IR so
// `cook-tree` rejects oversize trees incrementally before buffering unbounded
// RAM across thousands of files.
[[nodiscard]] std::uint64_t EstimatePayloadWireBytes(
    const asset::CookedChunkPayload& payload) noexcept
{
    return std::visit(
        [](const auto& value) -> std::uint64_t
        {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, asset::SpatialMeshIR>)
            {
                std::uint64_t total = 21ULL;
                total = SaturatingAdd(total, SaturatingMul(value.vertices.size(), 12ULL));
                total = SaturatingAdd(total, SaturatingMul(value.triangles.size(), 12ULL));
                total = SaturatingAdd(
                    total, SaturatingMul(value.leaf_triangle_references.size(), 4ULL));
                total = SaturatingAdd(total, SaturatingMul(value.nodes.size(), 25ULL));
                total = SaturatingAdd(total, SaturatingMul(value.leaves.size(), 32ULL));
                return total;
            }
            else if constexpr (std::is_same_v<T, asset::MaterialCatalogIR>)
            {
                std::uint64_t total = 8ULL;
                for (const std::string& name : value.names)
                    total = SaturatingAdd(total, SaturatingAdd(4ULL, name.size()));
                total = SaturatingAdd(total, SaturatingMul(value.materials.size(), 13ULL));
                return total;
            }
            else if constexpr (std::is_same_v<T, asset::TextureStorageIR>)
            {
                std::uint64_t total = 13ULL;
                for (const asset::TextureStorageBlockIR& block : value.blocks)
                {
                    total = SaturatingAdd(total, 5ULL);
                    for (const asset::TextureStoragePlaneIR& plane : block.planes)
                    {
                        total = SaturatingAdd(total, SaturatingAdd(13ULL, plane.bytes.size()));
                    }
                    if (block.palette.has_value())
                    {
                        total = SaturatingAdd(
                            total,
                            SaturatingAdd(
                                12ULL, SaturatingMul(block.palette->entries.size(), 4ULL)));
                    }
                }
                return total;
            }
            else if constexpr (std::is_same_v<T, asset::MonoPcm16IR>)
            {
                std::uint64_t total = 12ULL;
                total = SaturatingAdd(total, SaturatingMul(value.samples.size(), 2ULL));
                total = SaturatingAdd(total, SaturatingMul(value.source_frames.size(), 9ULL));
                return total;
            }
            else if constexpr (std::is_same_v<T, asset::ModelIR>)
            {
                std::uint64_t total = 10ULL;
                total = SaturatingAdd(total, SaturatingMul(value.mesh.positions.size(), 12ULL));
                total =
                    SaturatingAdd(total, SaturatingMul(value.mesh.triangle_indices.size(), 4ULL));
                if (value.skeleton.has_value())
                {
                    total = SaturatingAdd(total, 4ULL);
                    for (const asset::JointIR& joint : value.skeleton->joints)
                        total = SaturatingAdd(total, SaturatingAdd(69ULL, joint.name.size()));
                }
                if (value.skin_influences.has_value())
                {
                    total = SaturatingAdd(
                        total,
                        SaturatingAdd(4ULL, SaturatingMul(value.skin_influences->size(), 33ULL)));
                }
                return total;
            }
            else if constexpr (std::is_same_v<T, asset::CookedAnimationClipIR>)
            {
                std::uint64_t total = SaturatingAdd(17ULL, value.clip_name.size());
                for (const asset::CookedAnimationTrackIR& track : value.tracks)
                {
                    total = SaturatingAdd(
                        total,
                        SaturatingAdd(8ULL, SaturatingMul(track.keyframes.size(), 44ULL)));
                }
                return total;
            }
            else if constexpr (std::is_same_v<T, asset::CookedSceneManifestIR>)
            {
                std::uint64_t total = value.has_spawn ? 33ULL : 21ULL;
                for (const asset::CookedSceneTriggerIR& trig : value.triggers)
                    total = SaturatingAdd(total, SaturatingAdd(20ULL, trig.name.size()));
                for (const asset::CookedSceneCoverIR& cov : value.covers)
                    total = SaturatingAdd(total, SaturatingAdd(29ULL, cov.id.size()));
                for (const asset::CookedSceneObjectiveIR& obj : value.objectives)
                {
                    total = SaturatingAdd(
                        total,
                        SaturatingAdd(
                            18ULL, SaturatingAdd(obj.id.size(), obj.prerequisite_id.size())));
                }
                for (const asset::CookedScenePatrolIR& patrol : value.patrols)
                {
                    total = SaturatingAdd(
                        total,
                        SaturatingAdd(
                            SaturatingAdd(12ULL, patrol.npc_id.size()),
                            SaturatingMul(patrol.waypoints.size(), 12ULL)));
                }
                total = SaturatingAdd(total, SaturatingMul(value.waypoints.size(), 12ULL));
                return total;
            }
            else if constexpr (std::is_same_v<T, asset::CookedUiLayoutIR>)
            {
                std::uint64_t total = SaturatingAdd(16ULL, value.layout_name.size());
                for (const asset::CookedUiElementIR& elem : value.elements)
                {
                    total = SaturatingAdd(
                        total,
                        SaturatingAdd(
                            25ULL, SaturatingAdd(elem.id.size(), elem.label.size())));
                }
                return total;
            }
            else
            {
                return 0ULL;
            }
        },
        payload);
}

[[nodiscard]] int ExitCodeForContainerError(
    const asset::CookedContainerErrorCode code) noexcept
{
    switch (code)
    {
    case asset::CookedContainerErrorCode::UnsafePath:
    case asset::CookedContainerErrorCode::IoError:
        return kExitIoOrUnsafePath;
    case asset::CookedContainerErrorCode::InvalidLimits:
    case asset::CookedContainerErrorCode::InvalidMagic:
    case asset::CookedContainerErrorCode::UnsupportedVersion:
    case asset::CookedContainerErrorCode::UnsupportedFlags:
    case asset::CookedContainerErrorCode::TruncatedInput:
    case asset::CookedContainerErrorCode::TrailingBytes:
    case asset::CookedContainerErrorCode::IntegrityMismatch:
    case asset::CookedContainerErrorCode::InvalidChunkKind:
    case asset::CookedContainerErrorCode::InvalidAssetKey:
    case asset::CookedContainerErrorCode::DuplicateChunkKey:
    case asset::CookedContainerErrorCode::UnsortedDirectory:
    case asset::CookedContainerErrorCode::InvalidChunkRange:
    case asset::CookedContainerErrorCode::NonFiniteValue:
    case asset::CookedContainerErrorCode::InvalidSemanticData:
    case asset::CookedContainerErrorCode::BudgetExceeded:
        return kExitValidationFailed;
    }
    return kExitValidationFailed;
}

enum class ReadFileError : std::uint8_t
{
    UnsafeOrNonRegular = 0U,
    TooLarge,
    IoFailed,
};

[[nodiscard]] std::expected<std::vector<std::byte>, ReadFileError> ReadRegularFileBounded(
    const std::filesystem::path& path, const std::uint64_t max_bytes)
{
    if (!VerifyPathChain(path, /*allow_missing_leaf=*/false, /*expect_directory_if_exists=*/false))
        return std::unexpected(ReadFileError::UnsafeOrNonRegular);

    std::error_code ec;
    const std::uintmax_t file_size = std::filesystem::file_size(path, ec);
    if (ec)
        return std::unexpected(ReadFileError::IoFailed);
    if (file_size > max_bytes)
        return std::unexpected(ReadFileError::TooLarge);

    std::ifstream input(path, std::ios::binary);
    if (!input)
        return std::unexpected(ReadFileError::IoFailed);

    std::vector<std::byte> buffer(static_cast<std::size_t>(file_size));
    if (!buffer.empty())
    {
        input.read(
            reinterpret_cast<char*>(buffer.data()),
            static_cast<std::streamsize>(buffer.size()));
        if (!input || static_cast<std::uintmax_t>(input.gcount()) != file_size)
            return std::unexpected(ReadFileError::IoFailed);
    }

    char extra = 0;
    if (input.read(&extra, 1))
        return std::unexpected(ReadFileError::IoFailed);
    return buffer;
}

enum class WriteFileError : std::uint8_t
{
    UnsafePath = 0U,
    IoFailed,
};

[[nodiscard]] std::expected<void, WriteFileError> WriteFileAtomic(
    const std::filesystem::path& path, const std::span<const std::byte> bytes)
{
    if (path.empty())
        return std::unexpected(WriteFileError::UnsafePath);
    const std::filesystem::path filename = path.filename();
    if (filename.empty() || filename == "." || filename == "..")
        return std::unexpected(WriteFileError::UnsafePath);

    if (!VerifyPathChain(path, /*allow_missing_leaf=*/true, /*expect_directory_if_exists=*/false))
        return std::unexpected(WriteFileError::UnsafePath);

    static std::atomic<std::uint64_t> temp_counter{0U};
    const std::uint64_t stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::uint64_t seq = temp_counter.fetch_add(1U, std::memory_order_relaxed);
    std::filesystem::path temp_path = path;
    temp_path += ".assetc.tmp." + std::to_string(stamp) + "." + std::to_string(seq);

    std::error_code ec;
    const auto temp_status = std::filesystem::symlink_status(temp_path, ec);
    if (!ec && temp_status.type() != std::filesystem::file_type::not_found)
        return std::unexpected(WriteFileError::UnsafePath);

    {
        std::ofstream output(temp_path, std::ios::binary | std::ios::trunc);
        if (!output)
            return std::unexpected(WriteFileError::IoFailed);
        if (!bytes.empty())
        {
            output.write(
                reinterpret_cast<const char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
        }
        output.flush();
        if (!output.good())
        {
            output.close();
            std::error_code cleanup_ec;
            std::filesystem::remove(temp_path, cleanup_ec);
            return std::unexpected(WriteFileError::IoFailed);
        }
    }

    // Re-verify destination ancestor chain immediately prior to rename to
    // narrow TOCTOU symlink/junction substitution windows.
    if (!VerifyPathChain(path, /*allow_missing_leaf=*/true, /*expect_directory_if_exists=*/false))
    {
        std::error_code cleanup_ec;
        std::filesystem::remove(temp_path, cleanup_ec);
        return std::unexpected(WriteFileError::UnsafePath);
    }

    ec.clear();
    std::filesystem::rename(temp_path, path, ec);
    if (ec)
    {
        std::error_code cleanup_ec;
        std::filesystem::remove(temp_path, cleanup_ec);
        return std::unexpected(WriteFileError::IoFailed);
    }
    return {};
}

[[nodiscard]] bool ReadLeU32(
    const std::span<const std::byte> data,
    std::size_t& offset,
    std::uint32_t& out) noexcept
{
    if (data.size() - offset < 4U)
        return false;
    out = static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[offset])) |
          (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[offset + 1U])) << 8U) |
          (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[offset + 2U])) << 16U) |
          (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[offset + 3U])) << 24U);
    offset += 4U;
    return true;
}

[[nodiscard]] bool ReadLeU64(
    const std::span<const std::byte> data,
    std::size_t& offset,
    std::uint64_t& out) noexcept
{
    if (data.size() - offset < 8U)
        return false;
    out = 0ULL;
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        out |= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(data[offset + i]))
               << (i * 8U);
    }
    offset += 8U;
    return true;
}

// Extracts exact wire payload byte lengths for each directory entry from an
// already-validated OOCOOK01 package byte buffer.
[[nodiscard]] std::optional<std::vector<std::uint64_t>> ExtractDirectoryWirePayloadSizes(
    const std::span<const std::byte> raw_bytes,
    const std::size_t expected_chunk_count)
{
    if (raw_bytes.size() < asset::kCookedContainerHeaderBytes)
        return std::nullopt;

    std::size_t offset = asset::kCookedContainerHeaderBytes;
    std::vector<std::uint64_t> sizes;
    sizes.reserve(expected_chunk_count);
    for (std::size_t i = 0U; i < expected_chunk_count; ++i)
    {
        if (raw_bytes.size() - offset < 1U)
            return std::nullopt;
        offset += 1U; // kind byte

        std::uint32_t key_len = 0U;
        if (!ReadLeU32(raw_bytes, offset, key_len))
            return std::nullopt;
        if (raw_bytes.size() - offset < static_cast<std::size_t>(key_len))
            return std::nullopt;
        offset += static_cast<std::size_t>(key_len);

        std::uint64_t payload_offset = 0ULL;
        std::uint64_t payload_size = 0ULL;
        if (!ReadLeU64(raw_bytes, offset, payload_offset) ||
            !ReadLeU64(raw_bytes, offset, payload_size))
        {
            return std::nullopt;
        }
        sizes.push_back(payload_size);
    }
    return sizes;
}

// Validates canonical non-empty bounded chunk keys and strict (kind, key)
// node uniqueness across a deserialized OOCOOK01 package (mirroring
// CookedDependencyGraph node registration invariants without crossing
// omega_assetc's link edges into omega_runtime).
[[nodiscard]] bool ValidatePackageDependencyGraph(const asset::CookedAssetPackage& package)
{
    struct ChunkNodeId final
    {
        std::uint8_t kind = 0U;
        std::string_view key;

        [[nodiscard]] bool operator<(const ChunkNodeId& rhs) const noexcept
        {
            if (kind != rhs.kind)
                return kind < rhs.kind;
            return key < rhs.key;
        }

        [[nodiscard]] bool operator==(const ChunkNodeId& rhs) const noexcept = default;
    };

    std::vector<ChunkNodeId> nodes;
    nodes.reserve(package.chunks.size());
    for (const asset::CookedAssetChunk& chunk : package.chunks)
    {
        if (chunk.key.empty() || chunk.key.size() > asset::kMaximumCookedAssetKeyBytes)
            return false;
        nodes.push_back(ChunkNodeId{
            .kind = static_cast<std::uint8_t>(asset::CookedChunkKindOf(chunk.payload)),
            .key = chunk.key,
        });
    }

    std::sort(nodes.begin(), nodes.end());
    for (std::size_t i = 1U; i < nodes.size(); ++i)
    {
        if (nodes[i] == nodes[i - 1U])
            return false;
    }
    return true;
}

[[nodiscard]] bool PathsResolveIdentical(
    const std::filesystem::path& lhs,
    const std::filesystem::path& rhs) noexcept
{
    try
    {
        std::error_code ec;
        std::filesystem::path a = lhs;
        std::filesystem::path b = rhs;
        if (!a.is_absolute() || !b.is_absolute())
        {
            const auto cwd = std::filesystem::current_path(ec);
            if (ec)
                return false;
            if (!a.is_absolute())
                a = cwd / a;
            if (!b.is_absolute())
                b = cwd / b;
        }
        std::string norm_a = PathToUtf8Generic(a.lexically_normal());
        std::string norm_b = PathToUtf8Generic(b.lexically_normal());
#ifdef _WIN32
        auto fold_ascii = [](std::string& s) noexcept
        {
            for (char& ch : s)
            {
                if (ch >= 'A' && ch <= 'Z')
                    ch = static_cast<char>(ch - 'A' + 'a');
            }
        };
        fold_ascii(norm_a);
        fold_ascii(norm_b);
#endif
        if (norm_a == norm_b)
            return true;

        ec.clear();
        if (std::filesystem::equivalent(a, b, ec) && !ec)
            return true;
        return false;
    }
    catch (...)
    {
        return false;
    }
}

// Returns true when `candidate` is identical to or a descendant of `ancestor_dir`,
// using normalized absolute component-prefix comparison (ASCII case-folded on _WIN32)
// so sibling paths that merely share a string prefix remain allowed.
[[nodiscard]] bool PathIsEqualOrDescendantOf(
    const std::filesystem::path& candidate,
    const std::filesystem::path& ancestor_dir) noexcept
{
    try
    {
        std::error_code ec;
        std::filesystem::path anc = ancestor_dir;
        std::filesystem::path cand = candidate;
        if (!anc.is_absolute() || !cand.is_absolute())
        {
            const auto cwd = std::filesystem::current_path(ec);
            if (ec)
                return true;
            if (!anc.is_absolute())
                anc = cwd / anc;
            if (!cand.is_absolute())
                cand = cwd / cand;
        }
        anc = anc.lexically_normal();
        cand = cand.lexically_normal();

        auto normalize_seg = [](std::string seg) noexcept -> std::string
        {
#ifdef _WIN32
            for (char& ch : seg)
            {
                if (ch >= 'A' && ch <= 'Z')
                    ch = static_cast<char>(ch - 'A' + 'a');
            }
#endif
            return seg;
        };

        const std::string anc_root = normalize_seg(PathToUtf8Generic(anc.root_path()));
        const std::string cand_root = normalize_seg(PathToUtf8Generic(cand.root_path()));
        if (anc_root != cand_root)
            return false;

        std::vector<std::string> anc_parts;
        for (const auto& part : anc.relative_path())
        {
            std::string seg = normalize_seg(PathToUtf8Generic(part));
            if (!seg.empty() && seg != ".")
                anc_parts.push_back(std::move(seg));
        }

        std::vector<std::string> cand_parts;
        for (const auto& part : cand.relative_path())
        {
            std::string seg = normalize_seg(PathToUtf8Generic(part));
            if (!seg.empty() && seg != ".")
                cand_parts.push_back(std::move(seg));
        }

        if (cand_parts.size() < anc_parts.size())
            return false;
        for (std::size_t i = 0U; i < anc_parts.size(); ++i)
        {
            if (cand_parts[i] != anc_parts[i])
                return false;
        }
        return true;
    }
    catch (...)
    {
        return true;
    }
}

constexpr std::uint32_t kSceneGlbTextureDimension = 16U;

[[nodiscard]] std::vector<std::uint8_t> BuildSceneCheckerTextureRgba8()
{
    std::vector<std::uint8_t> pixels(
        static_cast<std::size_t>(kSceneGlbTextureDimension) * kSceneGlbTextureDimension * 4U, 0U);
    for (std::uint32_t y = 0U; y < kSceneGlbTextureDimension; ++y)
    {
        for (std::uint32_t x = 0U; x < kSceneGlbTextureDimension; ++x)
        {
            const bool light = (((x / 4U) + (y / 4U)) % 2U) == 0U;
            const std::uint8_t shade = light ? 204U : 148U;
            const std::size_t idx =
                (static_cast<std::size_t>(y) * kSceneGlbTextureDimension + x) * 4U;
            pixels[idx + 0U] = shade;
            pixels[idx + 1U] = shade;
            pixels[idx + 2U] = static_cast<std::uint8_t>(shade + 12U);
            pixels[idx + 3U] = 255U;
        }
    }
    return pixels;
}

struct CombinedSceneTexturedMesh final
{
    std::vector<asset::Float3IR> positions;
    std::vector<std::array<float, 2>> uvs;
    std::vector<std::uint32_t> indices;
};

// Combines all SpatialMeshIR chunks in a cooked scene package into one
// unindexed triangle mesh with face-normal box-projected UVs suitable for
// textured glTF 2.0 (.glb) export.
[[nodiscard]] std::optional<CombinedSceneTexturedMesh> BuildCombinedSceneTexturedMesh(
    const asset::CookedAssetPackage& package,
    const asset::ExportLimits& limits)
{
    CombinedSceneTexturedMesh combined;
    constexpr float kUvScale = 0.5F;

    for (const asset::CookedAssetChunk& chunk : package.chunks)
    {
        const auto* const mesh = std::get_if<asset::SpatialMeshIR>(&chunk.payload);
        if (mesh == nullptr)
            continue;

        for (const asset::SpatialTriangleIR& tri : mesh->triangles)
        {
            if (limits.maximum_vertices < 3U ||
                combined.indices.size() / 3U >= limits.maximum_triangles ||
                combined.positions.size() > limits.maximum_vertices - 3U)
            {
                return std::nullopt;
            }

            const std::uint32_t i0 = tri.vertex_indices[0];
            const std::uint32_t i1 = tri.vertex_indices[1];
            const std::uint32_t i2 = tri.vertex_indices[2];
            if (i0 >= mesh->vertices.size() || i1 >= mesh->vertices.size() ||
                i2 >= mesh->vertices.size())
            {
                return std::nullopt;
            }

            const asset::Float3IR p[3] = {
                mesh->vertices[i0],
                mesh->vertices[i1],
                mesh->vertices[i2],
            };
            for (const asset::Float3IR& pt : p)
            {
                if (!std::isfinite(pt.x) || !std::isfinite(pt.y) || !std::isfinite(pt.z))
                    return std::nullopt;
            }

            const double e1x = static_cast<double>(p[1].x) - static_cast<double>(p[0].x);
            const double e1y = static_cast<double>(p[1].y) - static_cast<double>(p[0].y);
            const double e1z = static_cast<double>(p[1].z) - static_cast<double>(p[0].z);
            const double e2x = static_cast<double>(p[2].x) - static_cast<double>(p[0].x);
            const double e2y = static_cast<double>(p[2].y) - static_cast<double>(p[0].y);
            const double e2z = static_cast<double>(p[2].z) - static_cast<double>(p[0].z);

            const double nx = std::fabs(e1y * e2z - e1z * e2y);
            const double ny = std::fabs(e1z * e2x - e1x * e2z);
            const double nz = std::fabs(e1x * e2y - e1y * e2x);

            const auto base_vertex = static_cast<std::uint32_t>(combined.positions.size());
            for (int corner = 0; corner < 3; ++corner)
            {
                float u = 0.0F;
                float v = 0.0F;
                if (nz >= nx && nz >= ny)
                {
                    u = p[corner].x * kUvScale;
                    v = p[corner].y * kUvScale;
                }
                else if (nx >= ny)
                {
                    u = p[corner].y * kUvScale;
                    v = p[corner].z * kUvScale;
                }
                else
                {
                    u = p[corner].x * kUvScale;
                    v = p[corner].z * kUvScale;
                }
                if (!std::isfinite(u) || !std::isfinite(v))
                    return std::nullopt;
                combined.positions.push_back(p[corner]);
                combined.uvs.push_back(std::array<float, 2>{u, v});
                combined.indices.push_back(base_vertex + static_cast<std::uint32_t>(corner));
            }
        }
    }

    if (combined.positions.empty() || combined.indices.empty())
        return std::nullopt;
    return combined;
}

// Validates that an existing directory and all of its ancestors are non-link
// directories, or creates a single non-link leaf directory beneath a verified
// non-link ancestor chain.
[[nodiscard]] bool EnsureSafeOutputDirectory(const std::filesystem::path& dir) noexcept
{
    if (!VerifyPathChain(dir, /*allow_missing_leaf=*/true, /*expect_directory_if_exists=*/true))
        return false;

    std::error_code ec;
    const auto status = std::filesystem::symlink_status(dir, ec);
    if (!ec && IsNonLinkDirectoryType(status))
        return true;

    ec.clear();
    if (!std::filesystem::create_directory(dir, ec) && ec)
        return false;
    return VerifyPathChain(dir, /*allow_missing_leaf=*/false, /*expect_directory_if_exists=*/true);
}

// Converts an arbitrary relative POSIX path into a deterministic canonical
// OOCOOK01 asset key (non-empty ASCII [A-Za-z0-9._/-], <= 256 bytes, no
// leading/trailing '/', no "//", no '.' or '..' segments).
[[nodiscard]] std::string MakeCanonicalAssetKey(
    const std::string_view relative_posix,
    const std::set<std::string>& used_keys)
{
    std::vector<std::byte> rel_bytes(relative_posix.size());
    for (std::size_t i = 0U; i < relative_posix.size(); ++i)
        rel_bytes[i] = static_cast<std::byte>(static_cast<unsigned char>(relative_posix[i]));
    const std::string short_hash = HexEncode(asset::ComputeCookedSha256(rel_bytes)).substr(0U, 12U);

    std::string sanitized;
    sanitized.reserve(relative_posix.size() + 8U);
    std::size_t segment_start = 0U;
    for (std::size_t i = 0U; i <= relative_posix.size(); ++i)
    {
        if (i < relative_posix.size() && relative_posix[i] != '/' && relative_posix[i] != '\\')
            continue;
        const std::string_view raw_seg = relative_posix.substr(segment_start, i - segment_start);
        segment_start = i + 1U;
        if (raw_seg.empty())
            continue;

        std::string seg;
        seg.reserve(raw_seg.size());
        for (const char ch : raw_seg)
        {
            const auto uch = static_cast<unsigned char>(ch);
            const bool is_alpha = (uch >= 'A' && uch <= 'Z') || (uch >= 'a' && uch <= 'z');
            const bool is_digit = uch >= '0' && uch <= '9';
            const bool is_punct = ch == '.' || ch == '_' || ch == '-';
            if (is_alpha || is_digit || is_punct)
                seg.push_back(ch);
            else
                seg.push_back('_');
        }
        if (seg == "." || seg == "..")
            seg = "_" + short_hash;

        if (!sanitized.empty())
            sanitized.push_back('/');
        sanitized.append(seg);
    }

    if (sanitized.empty())
        sanitized = "asset_" + short_hash;

    if (sanitized.size() > asset::kMaximumCookedAssetKeyBytes)
    {
        const std::size_t prefix_len = asset::kMaximumCookedAssetKeyBytes - 13U;
        sanitized = sanitized.substr(0U, prefix_len);
        while (!sanitized.empty() && sanitized.back() == '/')
            sanitized.pop_back();
        if (sanitized.empty())
            sanitized = "a";
        sanitized.push_back('_');
        sanitized.append(short_hash);
    }

    if (!used_keys.contains(sanitized))
        return sanitized;

    std::string base = sanitized;
    const std::string suffix = "_" + short_hash;
    if (base.size() + suffix.size() > asset::kMaximumCookedAssetKeyBytes)
    {
        base.resize(asset::kMaximumCookedAssetKeyBytes - suffix.size());
        while (!base.empty() && base.back() == '/')
            base.pop_back();
        if (base.empty())
            base = "a";
    }
    base.append(suffix);

    if (!used_keys.contains(base))
        return base;

    for (std::uint32_t counter = 1U;; ++counter)
    {
        const std::string idx = "_" + std::to_string(counter);
        std::string candidate = base;
        if (candidate.size() + idx.size() > asset::kMaximumCookedAssetKeyBytes)
        {
            candidate.resize(asset::kMaximumCookedAssetKeyBytes - idx.size());
            while (!candidate.empty() && candidate.back() == '/')
                candidate.pop_back();
            if (candidate.empty())
                candidate = "a";
        }
        candidate.append(idx);
        if (!used_keys.contains(candidate))
            return candidate;
    }
}

struct DiscoveredFile final
{
    std::string relative_posix;
    std::filesystem::path full_path;
};

enum class WalkTreeError : std::uint8_t
{
    RootUnsafeOrMissing = 0U,
    UnsafeEntryEncountered,
    DepthOrCountLimitExceeded,
    IoFailed,
};

[[nodiscard]] std::expected<std::vector<DiscoveredFile>, WalkTreeError> CollectRegularFilesBounded(
    const std::filesystem::path& root)
{
    if (!VerifyPathChain(root, /*allow_missing_leaf=*/false, /*expect_directory_if_exists=*/true))
        return std::unexpected(WalkTreeError::RootUnsafeOrMissing);

    struct StackFrame final
    {
        std::filesystem::path dir_path;
        std::string rel_prefix;
        std::size_t depth = 0U;
    };

    std::vector<StackFrame> stack;
    stack.push_back(StackFrame{.dir_path = root, .rel_prefix = {}, .depth = 0U});

    std::vector<DiscoveredFile> discovered;
    std::error_code ec;
    while (!stack.empty())
    {
        StackFrame current = std::move(stack.back());
        stack.pop_back();

        std::vector<std::pair<std::string, std::filesystem::path>> entries;
        ec.clear();
        for (std::filesystem::directory_iterator it(current.dir_path, ec), end;
             !ec && it != end; it.increment(ec))
        {
            const std::filesystem::path entry_path = it->path();
            entries.emplace_back(PathToUtf8Generic(entry_path.filename()), entry_path);
        }
        if (ec)
            return std::unexpected(WalkTreeError::IoFailed);

        std::sort(
            entries.begin(),
            entries.end(),
            [](const auto& lhs, const auto& rhs) { return lhs.first < rhs.first; });

        std::vector<StackFrame> child_dirs;
        for (const auto& [name, entry_path] : entries)
        {
            ec.clear();
            const auto entry_status = std::filesystem::symlink_status(entry_path, ec);
            if (ec)
                return std::unexpected(WalkTreeError::IoFailed);

            const std::string rel =
                current.rel_prefix.empty() ? name : (current.rel_prefix + "/" + name);

            if (IsNonLinkDirectoryType(entry_status))
            {
                if (current.depth + 1U > kMaxWalkDepth)
                    return std::unexpected(WalkTreeError::DepthOrCountLimitExceeded);
                child_dirs.push_back(StackFrame{
                    .dir_path = entry_path,
                    .rel_prefix = rel,
                    .depth = current.depth + 1U,
                });
            }
            else if (IsNonLinkRegularType(entry_status))
            {
                if (discovered.size() >= kMaxDiscoveredFiles)
                    return std::unexpected(WalkTreeError::DepthOrCountLimitExceeded);
                discovered.push_back(DiscoveredFile{
                    .relative_posix = rel,
                    .full_path = entry_path,
                });
            }
            else
            {
                // Fail closed on symlinks, junctions, reparse points, sockets, FIFOs, etc.
                return std::unexpected(WalkTreeError::UnsafeEntryEncountered);
            }
        }

        // Push child directories in reverse so deterministic lexicographic order is preserved.
        for (auto it = child_dirs.rbegin(); it != child_dirs.rend(); ++it)
            stack.push_back(std::move(*it));
    }

    std::sort(
        discovered.begin(),
        discovered.end(),
        [](const DiscoveredFile& lhs, const DiscoveredFile& rhs)
        { return lhs.relative_posix < rhs.relative_posix; });
    return discovered;
}

[[nodiscard]] bool IsCookTreeEligibleFamily(const content::AssetFamily family) noexcept
{
    switch (family)
    {
    case content::AssetFamily::Col:
    case content::AssetFamily::Tdx:
    case content::AssetFamily::Vum:
    case content::AssetFamily::Vag:
        return true;
    case content::AssetFamily::Pop:
    case content::AssetFamily::Fnt:
    case content::AssetFamily::Gui:
    case content::AssetFamily::Ie:
    case content::AssetFamily::Lpd:
    case content::AssetFamily::Par:
    case content::AssetFamily::Skas:
    case content::AssetFamily::Vpk:
    case content::AssetFamily::Ska:
    case content::AssetFamily::Skl:
    case content::AssetFamily::Skm:
    case content::AssetFamily::So:
    case content::AssetFamily::Tbl:
    case content::AssetFamily::Unknown:
        return false;
    }
    return false;
}

[[nodiscard]] bool IsGlbExtension(const std::string_view ext) noexcept
{
    return ext.size() == 4U && ext[0U] == '.' &&
           (ext[1U] == 'g' || ext[1U] == 'G') &&
           (ext[2U] == 'l' || ext[2U] == 'L') &&
           (ext[3U] == 'b' || ext[3U] == 'B');
}

[[nodiscard]] std::string MakeCanonicalGlbMeshKey(const std::filesystem::path& glb_path)
{
    const std::string raw_stem = PathToUtf8Generic(glb_path.stem());
    std::string sanitized;
    sanitized.reserve(raw_stem.size());
    for (const char ch : raw_stem)
    {
        const auto uch = static_cast<unsigned char>(ch);
        const bool is_alpha = (uch >= 'A' && uch <= 'Z') || (uch >= 'a' && uch <= 'z');
        const bool is_digit = uch >= '0' && uch <= '9';
        const bool is_punct = ch == '.' || ch == '_' || ch == '-';
        if (is_alpha || is_digit || is_punct)
            sanitized.push_back(ch);
        else
            sanitized.push_back('_');
    }
    if (sanitized.empty() || sanitized == "." || sanitized == "..")
        sanitized = "mesh";

    constexpr std::string_view kPrefix = "glb/mesh/";
    constexpr std::size_t kMaxStemBytes = asset::kMaximumCookedAssetKeyBytes - kPrefix.size();
    if (sanitized.size() > kMaxStemBytes)
        sanitized.resize(kMaxStemBytes);
    if (sanitized.empty() || sanitized == "." || sanitized == "..")
        sanitized = "mesh";

    std::string key;
    key.reserve(kPrefix.size() + sanitized.size());
    key.append(kPrefix);
    key.append(sanitized);
    return key;
}

void PrintUsage(std::ostream& out)
{
    out << "Usage:\n"
        << "  omega_assetc cook-tree <source-dir> --output <pkg.oocook> [--strict]\n"
        << "  omega_assetc cook-scene <scene.ooscene> --output <pkg.oocook> [--export-glb <out.glb>]\n"
        << "  omega_assetc cook-glb <model.glb> --output <pkg.oocook>\n"
        << "  omega_assetc cook-level <data-root-or-iso> --level <CODE> --output <pkg.oocook> [--max-textures <N>] [--max-audio <N>]\n"
        << "  omega_assetc verify-package <pkg.oocook>\n"
        << "  omega_assetc inspect-package <pkg.oocook>\n"
        << "  omega_assetc export-package <pkg.oocook> --out-dir <dir>\n";
}

[[nodiscard]] int RunCookTree(
    const std::span<const std::string_view> args,
    std::ostream& out,
    std::ostream& err)
{
    std::optional<std::filesystem::path> source_dir;
    std::optional<std::filesystem::path> output_path;
    bool strict = false;

    for (std::size_t i = 0U; i < args.size(); ++i)
    {
        const std::string_view arg = args[i];
        if (arg == "--output")
        {
            if (output_path.has_value() || i + 1U >= args.size())
            {
                err << "omega_assetc: invalid or duplicate --output option\n";
                return kExitUsageError;
            }
            output_path = std::filesystem::path(args[++i]);
        }
        else if (arg == "--strict")
        {
            if (strict)
            {
                err << "omega_assetc: duplicate --strict option\n";
                return kExitUsageError;
            }
            strict = true;
        }
        else if (!arg.empty() && arg.front() == '-')
        {
            err << "omega_assetc: unknown option for cook-tree\n";
            return kExitUsageError;
        }
        else
        {
            if (source_dir.has_value())
            {
                err << "omega_assetc: unexpected extra positional argument for cook-tree\n";
                return kExitUsageError;
            }
            source_dir = std::filesystem::path(arg);
        }
    }

    if (!source_dir.has_value() || !output_path.has_value())
    {
        err << "omega_assetc: cook-tree requires <source-dir> and --output <pkg.oocook>\n";
        return kExitUsageError;
    }

    if (!VerifyPathChain(
            *output_path, /*allow_missing_leaf=*/true, /*expect_directory_if_exists=*/false))
    {
        err << "omega_assetc: output package path is unsafe or non-regular\n";
        return kExitIoOrUnsafePath;
    }

    const auto files = CollectRegularFilesBounded(*source_dir);
    if (!files)
    {
        switch (files.error())
        {
        case WalkTreeError::RootUnsafeOrMissing:
            err << "omega_assetc: source directory is missing or unsafe\n";
            return kExitIoOrUnsafePath;
        case WalkTreeError::UnsafeEntryEncountered:
            err << "omega_assetc: unsafe or non-regular filesystem entry encountered\n";
            return kExitIoOrUnsafePath;
        case WalkTreeError::DepthOrCountLimitExceeded:
            err << "omega_assetc: source tree traversal ceiling exceeded\n";
            return kExitValidationFailed;
        case WalkTreeError::IoFailed:
            err << "omega_assetc: source tree traversal I/O failed\n";
            return kExitIoOrUnsafePath;
        }
        return kExitIoOrUnsafePath;
    }

    const asset::CookedContainerLimits defaults{};
    asset::CookedAssetPackage package{};
    std::set<std::string> used_keys;
    ChunkKindCounts kind_counts{};
    std::uint64_t running_payload_bytes = 0ULL;
    std::uint64_t running_package_bytes = asset::kCookedContainerHeaderBytes;
    std::uint64_t cooked_files = 0U;
    std::uint64_t inspection_only_files = 0U;
    std::uint64_t unsupported_files = 0U;
    std::uint64_t failed_files = 0U;

    const asset::GlbImportLimits glb_limits{};
    for (const DiscoveredFile& file : *files)
    {
        const std::string ext = PathToUtf8Generic(file.full_path.extension());
        std::vector<std::pair<std::string, asset::CookedChunkPayload>> pending_chunks;

        if (IsGlbExtension(ext))
        {
            const auto bytes = ReadRegularFileBounded(file.full_path, glb_limits.maximum_glb_bytes);
            if (!bytes)
            {
                if (bytes.error() == ReadFileError::UnsafeOrNonRegular)
                {
                    err << "omega_assetc: unsafe or non-regular source file encountered\n";
                    return kExitIoOrUnsafePath;
                }
                ++failed_files;
                continue;
            }
            auto imported_model = asset::ImportTexturedModelFromGlb(*bytes, glb_limits);
            if (!imported_model)
            {
                ++failed_files;
                continue;
            }
            pending_chunks.emplace_back(
                file.relative_posix,
                asset::CookedChunkPayload{std::move(imported_model->spatial_mesh)});
            if (imported_model->material_catalog.has_value())
            {
                pending_chunks.emplace_back(
                    file.relative_posix + "/materials",
                    asset::CookedChunkPayload{std::move(*imported_model->material_catalog)});
            }
            if (imported_model->embedded_texture.has_value())
            {
                pending_chunks.emplace_back(
                    file.relative_posix + "/texture_0",
                    asset::CookedChunkPayload{std::move(*imported_model->embedded_texture)});
            }
        }
        else
        {
            const content::AssetFamily family = content::ClassifyAssetFamilyBySuffix(ext);
            const content::AssetImportEligibility eligibility =
                content::ClassifyAssetImportEligibility(family);

            switch (eligibility)
            {
            case content::AssetImportEligibility::StructuralEnvelopeInspectionOnly:
            case content::AssetImportEligibility::PassiveDescriptorInspectionOnly:
                ++inspection_only_files;
                continue;
            case content::AssetImportEligibility::Unsupported:
                ++unsupported_files;
                continue;
            case content::AssetImportEligibility::CanonicalImportable:
                break;
            }

            if (!IsCookTreeEligibleFamily(family))
            {
                ++unsupported_files;
                continue;
            }

            const auto bytes = ReadRegularFileBounded(file.full_path, kMaxSourceFileBytes);
            if (!bytes)
            {
                if (bytes.error() == ReadFileError::UnsafeOrNonRegular)
                {
                    err << "omega_assetc: unsafe or non-regular source file encountered\n";
                    return kExitIoOrUnsafePath;
                }
                ++failed_files;
                continue;
            }

            auto imported = content::ImportAssetBytes(family, *bytes);
            if (!imported)
            {
                ++failed_files;
                continue;
            }

            std::optional<asset::CookedChunkPayload> payload;
            if (auto* spatial = std::get_if<asset::SpatialMeshIR>(&imported->payload))
                payload = std::move(*spatial);
            else if (auto* catalog = std::get_if<asset::MaterialCatalogIR>(&imported->payload))
                payload = std::move(*catalog);
            else if (auto* texture = std::get_if<asset::TextureStorageIR>(&imported->payload))
                payload = std::move(*texture);
            else if (auto* pcm = std::get_if<asset::MonoPcm16IR>(&imported->payload))
                payload = std::move(*pcm);

            if (!payload.has_value())
            {
                ++unsupported_files;
                continue;
            }
            pending_chunks.emplace_back(file.relative_posix, std::move(*payload));
        }

        for (auto& [raw_key, chunk_payload] : pending_chunks)
        {
            if (package.chunks.size() >= defaults.maximum_chunks)
            {
                err << "omega_assetc: "
                    << asset::CookedContainerErrorMessage(
                           asset::CookedContainerErrorCode::BudgetExceeded)
                    << '\n';
                return kExitValidationFailed;
            }

            std::string key = MakeCanonicalAssetKey(raw_key, used_keys);
            const std::uint64_t payload_est = EstimatePayloadWireBytes(chunk_payload);
            const std::uint64_t dir_entry_bytes = SaturatingAdd(21ULL, key.size());
            const std::uint64_t next_payload_bytes =
                SaturatingAdd(running_payload_bytes, payload_est);
            const std::uint64_t next_package_bytes =
                SaturatingAdd(running_package_bytes, SaturatingAdd(dir_entry_bytes, payload_est));
            if (next_payload_bytes > defaults.maximum_payload_bytes ||
                next_package_bytes > defaults.maximum_package_bytes)
            {
                err << "omega_assetc: "
                    << asset::CookedContainerErrorMessage(
                           asset::CookedContainerErrorCode::BudgetExceeded)
                    << '\n';
                return kExitValidationFailed;
            }

            running_payload_bytes = next_payload_bytes;
            running_package_bytes = next_package_bytes;
            used_keys.insert(key);
            TallyChunkKind(chunk_payload, kind_counts);
            package.chunks.push_back(asset::CookedAssetChunk{
                .key = std::move(key),
                .payload = std::move(chunk_payload),
            });
        }
        ++cooked_files;
    }

    if (strict && (unsupported_files > 0U || failed_files > 0U))
    {
        err << "omega_assetc: strict cook-tree rejected unsupported or failed source files\n";
        return kExitValidationFailed;
    }

    const auto serialized = asset::SerializeCookedPackage(package, defaults);
    if (!serialized)
    {
        err << "omega_assetc: " << serialized.error().message << '\n';
        return ExitCodeForContainerError(serialized.error().code);
    }

    const auto written = WriteFileAtomic(*output_path, *serialized);
    if (!written)
    {
        err << "omega_assetc: "
            << asset::CookedContainerErrorMessage(
                   written.error() == WriteFileError::UnsafePath
                       ? asset::CookedContainerErrorCode::UnsafePath
                       : asset::CookedContainerErrorCode::IoError)
            << '\n';
        return kExitIoOrUnsafePath;
    }

    const std::string sha256_hex = HexEncode(asset::ComputeCookedSha256(*serialized));

    std::ostringstream json;
    json << "{\"schema_version\":1,\"command\":\"cook-tree\",\"strict\":"
         << (strict ? "true" : "false")
         << ",\"discovered_files\":" << files->size()
         << ",\"cooked_files\":" << cooked_files
         << ",\"inspection_only_files\":" << inspection_only_files
         << ",\"unsupported_files\":" << unsupported_files
         << ",\"failed_files\":" << failed_files
         << ",\"chunk_count\":" << package.chunks.size()
         << ",\"package_bytes\":" << serialized->size()
         << ",\"sha256\":\"" << sha256_hex << "\""
         << ",\"chunk_counts\":";
    WriteChunkCountsJson(json, kind_counts);
    json << "}\n";
    out << json.str();
    return kExitSuccess;
}

[[nodiscard]] int RunCookGlb(
    const std::span<const std::string_view> args,
    std::ostream& out,
    std::ostream& err)
{
    std::optional<std::filesystem::path> glb_path;
    std::optional<std::filesystem::path> output_path;

    for (std::size_t i = 0U; i < args.size(); ++i)
    {
        const std::string_view arg = args[i];
        if (arg == "--output")
        {
            if (output_path.has_value() || i + 1U >= args.size())
            {
                err << "omega_assetc: invalid or duplicate --output option\n";
                return kExitUsageError;
            }
            output_path = std::filesystem::path(args[++i]);
        }
        else if (!arg.empty() && arg.front() == '-')
        {
            err << "omega_assetc: unknown option for cook-glb\n";
            return kExitUsageError;
        }
        else
        {
            if (glb_path.has_value())
            {
                err << "omega_assetc: unexpected extra positional argument for cook-glb\n";
                return kExitUsageError;
            }
            glb_path = std::filesystem::path(arg);
        }
    }

    if (!glb_path.has_value() || !output_path.has_value())
    {
        err << "omega_assetc: cook-glb requires <model.glb> and --output <pkg.oocook>\n";
        return kExitUsageError;
    }

    if (!VerifyPathChain(
            *output_path, /*allow_missing_leaf=*/true, /*expect_directory_if_exists=*/false))
    {
        err << "omega_assetc: output package path is unsafe or non-regular\n";
        return kExitIoOrUnsafePath;
    }
    if (PathsResolveIdentical(*glb_path, *output_path))
    {
        err << "omega_assetc: input glb and --output paths must be distinct\n";
        return kExitUsageError;
    }

    const asset::GlbImportLimits glb_limits{};
    const auto raw_bytes = ReadRegularFileBounded(*glb_path, glb_limits.maximum_glb_bytes);
    if (!raw_bytes)
    {
        switch (raw_bytes.error())
        {
        case ReadFileError::UnsafeOrNonRegular:
            err << "omega_assetc: glb input path is missing or unsafe\n";
            return kExitIoOrUnsafePath;
        case ReadFileError::TooLarge:
            err << "omega_assetc: glb input exceeds maximum byte budget\n";
            return kExitValidationFailed;
        case ReadFileError::IoFailed:
            err << "omega_assetc: failed to read glb input file\n";
            return kExitIoOrUnsafePath;
        }
        return kExitIoOrUnsafePath;
    }

    auto imported = asset::ImportTexturedModelFromGlb(*raw_bytes, glb_limits);
    if (!imported)
    {
        err << "omega_assetc: glb import failed ("
            << asset::InterchangeExportErrorCodeName(imported.error().code) << ")\n";
        return kExitValidationFailed;
    }

    const std::uint64_t vertex_count =
        static_cast<std::uint64_t>(imported->spatial_mesh.vertices.size());
    const std::uint64_t triangle_count =
        static_cast<std::uint64_t>(imported->spatial_mesh.triangles.size());
    const std::uint64_t primitive_count = static_cast<std::uint64_t>(imported->primitive_count);
    const std::uint64_t materials_cooked = imported->material_catalog.has_value()
        ? static_cast<std::uint64_t>(imported->material_catalog->materials.size())
        : 0ULL;
    const std::uint64_t textures_cooked = imported->embedded_texture.has_value() ? 1ULL : 0ULL;

    asset::CookedAssetPackage package{};
    package.chunks.push_back(asset::CookedAssetChunk{
        .key = MakeCanonicalGlbMeshKey(*glb_path),
        .payload = std::move(imported->spatial_mesh),
    });
    if (imported->material_catalog.has_value())
    {
        package.chunks.push_back(asset::CookedAssetChunk{
            .key = "glb/materials",
            .payload = std::move(*imported->material_catalog),
        });
    }
    if (imported->embedded_texture.has_value())
    {
        package.chunks.push_back(asset::CookedAssetChunk{
            .key = "glb/texture_0",
            .payload = std::move(*imported->embedded_texture),
        });
    }

    auto skinned = asset::ImportSkinnedModelFromGlb(*raw_bytes, glb_limits);
    if (!skinned)
    {
        err << "omega_assetc: glb skin/animation import failed ("
            << asset::InterchangeExportErrorCodeName(skinned.error().code) << ")\n";
        return kExitValidationFailed;
    }
    if (skinned->has_skin || !skinned->animations.empty())
    {
        package.chunks.push_back(asset::CookedAssetChunk{
            .key = "glb/model",
            .payload = std::move(skinned->model),
        });
        for (std::size_t ai = 0U; ai < skinned->animations.size(); ++ai)
        {
            package.chunks.push_back(asset::CookedAssetChunk{
                .key = "glb/anim_" + std::to_string(ai),
                .payload = std::move(skinned->animations[ai]),
            });
        }
    }

    const asset::CookedContainerLimits container_limits{};
    const auto serialized = asset::SerializeCookedPackage(package, container_limits);
    if (!serialized)
    {
        err << "omega_assetc: " << serialized.error().message << '\n';
        return ExitCodeForContainerError(serialized.error().code);
    }

    const auto written = WriteFileAtomic(*output_path, *serialized);
    if (!written)
    {
        err << "omega_assetc: "
            << asset::CookedContainerErrorMessage(
                   written.error() == WriteFileError::UnsafePath
                       ? asset::CookedContainerErrorCode::UnsafePath
                       : asset::CookedContainerErrorCode::IoError)
            << '\n';
        return kExitIoOrUnsafePath;
    }

    ChunkKindCounts kind_counts{};
    for (const asset::CookedAssetChunk& chunk : package.chunks)
        TallyChunkKind(chunk.payload, kind_counts);
    const std::string sha256_hex = HexEncode(asset::ComputeCookedSha256(*serialized));

    std::ostringstream json;
    json << "{\"schema_version\":1,\"command\":\"cook-glb\""
         << ",\"chunk_count\":" << package.chunks.size()
         << ",\"package_bytes\":" << serialized->size()
         << ",\"sha256\":\"" << sha256_hex << "\""
         << ",\"chunk_counts\":";
    WriteChunkCountsJson(json, kind_counts);
    json << ",\"vertex_count\":" << vertex_count
         << ",\"triangle_count\":" << triangle_count
         << ",\"primitives\":" << primitive_count
         << ",\"materials_cooked\":" << materials_cooked
         << ",\"textures_cooked\":" << textures_cooked << "}\n";
    out << json.str();
    return kExitSuccess;
}

[[nodiscard]] int RunCookScene(
    const std::span<const std::string_view> args,
    std::ostream& out,
    std::ostream& err)
{
    std::optional<std::filesystem::path> scene_path;
    std::optional<std::filesystem::path> output_path;
    std::optional<std::filesystem::path> export_glb_path;

    for (std::size_t i = 0U; i < args.size(); ++i)
    {
        const std::string_view arg = args[i];
        if (arg == "--output")
        {
            if (output_path.has_value() || i + 1U >= args.size())
            {
                err << "omega_assetc: invalid or duplicate --output option\n";
                return kExitUsageError;
            }
            output_path = std::filesystem::path(args[++i]);
        }
        else if (arg == "--export-glb")
        {
            if (export_glb_path.has_value() || i + 1U >= args.size())
            {
                err << "omega_assetc: invalid or duplicate --export-glb option\n";
                return kExitUsageError;
            }
            export_glb_path = std::filesystem::path(args[++i]);
        }
        else if (!arg.empty() && arg.front() == '-')
        {
            err << "omega_assetc: unknown option for cook-scene\n";
            return kExitUsageError;
        }
        else
        {
            if (scene_path.has_value())
            {
                err << "omega_assetc: unexpected extra positional argument for cook-scene\n";
                return kExitUsageError;
            }
            scene_path = std::filesystem::path(arg);
        }
    }

    if (!scene_path.has_value() || !output_path.has_value())
    {
        err << "omega_assetc: cook-scene requires <scene.ooscene> and --output <pkg.oocook>\n";
        return kExitUsageError;
    }

    if (!VerifyPathChain(
            *output_path, /*allow_missing_leaf=*/true, /*expect_directory_if_exists=*/false))
    {
        err << "omega_assetc: output package path is unsafe or non-regular\n";
        return kExitIoOrUnsafePath;
    }
    if (export_glb_path.has_value())
    {
        if (!VerifyPathChain(
                *export_glb_path, /*allow_missing_leaf=*/true, /*expect_directory_if_exists=*/false))
        {
            err << "omega_assetc: export glb path is unsafe or non-regular\n";
            return kExitIoOrUnsafePath;
        }
        if (PathsResolveIdentical(*output_path, *export_glb_path))
        {
            err << "omega_assetc: --output and --export-glb paths must be distinct\n";
            return kExitUsageError;
        }
    }

    const asset::ProjectSceneLimits scene_limits{};
    const auto raw_bytes = ReadRegularFileBounded(*scene_path, scene_limits.maximum_source_bytes);
    if (!raw_bytes)
    {
        switch (raw_bytes.error())
        {
        case ReadFileError::UnsafeOrNonRegular:
            err << "omega_assetc: scene source path is missing or unsafe\n";
            return kExitIoOrUnsafePath;
        case ReadFileError::TooLarge:
            err << "omega_assetc: cook-scene failed at line 0 ("
                << asset::ProjectSceneErrorCodeName(asset::ProjectSceneErrorCode::SourceTooLarge)
                << "): source exceeds maximum byte budget\n";
            return kExitIoOrUnsafePath;
        case ReadFileError::IoFailed:
            err << "omega_assetc: failed to read scene source file\n";
            return kExitIoOrUnsafePath;
        }
        return kExitIoOrUnsafePath;
    }

    const std::string_view source_text(
        raw_bytes->empty() ? "" : reinterpret_cast<const char*>(raw_bytes->data()),
        raw_bytes->size());

    const auto parsed = asset::ParseProjectSceneSource(source_text, scene_limits);
    if (!parsed)
    {
        err << "omega_assetc: cook-scene failed at line " << parsed.error().line_number
            << " (" << asset::ProjectSceneErrorCodeName(parsed.error().code) << "): "
            << parsed.error().message << '\n';
        return kExitIoOrUnsafePath;
    }

    const asset::CookedContainerLimits container_limits{};
    const auto package = asset::CompileProjectSceneToCookedPackage(*parsed, container_limits);
    if (!package)
    {
        err << "omega_assetc: cook-scene compile failed at line " << package.error().line_number
            << " (" << asset::ProjectSceneErrorCodeName(package.error().code) << "): "
            << package.error().message << '\n';
        return kExitIoOrUnsafePath;
    }

    const auto serialized = asset::SerializeCookedPackage(*package, container_limits);
    if (!serialized)
    {
        err << "omega_assetc: " << serialized.error().message << '\n';
        return kExitIoOrUnsafePath;
    }

    // Build and self-validate optional textured GLB in memory before writing
    // either output file so any failure leaves zero partial files on disk.
    std::optional<std::vector<std::byte>> glb_bytes;
    if (export_glb_path.has_value())
    {
        const asset::ExportLimits export_limits{};
        const auto combined = BuildCombinedSceneTexturedMesh(*package, export_limits);
        if (!combined.has_value())
        {
            err << "omega_assetc: failed to build combined scene geometry for glb export\n";
            return kExitValidationFailed;
        }
        const std::vector<std::uint8_t> checker_rgba = BuildSceneCheckerTextureRgba8();
        auto exported = asset::ExportTexturedMeshToGlb(
            asset::TexturedMeshExportInput{
                .positions = combined->positions,
                .uvs = combined->uvs,
                .indices = combined->indices,
                .rgba8_pixels = checker_rgba,
                .texture_width = kSceneGlbTextureDimension,
                .texture_height = kSceneGlbTextureDimension,
            },
            export_limits);
        if (!exported)
        {
            err << "omega_assetc: failed to export scene geometry to glb\n";
            return kExitValidationFailed;
        }
        if (const auto valid = asset::ValidateTexturedGlbContainer(*exported, export_limits);
            !valid)
        {
            err << "omega_assetc: exported scene glb failed self-validation\n";
            return kExitValidationFailed;
        }
        glb_bytes = std::move(*exported);
    }

    const auto written = WriteFileAtomic(*output_path, *serialized);
    if (!written)
    {
        err << "omega_assetc: "
            << asset::CookedContainerErrorMessage(
                   written.error() == WriteFileError::UnsafePath
                       ? asset::CookedContainerErrorCode::UnsafePath
                       : asset::CookedContainerErrorCode::IoError)
            << '\n';
        return kExitIoOrUnsafePath;
    }

    if (export_glb_path.has_value() && glb_bytes.has_value())
    {
        const auto glb_written = WriteFileAtomic(*export_glb_path, *glb_bytes);
        if (!glb_written)
        {
            err << "omega_assetc: failed to write exported scene glb\n";
            return kExitIoOrUnsafePath;
        }
    }

    ChunkKindCounts kind_counts{};
    for (const asset::CookedAssetChunk& chunk : package->chunks)
        TallyChunkKind(chunk.payload, kind_counts);

    const std::string sha256_hex = HexEncode(asset::ComputeCookedSha256(*serialized));

    std::ostringstream json;
    json << "{\"schema_version\":1,\"command\":\"cook-scene\""
         << ",\"chunk_count\":" << package->chunks.size()
         << ",\"package_bytes\":" << serialized->size()
         << ",\"sha256\":\"" << sha256_hex << "\""
         << ",\"chunk_counts\":";
    WriteChunkCountsJson(json, kind_counts);
    json << ",\"entity_counts\":{\"boxes\":" << parsed->boxes.size()
         << ",\"floors\":" << parsed->floors.size()
         << ",\"ramps\":" << parsed->ramps.size()
         << ",\"has_spawn\":" << (parsed->spawn.has_value() ? "true" : "false")
         << ",\"triggers\":" << parsed->triggers.size()
         << ",\"waypoints\":" << parsed->waypoints.size()
         << ",\"tones\":" << parsed->tones.size() << "}";
    if (glb_bytes.has_value())
        json << ",\"glb_bytes\":" << glb_bytes->size();
    json << "}\n";
    out << json.str();
    return kExitSuccess;
}

[[nodiscard]] int RunInspectPackage(
    const std::span<const std::string_view> args,
    std::ostream& out,
    std::ostream& err)
{
    if (args.size() != 1U || args[0U].empty() || args[0U].front() == '-')
    {
        err << "omega_assetc: inspect-package requires exactly one <pkg.oocook> path\n";
        return kExitUsageError;
    }

    const std::filesystem::path pkg_path(args[0U]);
    const asset::CookedContainerLimits defaults{};
    const auto raw_bytes = ReadRegularFileBounded(pkg_path, defaults.maximum_package_bytes);
    if (!raw_bytes)
    {
        switch (raw_bytes.error())
        {
        case ReadFileError::UnsafeOrNonRegular:
            err << "omega_assetc: "
                << asset::CookedContainerErrorMessage(asset::CookedContainerErrorCode::UnsafePath)
                << '\n';
            return kExitIoOrUnsafePath;
        case ReadFileError::TooLarge:
            err << "omega_assetc: "
                << asset::CookedContainerErrorMessage(
                       asset::CookedContainerErrorCode::BudgetExceeded)
                << '\n';
            return kExitValidationFailed;
        case ReadFileError::IoFailed:
            err << "omega_assetc: "
                << asset::CookedContainerErrorMessage(asset::CookedContainerErrorCode::IoError)
                << '\n';
            return kExitIoOrUnsafePath;
        }
        return kExitIoOrUnsafePath;
    }

    // Single-read inspection: deserialize, digest, and measure wire payload
    // lengths from the exact same in-memory buffer.
    const auto package = asset::DeserializeCookedPackage(*raw_bytes, defaults);
    if (!package)
    {
        err << "omega_assetc: " << package.error().message << '\n';
        return ExitCodeForContainerError(package.error().code);
    }

    const auto wire_sizes =
        ExtractDirectoryWirePayloadSizes(*raw_bytes, package->chunks.size());
    if (!wire_sizes.has_value() || wire_sizes->size() != package->chunks.size())
    {
        err << "omega_assetc: failed to read package directory payload sizes\n";
        return kExitValidationFailed;
    }

    ChunkKindCounts kind_counts{};
    for (const asset::CookedAssetChunk& chunk : package->chunks)
        TallyChunkKind(chunk.payload, kind_counts);

    const bool dependency_graph_ok = ValidatePackageDependencyGraph(*package);
    const std::string sha256_hex = HexEncode(asset::ComputeCookedSha256(*raw_bytes));

    std::ostringstream json;
    json << "{\"schema_version\":1,\"command\":\"inspect-package\""
         << ",\"package_bytes\":" << raw_bytes->size()
         << ",\"sha256\":\"" << sha256_hex << "\""
         << ",\"chunk_count\":" << package->chunks.size()
         << ",\"chunk_counts\":";
    WriteChunkCountsJson(json, kind_counts);
    json << ",\"dependency_graph_ok\":" << (dependency_graph_ok ? "true" : "false")
         << ",\"chunks\":[";
    for (std::size_t i = 0U; i < package->chunks.size(); ++i)
    {
        if (i > 0U)
            json << ',';
        const asset::CookedAssetChunk& chunk = package->chunks[i];
        const asset::CookedChunkKind kind = asset::CookedChunkKindOf(chunk.payload);
        json << "{\"kind\":\"" << ChunkKindJsonName(kind) << "\",\"name\":";
        AppendJsonEscapedString(json, chunk.key);
        json << ",\"payload_bytes\":" << (*wire_sizes)[i] << '}';
    }
    json << "]}\n";
    out << json.str();
    return kExitSuccess;
}

[[nodiscard]] int RunVerifyPackage(
    const std::span<const std::string_view> args,
    std::ostream& out,
    std::ostream& err)
{
    if (args.size() != 1U || args[0U].empty() || args[0U].front() == '-')
    {
        err << "omega_assetc: verify-package requires exactly one <pkg.oocook> path\n";
        return kExitUsageError;
    }

    const std::filesystem::path pkg_path(args[0U]);
    const asset::CookedContainerLimits defaults{};
    const auto raw_bytes = ReadRegularFileBounded(pkg_path, defaults.maximum_package_bytes);
    if (!raw_bytes)
    {
        switch (raw_bytes.error())
        {
        case ReadFileError::UnsafeOrNonRegular:
            err << "omega_assetc: "
                << asset::CookedContainerErrorMessage(asset::CookedContainerErrorCode::UnsafePath)
                << '\n';
            return kExitIoOrUnsafePath;
        case ReadFileError::TooLarge:
            err << "omega_assetc: "
                << asset::CookedContainerErrorMessage(
                       asset::CookedContainerErrorCode::BudgetExceeded)
                << '\n';
            return kExitValidationFailed;
        case ReadFileError::IoFailed:
            err << "omega_assetc: "
                << asset::CookedContainerErrorMessage(asset::CookedContainerErrorCode::IoError)
                << '\n';
            return kExitIoOrUnsafePath;
        }
        return kExitIoOrUnsafePath;
    }

    // Single-read verification: validate and digest the exact same in-memory buffer.
    const auto package = asset::DeserializeCookedPackage(*raw_bytes, defaults);
    if (!package)
    {
        err << "omega_assetc: " << package.error().message << '\n';
        return ExitCodeForContainerError(package.error().code);
    }

    ChunkKindCounts kind_counts{};
    for (const asset::CookedAssetChunk& chunk : package->chunks)
        TallyChunkKind(chunk.payload, kind_counts);

    const std::string sha256_hex = HexEncode(asset::ComputeCookedSha256(*raw_bytes));

    std::ostringstream json;
    json << "{\"schema_version\":1,\"command\":\"verify-package\",\"valid\":true"
         << ",\"chunk_count\":" << package->chunks.size()
         << ",\"package_bytes\":" << raw_bytes->size()
         << ",\"sha256\":\"" << sha256_hex << "\""
         << ",\"chunk_counts\":";
    WriteChunkCountsJson(json, kind_counts);
    json << "}\n";
    out << json.str();
    return kExitSuccess;
}

[[nodiscard]] int RunExportPackage(
    const std::span<const std::string_view> args,
    std::ostream& out,
    std::ostream& err)
{
    std::optional<std::filesystem::path> pkg_path;
    std::optional<std::filesystem::path> out_dir;

    for (std::size_t i = 0U; i < args.size(); ++i)
    {
        const std::string_view arg = args[i];
        if (arg == "--out-dir")
        {
            if (out_dir.has_value() || i + 1U >= args.size())
            {
                err << "omega_assetc: invalid or duplicate --out-dir option\n";
                return kExitUsageError;
            }
            out_dir = std::filesystem::path(args[++i]);
        }
        else if (!arg.empty() && arg.front() == '-')
        {
            err << "omega_assetc: unknown option for export-package\n";
            return kExitUsageError;
        }
        else
        {
            if (pkg_path.has_value())
            {
                err << "omega_assetc: unexpected extra positional argument for export-package\n";
                return kExitUsageError;
            }
            pkg_path = std::filesystem::path(arg);
        }
    }

    if (!pkg_path.has_value() || !out_dir.has_value())
    {
        err << "omega_assetc: export-package requires <pkg.oocook> and --out-dir <dir>\n";
        return kExitUsageError;
    }

    const asset::CookedContainerLimits defaults{};
    const auto raw_bytes = ReadRegularFileBounded(*pkg_path, defaults.maximum_package_bytes);
    if (!raw_bytes)
    {
        switch (raw_bytes.error())
        {
        case ReadFileError::UnsafeOrNonRegular:
            err << "omega_assetc: "
                << asset::CookedContainerErrorMessage(asset::CookedContainerErrorCode::UnsafePath)
                << '\n';
            return kExitIoOrUnsafePath;
        case ReadFileError::TooLarge:
            err << "omega_assetc: "
                << asset::CookedContainerErrorMessage(
                       asset::CookedContainerErrorCode::BudgetExceeded)
                << '\n';
            return kExitValidationFailed;
        case ReadFileError::IoFailed:
            err << "omega_assetc: "
                << asset::CookedContainerErrorMessage(asset::CookedContainerErrorCode::IoError)
                << '\n';
            return kExitIoOrUnsafePath;
        }
        return kExitIoOrUnsafePath;
    }

    const auto package = asset::DeserializeCookedPackage(*raw_bytes, defaults);
    if (!package)
    {
        err << "omega_assetc: " << package.error().message << '\n';
        return ExitCodeForContainerError(package.error().code);
    }

    if (!VerifyPathChain(
            *out_dir, /*allow_missing_leaf=*/true, /*expect_directory_if_exists=*/true))
    {
        err << "omega_assetc: export output directory is unsafe or unavailable\n";
        return kExitIoOrUnsafePath;
    }

    // Build and self-validate every export artifact in memory before writing
    // anything to disk so a mid-package error leaves zero partial files.
    struct StagedExport final
    {
        std::string filename;
        std::vector<std::byte> bytes;
    };
    std::vector<StagedExport> staged;
    std::uint64_t exported_glb = 0U;
    std::uint64_t exported_wav = 0U;
    std::uint64_t skipped_chunks = 0U;

    for (std::size_t index = 0U; index < package->chunks.size(); ++index)
    {
        const asset::CookedChunkPayload& payload = package->chunks[index].payload;
        const std::string stem = FormatChunkFileStem(index);

        switch (asset::CookedChunkKindOf(payload))
        {
        case asset::CookedChunkKind::SpatialMesh:
        {
            const auto& mesh = std::get<asset::SpatialMeshIR>(payload);
            auto glb = asset::ExportSpatialMeshToGlb(mesh);
            if (!glb)
            {
                err << "omega_assetc: failed to export spatial mesh chunk to glb\n";
                return kExitValidationFailed;
            }
            if (const auto valid = asset::ValidateGlbContainer(*glb); !valid)
            {
                err << "omega_assetc: exported spatial mesh glb failed self-validation\n";
                return kExitValidationFailed;
            }
            staged.push_back(StagedExport{.filename = stem + ".glb", .bytes = std::move(*glb)});
            ++exported_glb;
            break;
        }
        case asset::CookedChunkKind::Model:
        {
            const auto& model = std::get<asset::ModelIR>(payload);
            auto glb = model.skeleton.has_value()
                           ? asset::ExportSkinnedModelToGlb(
                                 asset::SkinnedModelGlbInput{.model = model})
                           : asset::ExportModelToGlb(model);
            if (!glb)
            {
                err << "omega_assetc: failed to export model chunk to glb\n";
                return kExitValidationFailed;
            }
            if (const auto valid = asset::ValidateGlbContainer(*glb); !valid)
            {
                err << "omega_assetc: exported model glb failed self-validation\n";
                return kExitValidationFailed;
            }
            staged.push_back(StagedExport{.filename = stem + ".glb", .bytes = std::move(*glb)});
            ++exported_glb;
            break;
        }
        case asset::CookedChunkKind::MonoPcm16:
        {
            const auto& audio = std::get<asset::MonoPcm16IR>(payload);
            auto wav = asset::ExportMonoPcm16ToWav(audio);
            if (!wav)
            {
                err << "omega_assetc: failed to export mono pcm16 chunk to wav\n";
                return kExitValidationFailed;
            }
            if (const auto valid = asset::ValidateAndReadWavMonoPcm16(*wav); !valid)
            {
                err << "omega_assetc: exported wav failed self-validation\n";
                return kExitValidationFailed;
            }
            staged.push_back(StagedExport{.filename = stem + ".wav", .bytes = std::move(*wav)});
            ++exported_wav;
            break;
        }
        case asset::CookedChunkKind::MaterialCatalog:
        case asset::CookedChunkKind::TextureStorage:
        case asset::CookedChunkKind::AnimationClip:
        case asset::CookedChunkKind::SceneManifest:
        case asset::CookedChunkKind::UiLayout:
            ++skipped_chunks;
            break;
        }
    }

    if (!EnsureSafeOutputDirectory(*out_dir))
    {
        err << "omega_assetc: export output directory is unsafe or unavailable\n";
        return kExitIoOrUnsafePath;
    }

    for (const StagedExport& item : staged)
    {
        const auto write_res = WriteFileAtomic(*out_dir / item.filename, item.bytes);
        if (!write_res)
        {
            err << "omega_assetc: failed to write exported file\n";
            return kExitIoOrUnsafePath;
        }
    }

    std::ostringstream json;
    json << "{\"schema_version\":1,\"command\":\"export-package\""
         << ",\"chunk_count\":" << package->chunks.size()
         << ",\"exported_glb\":" << exported_glb
         << ",\"exported_wav\":" << exported_wav
         << ",\"skipped_chunks\":" << skipped_chunks << "}\n";
    out << json.str();
    return kExitSuccess;
}

[[nodiscard]] int ExitCodeForGameDataOpenError(const content::GameDataErrorCode code) noexcept
{
    switch (code)
    {
    case content::GameDataErrorCode::MountFailed:
    case content::GameDataErrorCode::ReadFailed:
    case content::GameDataErrorCode::MissingRequiredFile:
        return kExitIoOrUnsafePath;
    case content::GameDataErrorCode::InvalidConfiguration:
    case content::GameDataErrorCode::ForeignService:
    case content::GameDataErrorCode::UnsupportedBuild:
    case content::GameDataErrorCode::InvalidLevelCode:
    case content::GameDataErrorCode::MalformedArchive:
    case content::GameDataErrorCode::DecodeFailed:
        return kExitValidationFailed;
    }
    return kExitValidationFailed;
}

[[nodiscard]] int ExitCodeForTextureStoreError(
    const content::LevelTextureStoreErrorCode code) noexcept
{
    return code == content::LevelTextureStoreErrorCode::ReadFailed
        ? kExitIoOrUnsafePath
        : kExitValidationFailed;
}

[[nodiscard]] int RunCookLevel(
    const std::span<const std::string_view> args,
    std::ostream& out,
    std::ostream& err)
{
    constexpr std::size_t kDefaultMaxTextures = 16U;
    constexpr std::size_t kDefaultMaxAudio = 16U;
    constexpr std::size_t kMaxCookLevelMediaLimit = 256U;

    std::optional<std::filesystem::path> input_path;
    std::optional<std::string> level_code;
    std::optional<std::filesystem::path> output_path;
    std::optional<std::size_t> max_textures;
    std::optional<std::size_t> max_audio;

    for (std::size_t i = 0U; i < args.size(); ++i)
    {
        const std::string_view arg = args[i];
        if (arg == "--level")
        {
            if (level_code.has_value() || i + 1U >= args.size() || args[i + 1U].empty())
            {
                err << "omega_assetc: invalid or duplicate --level option\n";
                return kExitUsageError;
            }
            level_code = std::string(args[++i]);
        }
        else if (arg == "--output")
        {
            if (output_path.has_value() || i + 1U >= args.size() || args[i + 1U].empty())
            {
                err << "omega_assetc: invalid or duplicate --output option\n";
                return kExitUsageError;
            }
            output_path = std::filesystem::path(args[++i]);
        }
        else if (arg == "--max-textures")
        {
            if (max_textures.has_value() || i + 1U >= args.size())
            {
                err << "omega_assetc: invalid or duplicate --max-textures option\n";
                return kExitUsageError;
            }
            std::size_t parsed = 0U;
            if (!ParseBoundedUint(args[++i], kMaxCookLevelMediaLimit, parsed))
            {
                err << "omega_assetc: --max-textures must be an integer in 0..256\n";
                return kExitUsageError;
            }
            max_textures = parsed;
        }
        else if (arg == "--max-audio")
        {
            if (max_audio.has_value() || i + 1U >= args.size())
            {
                err << "omega_assetc: invalid or duplicate --max-audio option\n";
                return kExitUsageError;
            }
            std::size_t parsed = 0U;
            if (!ParseBoundedUint(args[++i], kMaxCookLevelMediaLimit, parsed))
            {
                err << "omega_assetc: --max-audio must be an integer in 0..256\n";
                return kExitUsageError;
            }
            max_audio = parsed;
        }
        else if (!arg.empty() && arg.front() == '-')
        {
            err << "omega_assetc: unknown option for cook-level\n";
            return kExitUsageError;
        }
        else
        {
            if (input_path.has_value() || arg.empty())
            {
                err << "omega_assetc: unexpected positional argument for cook-level\n";
                return kExitUsageError;
            }
            input_path = std::filesystem::path(arg);
        }
    }

    if (!input_path.has_value() || !level_code.has_value() || !output_path.has_value())
    {
        err << "omega_assetc: cook-level requires <data-root-or-iso>, --level <CODE>, and --output <pkg.oocook>\n";
        return kExitUsageError;
    }

    const bool input_is_dir = VerifyPathChain(
        *input_path, /*allow_missing_leaf=*/false, /*expect_directory_if_exists=*/true);
    const bool input_is_file = !input_is_dir && VerifyPathChain(
        *input_path, /*allow_missing_leaf=*/false, /*expect_directory_if_exists=*/false);
    if (!input_is_dir && !input_is_file)
    {
        err << "omega_assetc: cook-level input is unsafe or unavailable\n";
        return kExitIoOrUnsafePath;
    }

    const bool output_safe_file = VerifyPathChain(
        *output_path, /*allow_missing_leaf=*/true, /*expect_directory_if_exists=*/false);
    if (!output_safe_file)
    {
        if (input_is_dir &&
            VerifyPathChain(
                *output_path, /*allow_missing_leaf=*/true, /*expect_directory_if_exists=*/true) &&
            PathIsEqualOrDescendantOf(*output_path, *input_path))
        {
            err << "omega_assetc: cook-level --output must not be inside or identical to the input directory\n";
            return kExitUsageError;
        }
        err << "omega_assetc: output package path is unsafe or non-regular\n";
        return kExitIoOrUnsafePath;
    }

    if (PathsResolveIdentical(*input_path, *output_path))
    {
        err << "omega_assetc: cook-level input and --output paths must be distinct\n";
        return kExitUsageError;
    }
    if (input_is_dir && PathIsEqualOrDescendantOf(*output_path, *input_path))
    {
        err << "omega_assetc: cook-level --output must not be inside or identical to the input directory\n";
        return kExitUsageError;
    }

    const std::size_t max_textures_limit = max_textures.value_or(kDefaultMaxTextures);
    const std::size_t max_audio_limit = max_audio.value_or(kDefaultMaxAudio);

    auto service = content::GameDataService::Open({.root = *input_path});
    if (!service)
    {
        err << "omega_assetc: cook-level failed to open game data ("
            << content::GameDataErrorCodeName(service.error().code) << ")\n";
        return ExitCodeForGameDataOpenError(service.error().code);
    }

    auto manifest = service->LoadLevelManifest(*level_code);
    if (!manifest)
    {
        err << "omega_assetc: cook-level failed to load level manifest ("
            << content::GameDataErrorCodeName(manifest.error().code) << ")\n";
        return kExitValidationFailed;
    }

    auto content = service->LoadLevelContent(*manifest);
    if (!content)
    {
        err << "omega_assetc: cook-level failed to load level content ("
            << content::GameDataErrorCodeName(content.error().code) << ")\n";
        return kExitValidationFailed;
    }

    asset::CookedAssetPackage package{};
    for (std::size_t i = 0U; i < content->spatial.terrain_cells.size(); ++i)
    {
        package.chunks.push_back(asset::CookedAssetChunk{
            .key = "level/cell_" + Format4Digits(i) + "/spatial",
            .payload = std::move(content->spatial.terrain_cells[i]),
        });
    }
    for (std::size_t i = 0U; i < content->material_catalogs.terrain_cells.size(); ++i)
    {
        package.chunks.push_back(asset::CookedAssetChunk{
            .key = "level/cell_" + Format4Digits(i) + "/materials",
            .payload = std::move(content->material_catalogs.terrain_cells[i]),
        });
    }

    std::size_t textures_available = 0U;
    std::size_t textures_cooked = 0U;
    {
        auto tex_store = content::LevelTextureStore::Open(*service, *manifest);
        if (!tex_store)
        {
            err << "omega_assetc: cook-level failed to open level texture store ("
                << content::LevelTextureStoreErrorCodeName(tex_store.error().code) << ")\n";
            return ExitCodeForTextureStoreError(tex_store.error().code);
        }
        textures_available = tex_store->size();
        if (max_textures_limit > 0U)
        {
            const std::size_t tex_count = std::min(tex_store->size(), max_textures_limit);
            for (std::size_t i = 0U; i < tex_count; ++i)
            {
                const auto handle = tex_store->HandleAt(i);
                if (!handle)
                {
                    err << "omega_assetc: cook-level failed to resolve level texture handle ("
                        << content::LevelTextureStoreErrorCodeName(handle.error().code) << ")\n";
                    return ExitCodeForTextureStoreError(handle.error().code);
                }
                auto loaded = tex_store->Load(*service, *handle);
                if (!loaded)
                {
                    err << "omega_assetc: cook-level failed to load level texture ("
                        << content::LevelTextureStoreErrorCodeName(loaded.error().code) << ")\n";
                    return ExitCodeForTextureStoreError(loaded.error().code);
                }
                package.chunks.push_back(asset::CookedAssetChunk{
                    .key = "level/texture_" + Format4Digits(textures_cooked),
                    .payload = std::move(loaded->storage),
                });
                ++textures_cooked;
            }
        }
    }

    std::size_t audio_clips_cooked = 0U;
    bool audio_truncated = false;
    if (max_audio_limit > 0U)
    {
        auto audio_catalog = service->LoadLevelAudioClips(*level_code, max_audio_limit);
        if (!audio_catalog)
        {
            err << "omega_assetc: cook-level failed to load level audio clips ("
                << content::GameDataErrorCodeName(audio_catalog.error().code) << ")\n";
            return kExitValidationFailed;
        }
        audio_truncated = audio_catalog->truncated_by_max_clips;
        for (content::LevelAudioClipEntry& clip : audio_catalog->clips)
        {
            package.chunks.push_back(asset::CookedAssetChunk{
                .key = "level/audio_" + Format4Digits(audio_clips_cooked),
                .payload = std::move(clip.pcm),
            });
            ++audio_clips_cooked;
        }
    }

    const asset::CookedContainerLimits defaults{};
    const auto serialized = asset::SerializeCookedPackage(package, defaults);
    if (!serialized)
    {
        err << "omega_assetc: " << serialized.error().message << '\n';
        return ExitCodeForContainerError(serialized.error().code);
    }

    const auto verified = asset::DeserializeCookedPackage(*serialized, defaults);
    if (!verified)
    {
        err << "omega_assetc: cooked level package failed self-verification ("
            << verified.error().message << ")\n";
        return ExitCodeForContainerError(verified.error().code);
    }

    const auto written = WriteFileAtomic(*output_path, *serialized);
    if (!written)
    {
        err << "omega_assetc: "
            << asset::CookedContainerErrorMessage(
                   written.error() == WriteFileError::UnsafePath
                       ? asset::CookedContainerErrorCode::UnsafePath
                       : asset::CookedContainerErrorCode::IoError)
            << '\n';
        return kExitIoOrUnsafePath;
    }

    ChunkKindCounts kind_counts{};
    for (const asset::CookedAssetChunk& chunk : verified->chunks)
        TallyChunkKind(chunk.payload, kind_counts);
    const std::string sha256_hex = HexEncode(asset::ComputeCookedSha256(*serialized));

    std::ostringstream json;
    json << "{\"schema_version\":1,\"command\":\"cook-level\""
         << ",\"chunk_count\":" << verified->chunks.size()
         << ",\"chunk_counts\":";
    WriteChunkCountsJson(json, kind_counts);
    json << ",\"textures_available\":" << textures_available
         << ",\"textures_cooked\":" << textures_cooked
         << ",\"audio_clips_cooked\":" << audio_clips_cooked
         << ",\"audio_truncated\":" << (audio_truncated ? "true" : "false")
         << ",\"package_bytes\":" << serialized->size()
         << ",\"sha256\":\"" << sha256_hex << "\"}\n";
    out << json.str();
    return kExitSuccess;
}
} // namespace

int RunAssetcCli(
    const std::span<const std::string_view> args,
    std::ostream& out,
    std::ostream& err) noexcept
{
    try
    {
        if (args.empty())
        {
            err << "omega_assetc: missing subcommand (use --help)\n";
            return kExitUsageError;
        }

        const std::string_view cmd = args[0U];
        if (cmd == "--help" || cmd == "-h")
        {
            if (args.size() != 1U)
            {
                err << "omega_assetc: unexpected arguments with --help\n";
                return kExitUsageError;
            }
            PrintUsage(out);
            return kExitSuccess;
        }

        const auto rest = args.subspan(1U);
        if (cmd == "cook-tree")
            return RunCookTree(rest, out, err);
        if (cmd == "cook-scene")
            return RunCookScene(rest, out, err);
        if (cmd == "cook-glb")
            return RunCookGlb(rest, out, err);
        if (cmd == "cook-level")
            return RunCookLevel(rest, out, err);
        if (cmd == "verify-package")
            return RunVerifyPackage(rest, out, err);
        if (cmd == "inspect-package")
            return RunInspectPackage(rest, out, err);
        if (cmd == "export-package")
            return RunExportPackage(rest, out, err);

        err << "omega_assetc: unknown subcommand\n";
        return kExitUsageError;
    }
    catch (const std::bad_alloc&)
    {
        err << "omega_assetc: memory allocation failed\n";
        return kExitIoOrUnsafePath;
    }
    catch (...)
    {
        err << "omega_assetc: unexpected internal error\n";
        return kExitIoOrUnsafePath;
    }
}
} // namespace omega::assetc
