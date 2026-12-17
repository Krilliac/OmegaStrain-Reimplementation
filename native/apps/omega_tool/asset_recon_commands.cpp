#include "asset_recon_commands.h"

#include "omega/asset/cooked_asset_container.h"
#include "omega/asset/decode.h"
#include "omega/asset/interchange_exporters.h"
#include "omega/asset/project_scene_source.h"
#include "omega/content/asset_reconnaissance.h"
#include "omega/content/game_data_service.h"
#include "omega/content/level_render_bridge.h"
#include "omega/retail/pop_game_objects_decoder.h"
#include "omega/retail/vum_visual_geometry_decoder.h"
#include "omega/runtime/canonical_level_viewer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace omega::tool
{
namespace
{
constexpr std::uint64_t kMaxInspectFileBytes = 64ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kMaxBatchExportGlbBytes = 128ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMaxPrivateJsonlBytes = 128ULL * 1024ULL * 1024ULL;
constexpr std::uint32_t kCheckerTextureDimension = 16U;

[[nodiscard]] std::string PathToUtf8Generic(const std::filesystem::path& path)
{
    const std::u8string u8 = path.generic_u8string();
    std::string out;
    out.reserve(u8.size());
    for (const char8_t ch : u8)
        out.push_back(static_cast<char>(ch));
    return out;
}

[[nodiscard]] bool PathsResolveSameFile(
    const std::filesystem::path& lhs,
    const std::filesystem::path& rhs) noexcept
{
    try
    {
        if (lhs.empty() || rhs.empty())
            return false;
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

[[nodiscard]] bool IsNonLinkRegularType(const std::filesystem::file_status status) noexcept
{
    return status.type() == std::filesystem::file_type::regular;
}

[[nodiscard]] bool IsNonLinkDirectoryType(const std::filesystem::file_status status) noexcept
{
    return status.type() == std::filesystem::file_type::directory;
}

// Walks every existing ancestor component of `raw_path` from root downward
// using `symlink_status` without following symlinks or NTFS junctions.
// Borrows raw_path and optional exception flag; no ownership transfers or shared state.
// Writes the flag only on a contained exception; callers initialize it before checking.
[[nodiscard]] bool VerifyPathChain(
    const std::filesystem::path& raw_path,
    const bool allow_missing_leaf,
    const bool expect_directory_if_exists,
    bool* const contained_exception = nullptr) noexcept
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
        if (contained_exception != nullptr)
            *contained_exception = true;
        return false;
    }
}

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

enum class WriteFileFailure : std::uint8_t
{
    UnsafePath = 0U,
    IoFailed,
};

[[nodiscard]] std::expected<void, WriteFileFailure> WriteFileAtomic(
    const std::filesystem::path& path, const std::span<const std::byte> bytes)
{
    if (path.empty())
        return std::unexpected(WriteFileFailure::UnsafePath);
    const std::filesystem::path filename = path.filename();
    if (filename.empty() || filename == "." || filename == "..")
        return std::unexpected(WriteFileFailure::UnsafePath);

    if (!VerifyPathChain(path, /*allow_missing_leaf=*/true, /*expect_directory_if_exists=*/false))
        return std::unexpected(WriteFileFailure::UnsafePath);

    static std::atomic<std::uint64_t> temp_counter{0U};
    const std::uint64_t stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::uint64_t seq = temp_counter.fetch_add(1U, std::memory_order_relaxed);
    std::filesystem::path temp_path = path;
    temp_path += ".omegatool.tmp." + std::to_string(stamp) + "." + std::to_string(seq);

    std::error_code ec;
    const auto temp_status = std::filesystem::symlink_status(temp_path, ec);
    if (!ec && temp_status.type() != std::filesystem::file_type::not_found)
        return std::unexpected(WriteFileFailure::UnsafePath);

    {
        std::ofstream output(temp_path, std::ios::binary | std::ios::trunc);
        if (!output)
            return std::unexpected(WriteFileFailure::IoFailed);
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
            return std::unexpected(WriteFileFailure::IoFailed);
        }
    }

    if (!VerifyPathChain(path, /*allow_missing_leaf=*/true, /*expect_directory_if_exists=*/false))
    {
        std::error_code cleanup_ec;
        std::filesystem::remove(temp_path, cleanup_ec);
        return std::unexpected(WriteFileFailure::UnsafePath);
    }

    ec.clear();
    std::filesystem::rename(temp_path, path, ec);
    if (ec)
    {
        std::error_code cleanup_ec;
        std::filesystem::remove(temp_path, cleanup_ec);
        return std::unexpected(WriteFileFailure::IoFailed);
    }
    return {};
}

[[nodiscard]] std::string FormatMeshGlbFilename(const std::size_t index)
{
    std::ostringstream oss;
    oss << "mesh_" << std::setw(4) << std::setfill('0') << index << ".glb";
    return oss.str();
}

// Deterministic project-authored 16x16 RGBA8 neutral architectural checker texture.
[[nodiscard]] std::vector<std::uint8_t> BuildProceduralCheckerRgba8()
{
    std::vector<std::uint8_t> rgba(
        static_cast<std::size_t>(kCheckerTextureDimension) * kCheckerTextureDimension * 4U);
    for (std::uint32_t y = 0U; y < kCheckerTextureDimension; ++y)
    {
        for (std::uint32_t x = 0U; x < kCheckerTextureDimension; ++x)
        {
            const std::size_t off =
                (static_cast<std::size_t>(y) * kCheckerTextureDimension + x) * 4U;
            const bool is_border = (x == 0U || y == 0U || x == kCheckerTextureDimension - 1U ||
                                    y == kCheckerTextureDimension - 1U);
            const bool light_tile = (((x / 4U) + (y / 4U)) % 2U) == 0U;
            if (is_border)
            {
                rgba[off + 0U] = 96U;
                rgba[off + 1U] = 104U;
                rgba[off + 2U] = 114U;
                rgba[off + 3U] = 255U;
            }
            else if (light_tile)
            {
                rgba[off + 0U] = 206U;
                rgba[off + 1U] = 212U;
                rgba[off + 2U] = 218U;
                rgba[off + 3U] = 255U;
            }
            else
            {
                rgba[off + 0U] = 142U;
                rgba[off + 1U] = 150U;
                rgba[off + 2U] = 160U;
                rgba[off + 3U] = 255U;
            }
        }
    }
    return rgba;
}

struct BoundedBounds3 final
{
    bool has_points = false;
    double min_x = 0.0;
    double min_y = 0.0;
    double min_z = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;
    double max_z = 0.0;

    void Include(const asset::Float3IR& point) noexcept
    {
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z))
            return;
        const auto x = static_cast<double>(point.x);
        const auto y = static_cast<double>(point.y);
        const auto z = static_cast<double>(point.z);
        if (!has_points)
        {
            has_points = true;
            min_x = max_x = x;
            min_y = max_y = y;
            min_z = max_z = z;
            return;
        }
        min_x = std::min(min_x, x);
        min_y = std::min(min_y, y);
        min_z = std::min(min_z, z);
        max_x = std::max(max_x, x);
        max_y = std::max(max_y, y);
        max_z = std::max(max_z, z);
    }
};

