#include "assetc_commands.h"

#include "omega/asset/cooked_asset_container.h"
#include "omega/asset/decode.h"
#include "omega/asset/interchange_exporters.h"
#include "omega/asset/project_scene_source.h"
#include "omega/content/asset_importer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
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
// symlink, junction, reparse point, or non-directory intermediate component.
[[nodiscard]] bool VerifyPathChain(
    const std::filesystem::path& raw_path,
    const bool allow_missing_leaf,
    const bool expect_directory_if_exists) noexcept
{
    if (raw_path.empty())
        return false;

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
    }
}

void WriteChunkCountsJson(std::ostringstream& oss, const ChunkKindCounts& counts)
{
    oss << "{\"spatial_mesh\":" << counts.spatial_mesh
        << ",\"material_catalog\":" << counts.material_catalog
        << ",\"texture_storage\":" << counts.texture_storage
        << ",\"mono_pcm16\":" << counts.mono_pcm16
        << ",\"model\":" << counts.model << '}';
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

void PrintUsage(std::ostream& out)
{
    out << "Usage:\n"
        << "  omega_assetc cook-tree <source-dir> --output <pkg.oocook> [--strict]\n"
        << "  omega_assetc cook-scene <scene.ooscene> --output <pkg.oocook>\n"
        << "  omega_assetc verify-package <pkg.oocook>\n"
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

    for (const DiscoveredFile& file : *files)
    {
        const std::string ext = PathToUtf8Generic(file.full_path.extension());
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

        if (package.chunks.size() >= defaults.maximum_chunks)
        {
            err << "omega_assetc: "
                << asset::CookedContainerErrorMessage(asset::CookedContainerErrorCode::BudgetExceeded)
                << '\n';
            return kExitValidationFailed;
        }

        std::string key = MakeCanonicalAssetKey(file.relative_posix, used_keys);
        const std::uint64_t payload_est = EstimatePayloadWireBytes(*payload);
        const std::uint64_t dir_entry_bytes = SaturatingAdd(21ULL, key.size());
        const std::uint64_t next_payload_bytes = SaturatingAdd(running_payload_bytes, payload_est);
        const std::uint64_t next_package_bytes =
            SaturatingAdd(running_package_bytes, SaturatingAdd(dir_entry_bytes, payload_est));
        if (next_payload_bytes > defaults.maximum_payload_bytes ||
            next_package_bytes > defaults.maximum_package_bytes)
        {
            err << "omega_assetc: "
                << asset::CookedContainerErrorMessage(asset::CookedContainerErrorCode::BudgetExceeded)
                << '\n';
            return kExitValidationFailed;
        }

        running_payload_bytes = next_payload_bytes;
        running_package_bytes = next_package_bytes;
        used_keys.insert(key);
        TallyChunkKind(*payload, kind_counts);
        package.chunks.push_back(asset::CookedAssetChunk{
            .key = std::move(key),
            .payload = std::move(*payload),
        });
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

[[nodiscard]] int RunCookScene(
    const std::span<const std::string_view> args,
    std::ostream& out,
    std::ostream& err)
{
    std::optional<std::filesystem::path> scene_path;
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
         << ",\"tones\":" << parsed->tones.size() << "}}\n";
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
            auto glb = asset::ExportModelToGlb(model);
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
        if (cmd == "verify-package")
            return RunVerifyPackage(rest, out, err);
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
