#include "asset_recon_commands.h"

#include "omega/asset/decode.h"
#include "omega/content/asset_reconnaissance.h"
#include "omega/retail/pop_game_objects_decoder.h"
#include "omega/retail/vum_visual_geometry_decoder.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace omega::tool
{
namespace
{
constexpr std::uint64_t kMaxInspectFileBytes = 64ULL * 1024ULL * 1024ULL;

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
    std::error_code ec;
    const std::filesystem::file_status status = std::filesystem::symlink_status(path, ec);
    if (ec)
        return std::unexpected(FileReadFailure::NotFoundOrUnreadable);
    if (std::filesystem::is_symlink(status) || status.type() != std::filesystem::file_type::regular)
        return std::unexpected(FileReadFailure::UnsafeOrNonRegular);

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
    std::error_code ec;
    const std::filesystem::file_status existing = std::filesystem::symlink_status(path, ec);
    if (!ec)
    {
        if (std::filesystem::is_symlink(existing) ||
            existing.type() != std::filesystem::file_type::regular)
        {
            return false;
        }
    }

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;

    for (const content::AssetReconPrivateRecord& rec : private_report.records)
    {
        out << "{\"owner_private_non_public\":true,\"virtual_path\":\""
            << EscapeJsonString(rec.owner_private_virtual_path) << "\",\"depth\":" << rec.depth
            << ",\"byte_size\":" << rec.byte_size << ",\"family\":\""
            << content::AssetFormatFamilyName(rec.family) << "\",\"outcome\":\""
            << content::AssetReconOutcomeName(rec.outcome) << "\",\"size_bucket\":\""
            << content::AssetReconSizeBucketName(rec.size_bucket)
            << "\",\"magic_prefix_class\":\""
            << content::AssetReconMagicPrefixClassName(rec.magic_prefix_class)
            << "\",\"is_container\":" << (rec.is_container ? "true" : "false")
            << ",\"diagnostic_token\":\"" << EscapeJsonString(rec.diagnostic_token) << "\"}\n";
        if (!out.good())
            return false;
    }
    out.flush();
    return out.good();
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
        const std::filesystem::file_status sink_status =
            std::filesystem::symlink_status(*private_jsonl_path, ec);
        if (!ec && (std::filesystem::is_symlink(sink_status) ||
                    sink_status.type() == std::filesystem::file_type::directory))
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
} // namespace omega::tool