[[nodiscard]] std::string_view DecodeErrorToken(const asset::DecodeErrorCode code) noexcept
{
    switch (code)
    {
    case asset::DecodeErrorCode::Truncated:
        return "truncated";
    case asset::DecodeErrorCode::Malformed:
        return "malformed";
    case asset::DecodeErrorCode::Overflow:
        return "overflow";
    case asset::DecodeErrorCode::LimitExceeded:
        return "limit_exceeded";
    case asset::DecodeErrorCode::UnsupportedVariant:
        return "unsupported_variant";
    case asset::DecodeErrorCode::InvalidReference:
        return "invalid_reference";
    case asset::DecodeErrorCode::DuplicateReference:
        return "duplicate_reference";
    }
    return "malformed";
}

[[nodiscard]] std::string EscapeJsonString(const std::string_view input)
{
    std::string escaped;
    escaped.reserve(input.size() + 4U);
    for (const char ch : input)
    {
        const auto byte = static_cast<unsigned char>(ch);
        switch (ch)
        {
        case '"':
            escaped.append("\\\"");
            break;
        case '\\':
            escaped.append("\\\\");
            break;
        case '\b':
            escaped.append("\\b");
            break;
        case '\f':
            escaped.append("\\f");
            break;
        case '\n':
            escaped.append("\\n");
            break;
        case '\r':
            escaped.append("\\r");
            break;
        case '\t':
            escaped.append("\\t");
            break;
        default:
            if (byte < 0x20U || byte >= 0x7FU)
            {
                constexpr char kHex[] = "0123456789abcdef";
                escaped.append("\\u00");
                escaped.push_back(kHex[(byte >> 4U) & 0x0FU]);
                escaped.push_back(kHex[byte & 0x0FU]);
            }
            else
            {
                escaped.push_back(ch);
            }
            break;
        }
    }
    return escaped;
}

void WriteBoundsJsonField(std::ostringstream& out,
                          const std::string_view min_key,
                          const std::string_view max_key,
                          const BoundedBounds3& bounds)
{
    out << ",\"" << min_key << "\":";
    if (!bounds.has_points)
    {
        out << "null,\"" << max_key << "\":null";
        return;
    }
    out << std::fixed << std::setprecision(6) << '[' << bounds.min_x << ',' << bounds.min_y << ','
        << bounds.min_z << "],\"" << max_key << "\":[" << bounds.max_x << ',' << bounds.max_y << ','
        << bounds.max_z << ']';
}

enum class FileReadFailure : std::uint8_t
{
    NotFoundOrUnreadable,
    UnsafeOrNonRegular,
    SizeLimitExceeded,
    ShortOrConcurrentChange,
};

[[nodiscard]] std::string_view FileReadFailureToken(const FileReadFailure failure) noexcept
{
    switch (failure)
    {
    case FileReadFailure::NotFoundOrUnreadable:
        return "file_unreadable";
    case FileReadFailure::UnsafeOrNonRegular:
        return "unsafe_or_non_regular_file";
    case FileReadFailure::SizeLimitExceeded:
        return "file_size_limit_exceeded";
    case FileReadFailure::ShortOrConcurrentChange:
        return "file_read_integrity_failure";
    }
    return "file_unreadable";
}

[[nodiscard]] std::expected<std::vector<std::byte>, FileReadFailure> ReadRegularFileBounded(
    const std::filesystem::path& path, const std::uint64_t max_bytes)
{
    if (!VerifyPathChain(path, /*allow_missing_leaf=*/false, /*expect_directory_if_exists=*/false))
    {
        std::error_code ec;
        const std::filesystem::file_status status = std::filesystem::symlink_status(path, ec);
        if (ec || status.type() == std::filesystem::file_type::not_found)
            return std::unexpected(FileReadFailure::NotFoundOrUnreadable);
        return std::unexpected(FileReadFailure::UnsafeOrNonRegular);
    }

    std::error_code ec;
    const std::uintmax_t raw_size = std::filesystem::file_size(path, ec);
    if (ec)
        return std::unexpected(FileReadFailure::NotFoundOrUnreadable);
    if (static_cast<std::uint64_t>(raw_size) > max_bytes ||
        raw_size > static_cast<std::uintmax_t>(std::numeric_limits<std::size_t>::max()) ||
        raw_size > static_cast<std::uintmax_t>(std::numeric_limits<std::streamsize>::max()))
    {
        return std::unexpected(FileReadFailure::SizeLimitExceeded);
    }

    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        return std::unexpected(FileReadFailure::NotFoundOrUnreadable);

    std::vector<std::byte> bytes(static_cast<std::size_t>(raw_size));
    if (!bytes.empty())
    {
        stream.read(reinterpret_cast<char*>(bytes.data()),
                    static_cast<std::streamsize>(bytes.size()));
        if (!stream || stream.gcount() != static_cast<std::streamsize>(bytes.size()))
            return std::unexpected(FileReadFailure::ShortOrConcurrentChange);
    }

    char extra = 0;
    if (stream.read(&extra, 1))
        return std::unexpected(FileReadFailure::ShortOrConcurrentChange);

    return bytes;
}

[[nodiscard]] bool WritePrivateJsonl(const std::filesystem::path& path,
                                     const content::AssetReconPrivateReport& private_report)
{
    try
    {
        std::string payload;
        for (const content::AssetReconPrivateRecord& rec : private_report.records)
        {
            std::ostringstream line;
            line << "{\"owner_private_non_public\":true,\"virtual_path\":\""
                 << EscapeJsonString(rec.owner_private_virtual_path) << "\",\"depth\":"
                 << rec.depth << ",\"byte_size\":" << rec.byte_size << ",\"family\":\""
                 << content::AssetFormatFamilyName(rec.family) << "\",\"outcome\":\""
                 << content::AssetReconOutcomeName(rec.outcome) << "\",\"size_bucket\":\""
                 << content::AssetReconSizeBucketName(rec.size_bucket)
                 << "\",\"magic_prefix_class\":\""
                 << content::AssetReconMagicPrefixClassName(rec.magic_prefix_class)
                 << "\",\"is_container\":" << (rec.is_container ? "true" : "false")
                 << ",\"diagnostic_token\":\"" << EscapeJsonString(rec.diagnostic_token)
                 << "\"}\n";
            const std::string line_str = line.str();
            if (line_str.size() > kMaxPrivateJsonlBytes - payload.size())
                return false;
            payload.append(line_str);
        }

        const auto bytes = std::as_bytes(
            std::span<const char>{payload.data(), payload.size()});
        return WriteFileAtomic(path, bytes).has_value();
    }
    catch (...)
    {
        return false;
    }
}
} // namespace

int AssetReconTree(const std::filesystem::path& root,
                   const std::optional<std::filesystem::path>& private_jsonl_path)
{
    std::error_code ec;
    const std::filesystem::file_status root_status = std::filesystem::symlink_status(root, ec);
    if (ec)
    {
        std::cerr << "asset-recon-tree: root directory unavailable [root_unreadable]\n";
        return 1;
    }
    if (std::filesystem::is_symlink(root_status) ||
        root_status.type() != std::filesystem::file_type::directory)
    {
        std::cerr << "asset-recon-tree: root must be a plain directory [unsafe_root]\n";
        return 1;
    }

    if (private_jsonl_path.has_value())
    {
        if (private_jsonl_path->empty())
        {
            std::cerr << "asset-recon-tree: private JSONL path must be non-empty [invalid_args]\n";
            return 64;
        }
        if (!VerifyPathChain(*private_jsonl_path, /*allow_missing_leaf=*/true,
                             /*expect_directory_if_exists=*/false))
        {
            std::cerr << "asset-recon-tree: private JSONL path is unsafe [unsafe_output]\n";
            return 1;
        }
    }

    content::AssetReconPrivateReport private_report;
    content::AssetReconPrivateReport* const private_ptr =
        private_jsonl_path.has_value() ? &private_report : nullptr;

    const auto report = content::RunAssetReconnaissanceOnDirectory(
        root, content::DefaultAssetReconLimits(), private_ptr, nullptr);
    if (!report.has_value())
    {
        std::cerr << "asset-recon-tree: reconnaissance failed [" << report.error().field_name
                  << "]\n";
        return 1;
    }
    if (!report->reconciled)
    {
        std::cerr << "asset-recon-tree: report failed reconciliation [reconciliation_failed]\n";
        return 1;
    }

    if (private_jsonl_path.has_value())
    {
        if (!WritePrivateJsonl(*private_jsonl_path, private_report))
        {
            std::cerr << "asset-recon-tree: failed writing private JSONL [private_write_failed]\n";
            return 1;
        }
    }

    std::cout << content::SerializeAssetReconPublicReportJson(*report) << '\n';
    return 0;
}

int AssetReconIso(const std::filesystem::path& iso_path,
                  const std::optional<std::filesystem::path>& private_jsonl_path)
{
    if (iso_path.empty())
    {
        std::cerr << "asset-recon-iso: ISO9660 path must be non-empty [invalid_args]\n";
        return 64;
    }
    if (private_jsonl_path.has_value() && private_jsonl_path->empty())
    {
        std::cerr << "asset-recon-iso: private JSONL path must be non-empty [invalid_args]\n";
        return 64;
    }
    if (!VerifyPathChain(iso_path, /*allow_missing_leaf=*/false,
                         /*expect_directory_if_exists=*/false))
    {
        std::cerr << "asset-recon-iso: input must be a plain regular ISO9660 file [unsafe_root]\n";
        return 1;
    }

    if (private_jsonl_path.has_value())
    {
        if (!VerifyPathChain(*private_jsonl_path, /*allow_missing_leaf=*/true,
                             /*expect_directory_if_exists=*/false))
        {
            std::cerr << "asset-recon-iso: private JSONL path is unsafe [unsafe_output]\n";
            return 1;
        }
        if (PathsResolveSameFile(iso_path, *private_jsonl_path))
        {
            std::cerr << "asset-recon-iso: private JSONL path must not collide with input ISO [invalid_args]\n";
            return 64;
        }
    }

    content::AssetReconPrivateReport private_report;
    content::AssetReconPrivateReport* const private_ptr =
        private_jsonl_path.has_value() ? &private_report : nullptr;

    const auto report = content::RunAssetReconnaissanceOnIso(
        iso_path, content::DefaultAssetReconLimits(), private_ptr, nullptr);
    if (!report.has_value())
    {
        std::cerr << "asset-recon-iso: reconnaissance failed [" << report.error().field_name
                  << "]\n";
        return 1;
    }
    if (!report->reconciled)
    {
        std::cerr << "asset-recon-iso: report failed reconciliation [reconciliation_failed]\n";
        return 1;
    }

    if (private_jsonl_path.has_value())
    {
        if (!WritePrivateJsonl(*private_jsonl_path, private_report))
        {
            std::cerr << "asset-recon-iso: failed writing private JSONL [private_write_failed]\n";
            return 1;
        }
    }

    std::cout << content::SerializeAssetReconPublicReportJson(*report) << '\n';
    return 0;
}

int VumVisualInspectFile(const std::filesystem::path& path)
{
    const auto bytes = ReadRegularFileBounded(path, kMaxInspectFileBytes);
    if (!bytes.has_value())
    {
        std::cerr << "vum-visual-inspect-file: unable to read input ["
                  << FileReadFailureToken(bytes.error()) << "]\n";
        return 1;
    }

    const auto decoded = retail::DecodeVumVisualGeometry(*bytes);
    if (!decoded.has_value())
    {
        std::cerr << "vum-visual-inspect-file: decode failed ["
                  << DecodeErrorToken(decoded.error().code) << "]\n";
        return 2;
    }

    std::uint64_t total_vertices = 0U;
    std::uint64_t total_triangles = 0U;
    BoundedBounds3 bounds{};
    for (const retail::VumVisualMeshIR& mesh : decoded->meshes)
    {
        total_vertices += static_cast<std::uint64_t>(mesh.positions.size());
        total_triangles += static_cast<std::uint64_t>(mesh.triangle_indices.size() / 3U);
        for (const asset::Float3IR& position : mesh.positions)
            bounds.Include(position);
    }

    std::ostringstream out;
    out << "{\"schema\":\"omega_vum_visual_inspect_v1\",\"provisional\":true,\"input_bytes\":"
        << bytes->size() << ",\"mesh_count\":" << decoded->meshes.size()
        << ",\"total_vertices\":" << total_vertices << ",\"total_triangles\":" << total_triangles;
    WriteBoundsJsonField(out, "min_bounds", "max_bounds", bounds);
    out << "}\n";
    std::cout << out.str();
    return 0;
}

int PopObjectsInspectFile(const std::filesystem::path& path)
{
    const auto bytes = ReadRegularFileBounded(path, kMaxInspectFileBytes);
    if (!bytes.has_value())
    {
        std::cerr << "pop-objects-inspect-file: unable to read input ["
                  << FileReadFailureToken(bytes.error()) << "]\n";
        return 1;
    }

    // Fail closed on non-POP files before scanning post-TER object sections.
    const bool has_pop_header =
        bytes->size() >= 12U &&
        (std::to_integer<std::uint32_t>((*bytes)[0]) |
         (std::to_integer<std::uint32_t>((*bytes)[1]) << 8U) |
         (std::to_integer<std::uint32_t>((*bytes)[2]) << 16U) |
         (std::to_integer<std::uint32_t>((*bytes)[3]) << 24U)) == 70U &&
        (*bytes)[4] == std::byte{'T'} && (*bytes)[5] == std::byte{'E'} &&
        (*bytes)[6] == std::byte{'R'} && (*bytes)[7] == std::byte{':'};
    if (!has_pop_header)
    {
        std::cerr << "pop-objects-inspect-file: decode failed [malformed]\n";
        return 2;
    }

    const auto decoded = retail::DecodePopGameObjects(*bytes);
    if (!decoded.has_value())
    {
        std::cerr << "pop-objects-inspect-file: decode failed ["
                  << DecodeErrorToken(decoded.error().code) << "]\n";
        return 2;
    }

    BoundedBounds3 npc_bounds{};
    for (const retail::PopNpcSpawn& spawn : decoded->npc_spawns)
        npc_bounds.Include(spawn.position);

    std::uint64_t nav_links_total = 0U;
    BoundedBounds3 nav_bounds{};
    for (const retail::PopNavNode& node : decoded->nav_nodes)
    {
        nav_links_total += static_cast<std::uint64_t>(node.links.size());
        nav_bounds.Include(node.position);
    }

    std::ostringstream out;
    out << "{\"schema\":\"omega_pop_objects_inspect_v1\",\"provisional\":true,\"input_bytes\":"
        << bytes->size() << ",\"npc_section_count\":" << decoded->npc_section_count
        << ",\"npc_spawns_decoded\":" << decoded->npc_spawns.size()
        << ",\"nav_node_count\":" << decoded->nav_node_count
        << ",\"nav_nodes_decoded\":" << decoded->nav_nodes.size()
        << ",\"nav_links_total\":" << nav_links_total
        << ",\"hotbox_count\":" << decoded->hotbox_count;
    WriteBoundsJsonField(out, "npc_min_bounds", "npc_max_bounds", npc_bounds);
    WriteBoundsJsonField(out, "nav_min_bounds", "nav_max_bounds", nav_bounds);
    out << "}\n";
    std::cout << out.str();
    return 0;
}

int ExportOosceneGlb(
    const std::filesystem::path& scene_path,
    const std::filesystem::path& out_dir)
{
    if (scene_path.empty() || out_dir.empty())
    {
        std::cerr << "export-ooscene-glb: scene path and --out-dir must be non-empty [invalid_args]\n";
        return 64;
    }
    if (!VerifyPathChain(out_dir, /*allow_missing_leaf=*/true, /*expect_directory_if_exists=*/true))
    {
        std::cerr << "export-ooscene-glb: output directory path is unsafe [unsafe_output]\n";
        return 1;
    }

    const asset::ProjectSceneLimits scene_limits{};
    const auto raw_bytes = ReadRegularFileBounded(scene_path, scene_limits.maximum_source_bytes);
    if (!raw_bytes.has_value())
    {
        std::cerr << "export-ooscene-glb: unable to read input ["
                  << FileReadFailureToken(raw_bytes.error()) << "]\n";
        return 1;
    }

    const std::string_view source_text(
        raw_bytes->empty() ? "" : reinterpret_cast<const char*>(raw_bytes->data()),
        raw_bytes->size());

    const auto parsed = asset::ParseProjectSceneSource(source_text, scene_limits);
    if (!parsed.has_value())
    {
        std::cerr << "export-ooscene-glb: parse failed at line " << parsed.error().line_number
                  << " [" << asset::ProjectSceneErrorCodeName(parsed.error().code) << "]\n";
        return 2;
    }

    const asset::CookedContainerLimits container_limits{};
    const auto package = asset::CompileProjectSceneToCookedPackage(*parsed, container_limits);
    if (!package.has_value())
    {
        std::cerr << "export-ooscene-glb: compile failed at line " << package.error().line_number
                  << " [" << asset::ProjectSceneErrorCodeName(package.error().code) << "]\n";
        return 2;
    }

    const std::vector<std::uint8_t> checker_rgba = BuildProceduralCheckerRgba8();
    const asset::ExportLimits export_limits{};
    const runtime::BoxProjectedMeshLimits projection_limits{};

    std::vector<std::vector<std::byte>> staged_glbs;
    std::uint64_t skipped_chunks = 0U;
    std::uint64_t total_vertices = 0U;
    std::uint64_t total_triangles = 0U;
    std::uint64_t total_glb_bytes = 0U;

    for (const asset::CookedAssetChunk& chunk : package->chunks)
    {
        const auto* const spatial = std::get_if<asset::SpatialMeshIR>(&chunk.payload);
        if (spatial == nullptr)
        {
            ++skipped_chunks;
            continue;
        }

        if (spatial->triangles.size() > std::numeric_limits<std::size_t>::max() / 3U)
        {
            std::cerr << "export-ooscene-glb: mesh index count overflow [overflow]\n";
            return 2;
        }
        std::vector<std::uint32_t> flat_indices;
        flat_indices.reserve(spatial->triangles.size() * 3U);
        for (const asset::SpatialTriangleIR& tri : spatial->triangles)
        {
            flat_indices.push_back(tri.vertex_indices[0]);
            flat_indices.push_back(tri.vertex_indices[1]);
            flat_indices.push_back(tri.vertex_indices[2]);
        }

        const auto projected = runtime::BuildBoxProjectedMeshGeometry(
            spatial->vertices, flat_indices, /*uv_scale=*/0.5F, projection_limits);
        if (!projected.has_value())
        {
            std::cerr << "export-ooscene-glb: box-projected UV generation failed [invalid_geometry]\n";
            return 2;
        }

        auto glb = asset::ExportTexturedMeshToGlb(
            asset::TexturedMeshExportInput{
                .positions = projected->positions,
                .uvs = projected->uvs,
                .indices = projected->triangle_indices,
                .rgba8_pixels = checker_rgba,
                .texture_width = kCheckerTextureDimension,
                .texture_height = kCheckerTextureDimension,
            },
            export_limits);
        if (!glb.has_value())
        {
            std::cerr << "export-ooscene-glb: glb export failed ["
                      << asset::InterchangeExportErrorCodeName(glb.error().code) << "]\n";
            return 2;
        }

        if (glb->size() > kMaxBatchExportGlbBytes - total_glb_bytes)
        {
            std::cerr << "export-ooscene-glb: cumulative export byte budget exceeded [limit_exceeded]\n";
            return 2;
        }
        total_glb_bytes += static_cast<std::uint64_t>(glb->size());
        total_vertices += static_cast<std::uint64_t>(projected->positions.size());
        total_triangles += static_cast<std::uint64_t>(projected->triangle_indices.size() / 3U);
        staged_glbs.push_back(std::move(*glb));
    }

    if (!EnsureSafeOutputDirectory(out_dir))
    {
        std::cerr << "export-ooscene-glb: unable to prepare safe output directory [unsafe_output]\n";
        return 1;
    }

    for (std::size_t i = 0U; i < staged_glbs.size(); ++i)
    {
        const auto written = WriteFileAtomic(out_dir / FormatMeshGlbFilename(i), staged_glbs[i]);
        if (!written.has_value())
        {
            std::cerr << "export-ooscene-glb: failed writing exported glb ["
                      << (written.error() == WriteFileFailure::UnsafePath ? "unsafe_output"
                                                                          : "write_failed")
                      << "]\n";
            return 1;
        }
    }

    std::ostringstream out;
    out << "{\"schema\":\"omega_ooscene_glb_export_v1\",\"exported_meshes\":" << staged_glbs.size()
        << ",\"skipped_chunks\":" << skipped_chunks << ",\"total_vertices\":" << total_vertices
        << ",\"total_triangles\":" << total_triangles << ",\"total_glb_bytes\":" << total_glb_bytes
        << ",\"texture_width\":" << kCheckerTextureDimension
        << ",\"texture_height\":" << kCheckerTextureDimension << "}\n";
    std::cout << out.str();
    return 0;
}

int VumVisualExportGlb(
    const std::filesystem::path& vum_path,
    const std::filesystem::path& out_dir)
{
    if (vum_path.empty() || out_dir.empty())
    {
        std::cerr << "vum-visual-export-glb: input path and --out-dir must be non-empty [invalid_args]\n";
        return 64;
    }
    if (!VerifyPathChain(out_dir, /*allow_missing_leaf=*/true, /*expect_directory_if_exists=*/true))
    {
        std::cerr << "vum-visual-export-glb: output directory path is unsafe [unsafe_output]\n";
        return 1;
    }

    const auto bytes = ReadRegularFileBounded(vum_path, kMaxInspectFileBytes);
    if (!bytes.has_value())
    {
        std::cerr << "vum-visual-export-glb: unable to read input ["
                  << FileReadFailureToken(bytes.error()) << "]\n";
        return 1;
    }

    const auto decoded = retail::DecodeVumVisualGeometry(*bytes);
    if (!decoded.has_value())
    {
        std::cerr << "vum-visual-export-glb: decode failed ["
                  << DecodeErrorToken(decoded.error().code) << "]\n";
        return 2;
    }

    const auto batch = content::BuildLevelVisualPreviewBatch(
        std::span<const retail::VumVisualGeometryIR>(&*decoded, 1U));
    if (!batch.has_value())
    {
        std::cerr << "vum-visual-export-glb: preview batch bridge failed ["
                  << content::LevelRenderBridgeErrorCodeName(batch.error().code) << "]\n";
        return 2;
    }

    const std::vector<std::uint8_t> checker_rgba = BuildProceduralCheckerRgba8();
    const asset::ExportLimits export_limits{};
    std::vector<std::vector<std::byte>> staged_glbs;
    staged_glbs.reserve(batch->meshes.size());

    std::uint64_t total_vertices = 0U;
    std::uint64_t total_triangles = 0U;
    std::uint64_t total_glb_bytes = 0U;

    for (const content::OwnedTexturedMeshGeometry& mesh : batch->meshes)
    {
        auto glb = asset::ExportTexturedMeshToGlb(
            asset::TexturedMeshExportInput{
                .positions = mesh.positions,
                .uvs = mesh.uvs,
                .indices = mesh.indices,
                .rgba8_pixels = checker_rgba,
                .texture_width = kCheckerTextureDimension,
                .texture_height = kCheckerTextureDimension,
            },
            export_limits);
        if (!glb.has_value())
        {
            std::cerr << "vum-visual-export-glb: glb export failed ["
                      << asset::InterchangeExportErrorCodeName(glb.error().code) << "]\n";
            return 2;
        }

        if (glb->size() > kMaxBatchExportGlbBytes - total_glb_bytes)
        {
            std::cerr << "vum-visual-export-glb: cumulative export byte budget exceeded [limit_exceeded]\n";
            return 2;
        }
        total_glb_bytes += static_cast<std::uint64_t>(glb->size());
        total_vertices += static_cast<std::uint64_t>(mesh.positions.size());
        total_triangles += static_cast<std::uint64_t>(mesh.indices.size() / 3U);
        staged_glbs.push_back(std::move(*glb));
    }

    if (!EnsureSafeOutputDirectory(out_dir))
    {
        std::cerr << "vum-visual-export-glb: unable to prepare safe output directory [unsafe_output]\n";
        return 1;
    }

    for (std::size_t i = 0U; i < staged_glbs.size(); ++i)
    {
        const auto written = WriteFileAtomic(out_dir / FormatMeshGlbFilename(i), staged_glbs[i]);
        if (!written.has_value())
        {
            std::cerr << "vum-visual-export-glb: failed writing exported glb ["
                      << (written.error() == WriteFileFailure::UnsafePath ? "unsafe_output"
                                                                          : "write_failed")
                      << "]\n";
            return 1;
        }
    }

    std::ostringstream out;
    out << "{\"schema\":\"omega_vum_visual_glb_export_v1\",\"provisional\":true,"
        << "\"cells_processed\":" << batch->accounting.cells_processed
        << ",\"skipped_empty_cells\":" << batch->accounting.skipped_empty_cells
        << ",\"exported_meshes\":" << staged_glbs.size()
        << ",\"total_vertices\":" << total_vertices
        << ",\"total_triangles\":" << total_triangles
        << ",\"total_glb_bytes\":" << total_glb_bytes
        << ",\"texture_width\":" << kCheckerTextureDimension
        << ",\"texture_height\":" << kCheckerTextureDimension << "}\n";
    std::cout << out.str();
    return 0;
}

int InspectOosceneFile(const std::filesystem::path& scene_path)
{
    if (scene_path.empty())
    {
        std::cerr << "inspect-ooscene: scene path must be non-empty [invalid_args]\n";
        return 64;
    }

    const asset::ProjectSceneLimits scene_limits{};
    const auto raw_bytes = ReadRegularFileBounded(scene_path, scene_limits.maximum_source_bytes);
    if (!raw_bytes.has_value())
    {
        std::cerr << "inspect-ooscene: unable to read input ["
                  << FileReadFailureToken(raw_bytes.error()) << "]\n";
        return 1;
    }

    const std::string_view source_text(
        raw_bytes->empty() ? "" : reinterpret_cast<const char*>(raw_bytes->data()),
        raw_bytes->size());

    const auto parsed = asset::ParseProjectSceneSource(source_text, scene_limits);
    if (!parsed.has_value())
    {
        std::cerr << "inspect-ooscene: parse failed at line " << parsed.error().line_number
                  << " [" << asset::ProjectSceneErrorCodeName(parsed.error().code) << "]\n";
        return 2;
    }

    std::uint32_t max_phase = 0U;
    std::uint64_t required_objectives = 0U;
    for (const asset::SceneObjectiveSpec& objective : parsed->objectives)
    {
        if (objective.phase > max_phase)
            max_phase = objective.phase;
        if (objective.required)
            ++required_objectives;
    }

    std::ostringstream out;
    out << "{\"schema_version\":1,\"command\":\"inspect-ooscene\""
        << ",\"boxes\":" << parsed->boxes.size()
        << ",\"floors\":" << parsed->floors.size()
        << ",\"ramps\":" << parsed->ramps.size()
        << ",\"covers\":" << parsed->covers.size()
        << ",\"objectives\":" << parsed->objectives.size()
        << ",\"patrols\":" << parsed->patrols.size()
        << ",\"triggers\":" << parsed->triggers.size()
        << ",\"waypoints\":" << parsed->waypoints.size()
        << ",\"tones\":" << parsed->tones.size()
        << ",\"has_spawn\":" << (parsed->spawn.has_value() ? "true" : "false")
        << ",\"max_phase\":" << max_phase
        << ",\"required_objectives\":" << required_objectives << "}\n";
    std::cout << out.str();
    return 0;
}

int ValidateGlbFile(const std::filesystem::path& glb_path)
{
    if (glb_path.empty())
    {
        std::cerr << "validate-glb: glb path must be non-empty [invalid_args]\n";
        return 64;
    }

    const auto raw_bytes = ReadRegularFileBounded(glb_path, asset::kGlbImportHardMaxBytes);
    if (!raw_bytes.has_value())
    {
        std::cerr << "validate-glb: unable to read input ["
                  << FileReadFailureToken(raw_bytes.error()) << "]\n";
        return 1;
    }

    const auto imported = asset::ImportSpatialMeshFromGlb(*raw_bytes);
    if (!imported.has_value())
    {
        std::cerr << "validate-glb: validation failed ["
                  << asset::InterchangeExportErrorCodeName(imported.error().code) << "]\n";
        return 2;
    }

    BoundedBounds3 bounds{};
    for (const asset::Float3IR& vertex : imported->vertices)
        bounds.Include(vertex);

    std::ostringstream out;
    out << "{\"schema_version\":1,\"command\":\"validate-glb\",\"valid\":true"
        << ",\"vertex_count\":" << imported->vertices.size()
        << ",\"triangle_count\":" << imported->triangles.size();
    WriteBoundsJsonField(out, "bounds_min", "bounds_max", bounds);
    out << "}\n";
    std::cout << out.str();
    return 0;
}

namespace
{
// Borrows inputs; owns the mounted service and temporary output. CLI-thread only.
// Mount/list/decode allocations are bounded by the existing service inventory limits.
int ModelInventory(const std::filesystem::path& source,
                   const std::optional<std::string_view> level_code)
{
    const std::string_view command = level_code.has_value()
        ? "level-model-inventory" : "common-model-inventory";
    if (source.empty())
    {
        std::cerr << command << ": invalid arguments [invalid_args]\n";
        return 64;
    }
    if (!VerifyPathChain(source, /*allow_missing_leaf=*/false,
                         /*expect_directory_if_exists=*/true) &&
        !VerifyPathChain(source, /*allow_missing_leaf=*/false,
                         /*expect_directory_if_exists=*/false))
    {
        std::cerr << command << ": input must be a plain directory or regular ISO9660 file [unsafe_root]\n";
        return 1;
    }
    const auto service = content::GameDataService::Open({.root = source});
    if (!service)
    {
        std::cerr << command << ": unable to open game data ["
                  << content::GameDataErrorCodeName(service.error().code) << "]\n";
        return 2;
    }
    const auto inventory = level_code.has_value()
        ? service->InspectLevelModels(*level_code)
        : service->InspectCommonModels();
    if (!inventory)
    {
        std::cerr << command << (level_code.has_value()
                      ? ": unable to inspect level models [" : ": unable to inspect common models [")
                  << content::GameDataErrorCodeName(inventory.error().code) << "]\n";
        return 2;
    }
    std::ostringstream out;
    out << "{\"schema_version\":1,\"skm\":" << inventory->skm
        << ",\"ska\":" << inventory->ska
        << ",\"skas\":" << inventory->skas
        << ",\"skl\":" << inventory->skl
        << ",\"candidates\":" << inventory->candidates
        << ",\"failed\":" << inventory->failed
        << ",\"archives\":" << inventory->archives
        << ",\"archive_failures\":" << inventory->archive_failures
        << ",\"archive_skipped\":" << inventory->archive_skipped
        << ",\"truncated\":" << (inventory->truncated ? "true" : "false") << "}\n";
    std::cout << out.str();
    return 0;
}

} // namespace

int LevelModelInventory(
    const std::filesystem::path& source, const std::string_view level_code)
{
    // Match GameDataService's level grammar before touching the mounted source.
    if (source.empty() || level_code.empty() || level_code.size() > 32U ||
        !std::ranges::all_of(level_code, [](const unsigned char value) {
            return (value >= 'A' && value <= 'Z') ||
                   (value >= 'a' && value <= 'z') ||
                   (value >= '0' && value <= '9');
        }))
    {
        std::cerr << "level-model-inventory: invalid arguments [invalid_args]\n";
        return 64;
    }
    return ModelInventory(source, level_code);
}

int CommonModelInventory(const std::filesystem::path& source)
{
    return ModelInventory(source, std::nullopt);
}

namespace
{
// Owns no state; enum passed by value and fixed static text returned by view.
// Reentrant on any thread, with no allocation or ownership transfer.
[[nodiscard]] std::string_view ModelCoverageErrorCode(const content::ModelCoverageError error) noexcept
{
    using Error = content::ModelCoverageError;
    switch (error)
    {
    case Error::MissingScope: return "missing_scope";
    case Error::Incomplete: return "incomplete";
    case Error::LimitExceeded: return "limit_exceeded";
    case Error::Unavailable:
    default: return "unavailable";
    }
}

// Borrows immutable source/command and a stateless formatter; owns service and
// temporary output. CLI-thread only, no transfers or shared mutable state.
// Path/mount/format allocations stay inside containment; no payload is printed.
template <auto Inspect, typename Format>
[[nodiscard]] int RunModelCoverage(const std::filesystem::path& source,
    const std::string_view command, const Format format)
{
    const auto fail = [command](const std::string_view code, const int exit_code) {
        std::cerr << command << " [" << code << "]\n";
        return exit_code;
    };
    try
    {
        if (source.empty())
            return fail("invalid_args", 64);
        bool contained_exception = false;
        const bool safe_directory = VerifyPathChain(source, /*allow_missing_leaf=*/false,
            /*expect_directory_if_exists=*/true, &contained_exception);
        const bool safe_file = !safe_directory && !contained_exception &&
            VerifyPathChain(source, /*allow_missing_leaf=*/false,
                /*expect_directory_if_exists=*/false, &contained_exception);
        if (contained_exception)
            return fail("unavailable", 2);
        if (!safe_directory && !safe_file)
            return fail("unsafe_root", 1);
        const auto service = content::GameDataService::Open({.root = source});
        if (!service)
            return fail("mount_failed", 2);
        const auto coverage = ((*service).*Inspect)();
        if (!coverage)
            return fail(ModelCoverageErrorCode(coverage.error()), 2);
        if (!coverage->has_value())
        {
            std::cout << "{\"schema_version\":1,\"status\":\"suppressed\"}\n";
            return 0;
        }
        const std::string output = format(coverage->value());
        std::cout << output;
        return 0;
    }
    catch (...)
    {
        return fail("unavailable", 2);
    }
}
} // namespace

int ModelNameCoverage(const std::filesystem::path& source)
{
    return RunModelCoverage<&content::GameDataService::InspectModelNameCoverage>(
        source, "model-name-coverage", [](const content::ModelNameCoverage& counts) {
            return std::format(
                "{{\"schema_version\":1,\"status\":\"complete\",\"queries\":{},"
                "\"unique\":{},\"ambiguous\":{},\"unmatched\":{}}}\n",
                counts.queries, counts.unique, counts.ambiguous, counts.unmatched);
        });
}

int ModelStreamCoverage(const std::filesystem::path& source)
{
    return RunModelCoverage<&content::GameDataService::InspectModelStreamCoverage>(
        source, "model-stream-coverage", [](const content::ModelStreamCoverage& counts) {
            return std::format(
                "{{\"schema_version\":1,\"status\":\"complete\",\"members\":{},"
                "\"chunks\":{},\"direct\":{},\"after_word\":{},\"after_block\":{},"
                "\"count_agreement\":{}}}\n",
                counts.members, counts.chunks, counts.direct, counts.after_word,
                counts.after_block, counts.count_agreement);
        });
}

int ModelArrayCoverage(const std::filesystem::path& source)
{
    return RunModelCoverage<&content::GameDataService::InspectModelArrayCoverage>(
        source, "model-array-coverage", [](const content::ModelArrayCoverage& counts) {
            return std::format(
                "{{\"schema_version\":1,\"status\":\"complete\",\"members\":{},"
                "\"chunks\":{},\"paired\":{},\"plus_two\":{},\"level_pair\":{},"
                "\"level_plus_two\":{},\"nondegenerate\":{}}}\n",
                counts.members, counts.chunks, counts.paired, counts.plus_two,
                counts.level_pair, counts.level_plus_two, counts.nondegenerate);
        });
}

int IsoListLevels(const std::filesystem::path& iso_path)
{
    if (iso_path.empty())
    {
        std::cerr << "iso-list-levels: ISO9660 path must be non-empty [invalid_args]\n";
        return 64;
    }
    if (!VerifyPathChain(iso_path, /*allow_missing_leaf=*/false,
                         /*expect_directory_if_exists=*/false))
    {
        std::cerr << "iso-list-levels: input must be a plain regular ISO9660 file [unsafe_root]\n";
        return 1;
    }

    const auto service = content::GameDataService::Open({.root = iso_path});
    if (!service.has_value())
    {
        std::cerr << "iso-list-levels: unable to open ISO9660 game data ["
                  << content::GameDataErrorCodeName(service.error().code) << "]\n";
        return 2;
    }

    const auto levels = service->ListAvailableLevels();
    if (!levels.has_value())
    {
        std::cerr << "iso-list-levels: unable to list available levels ["
                  << content::GameDataErrorCodeName(levels.error().code) << "]\n";
        return 2;
    }

    bool opening_movie_archive_present = false;
    std::size_t opening_movie_member_count = 0U;
    const auto movies = service->ListOpeningMovieMembers();
    if (movies.has_value())
    {
        opening_movie_archive_present = true;
        opening_movie_member_count = movies->size();
    }
    else if (movies.error().code == content::GameDataErrorCode::MissingRequiredFile)
    {
        opening_movie_archive_present = false;
        opening_movie_member_count = 0U;
    }
    else
    {
        std::cerr << "iso-list-levels: unable to inspect opening movie archive ["
                  << content::GameDataErrorCodeName(movies.error().code) << "]\n";
        return 2;
    }

    const std::size_t available_level_count = levels->size();
    std::size_t complete_level_count = 0U;
    std::vector<std::string_view> known_retail_levels;
    for (const content::AvailableLevelInfo& lvl : *levels)
    {
        if (lvl.is_complete())
        {
            ++complete_level_count;
            if (lvl.is_known_retail_level)
                known_retail_levels.push_back(lvl.level_code);
        }
    }
    const std::size_t known_retail_level_count = known_retail_levels.size();

    const std::string_view build_name = content::RetailBuildName(service->identity().build);
    std::ostringstream out;
    out << "{\"schema_version\":1,\"command\":\"iso-list-levels\",\"build\":\""
        << EscapeJsonString(build_name) << "\""
        << ",\"available_level_count\":" << available_level_count
        << ",\"complete_level_count\":" << complete_level_count
        << ",\"known_retail_level_count\":" << known_retail_level_count
        << ",\"known_retail_levels\":[";
    for (std::size_t i = 0U; i < known_retail_levels.size(); ++i)
    {
        if (i > 0U)
            out << ',';
        out << '"' << EscapeJsonString(known_retail_levels[i]) << '"';
    }
    out << "],\"opening_movie_archive_present\":"
        << (opening_movie_archive_present ? "true" : "false")
        << ",\"opening_movie_member_count\":" << opening_movie_member_count << "}\n";
    std::cout << out.str();
    return 0;
}
} // namespace omega::tool
