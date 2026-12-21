// Opt-in private-data aggregate decode verification for retail SKM visual meshes, SKL manifests,
// SKEL skeletons, BON bone-scale tables, and SKA keyframe animations across all mounted scopes.
// Skips (exit 77) unless OPENOMEGA_PRIVATE_RETAIL_DATA names an ISO image or extracted disc folder.
// Reads only; never writes disc data.
//
// Scope: structural/provisional candidate decode only; asserts no retail playback parity.
//
// Privacy: prints ONE aggregate SUMMARY line. Zero level codes, archive/member names, paths,
// hashes, offsets, or payload bytes are ever printed; any nonzero count below the 32-item cohort
// floor is printed as "suppressed".

#include "omega/archive/hog_archive.h"
#include "omega/content/game_data_service.h"
#include "omega/retail/skel_animation_decoder.h"
#include "omega/retail/skm_visual_mesh_decoder.h"
#include "omega/vfs/virtual_file_system.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <iostream>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace
{
using namespace omega;

constexpr std::uint64_t kCohortFloor = 32U;
constexpr std::uint32_t kMaximumHogDepth = 4U;
constexpr std::uint64_t kMaximumMemberBytes = 64ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMaximumScopeEntries = 65'536U;

[[nodiscard]] std::optional<std::filesystem::path> PrivateRetailDataPath()
{
#if defined(_WIN32)
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
    const wchar_t* const value = _wgetenv(L"OPENOMEGA_PRIVATE_RETAIL_DATA");
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
    if (value == nullptr || value[0] == L'\0')
        return std::nullopt;
    return std::filesystem::path(value);
#else
    const char* const value = std::getenv("OPENOMEGA_PRIVATE_RETAIL_DATA");
    if (value == nullptr || value[0] == '\0')
        return std::nullopt;
    return std::filesystem::path(value);
#endif
}

[[nodiscard]] std::string Shown(const std::uint64_t value)
{
    if (value > 0U && value < kCohortFloor)
        return "suppressed";
    return std::to_string(value);
}

[[nodiscard]] bool HasSuffix(const std::string_view path, const std::string_view suffix)
{
    if (path.size() < suffix.size())
        return false;
    const std::size_t start = path.size() - suffix.size();
    for (std::size_t i = 0U; i < suffix.size(); ++i)
    {
        char ch = path[start + i];
        if (ch >= 'a' && ch <= 'z')
            ch = static_cast<char>(ch - 'a' + 'A');
        if (ch != suffix[i])
            return false;
    }
    return true;
}

enum class ModelKind : std::uint8_t
{
    Skm,
    Skl,
    Skel,
    Bon,
    Ska,
};

[[nodiscard]] std::optional<ModelKind> Classify(const std::string_view path)
{
    if (HasSuffix(path, ".SKEL"))
        return ModelKind::Skel;
    if (HasSuffix(path, ".SKM"))
        return ModelKind::Skm;
    if (HasSuffix(path, ".SKL"))
        return ModelKind::Skl;
    if (HasSuffix(path, ".BON"))
        return ModelKind::Bon;
    if (HasSuffix(path, ".SKA"))
        return ModelKind::Ska;
    return std::nullopt;
}

struct Totals
{
    std::uint64_t skm_decoded = 0U;
    std::uint64_t skm_tris = 0U;
    std::uint64_t skm_uv_raw_256_endpoint = 0U;
    std::uint64_t skm_uv_raw_4096_endpoint = 0U;
    std::uint64_t skm_uv_near_unit_span = 0U;
    std::uint64_t skl_decoded = 0U;
    std::uint64_t skel_decoded = 0U;
    std::uint64_t bon_decoded = 0U;
    std::uint64_t ska_decoded = 0U;
    std::uint64_t ska_frames = 0U;
    std::uint64_t errors = 0U;
};

struct Walker
{
    const vfs::VirtualFileSystem& files;
    Totals& totals;

    struct Source
    {
        const vfs::VirtualFileSystem* files = nullptr;
        std::string path;
    };

    static std::expected<void, std::string> ReadExact(
        void* context, const std::uint64_t offset, const std::span<std::byte> output)
    {
        const auto& source = *static_cast<const Source*>(context);
        return source.files->ReadRange(source.path, offset, output);
    }

    void DecodeMember(const ModelKind kind, const std::span<const std::byte> bytes)
    {
        switch (kind)
        {
        case ModelKind::Skm:
        {
            const auto res = retail::DecodeSkmVisualMesh(bytes);
            if (!res || res->vertex_count == 0U || res->triangle_count == 0U)
            {
                ++totals.errors;
                return;
            }
            if (res->uvs.size() != res->vertex_count || res->triangle_indices.empty())
            {
                ++totals.errors;
                return;
            }
            float min_u = std::numeric_limits<float>::infinity();
            float min_v = min_u;
            float max_u = -min_u;
            float max_v = -min_v;
            for (const std::uint32_t idx : res->triangle_indices)
            {
                if (idx >= res->vertex_count)
                {
                    ++totals.errors;
                    return;
                }
                const auto [u, v] = res->uvs[idx];
                if (!std::isfinite(u) || !std::isfinite(v))
                {
                    ++totals.errors;
                    return;
                }
                min_u = std::min(min_u, u);
                max_u = std::max(max_u, u);
                min_v = std::min(min_v, v);
                max_v = std::max(max_v, v);
            }
            // Count once per mesh. Tiled materials are valid, so these are
            // observations rather than bounds on any individual coordinate.
            // Report the two candidate endpoints in original fixed-point
            // steps and the span in normalized units. Binary scaling is exact.
            const float raw_u = max_u / retail::kSkmUvFixedScale;
            const float raw_v = max_v / retail::kSkmUvFixedScale;
            if (raw_u == 256.0F || raw_v == 256.0F)
                ++totals.skm_uv_raw_256_endpoint;
            if (raw_u == 4096.0F || raw_v == 4096.0F)
                ++totals.skm_uv_raw_4096_endpoint;
            if (std::abs(std::max(max_u - min_u, max_v - min_v) - 1.0F) <= 0.0625F)
                ++totals.skm_uv_near_unit_span;
            ++totals.skm_decoded;
            totals.skm_tris += res->triangle_count;
            return;
        }
        case ModelKind::Skl:
        {
            const auto res = retail::DecodeSklManifest(bytes);
            if (!res || res->skel_filename.empty())
            {
                ++totals.errors;
                return;
            }
            ++totals.skl_decoded;
            return;
        }
        case ModelKind::Skel:
        {
            const auto res = retail::DecodeSkelSkeleton(bytes);
            if (!res || res->skeleton.joints.empty())
            {
                ++totals.errors;
                return;
            }
            ++totals.skel_decoded;
            return;
        }
        case ModelKind::Bon:
        {
            const auto res = retail::DecodeBonScales(bytes);
            if (!res || res->bone_scales.size() != retail::kBonExpectedBoneCount)
            {
                ++totals.errors;
                return;
            }
            ++totals.bon_decoded;
            return;
        }
        case ModelKind::Ska:
        {
            const auto res = retail::DecodeSkaAnimation(bytes);
            if (!res || res->frames.empty())
            {
                ++totals.errors;
                return;
            }
            ++totals.ska_decoded;
            totals.ska_frames += res->frames.size();
            return;
        }
        }
    }

    void Inspect(
        Source& source, const std::uint64_t root_size, const std::uint64_t offset,
        const std::uint64_t size, const std::string& normalized_name, const std::uint32_t depth)
    {
        if (const auto kind = Classify(normalized_name))
        {
            if (size > kMaximumMemberBytes)
            {
                ++totals.errors;
                return;
            }
            std::vector<std::byte> payload(static_cast<std::size_t>(size));
            if (size > 0U && !ReadExact(&source, offset, payload))
            {
                ++totals.errors;
                return;
            }
            DecodeMember(*kind, payload);
            return;
        }
        if (!HasSuffix(normalized_name, ".HOG"))
            return;
        if (depth >= kMaximumHogDepth)
        {
            ++totals.errors;
            return;
        }
        const archive::HogReadSource read_source{
            .size = root_size,
            .context = &source,
            .read_exact = &Walker::ReadExact,
        };
        auto index = depth == 0U
                         ? archive::HogIndex::Open(read_source)
                         : archive::HogIndex::OpenRange(
                               read_source, archive::HogFileRange{.offset = offset, .size = size});
        if (!index)
        {
            ++totals.errors;
            return;
        }
        for (const archive::HogEntry& entry : index->entries())
        {
            const auto normalized = vfs::NormalizeGamePath(entry.name);
            if (!normalized)
            {
                ++totals.errors;
                continue;
            }
            if (entry.offset > std::numeric_limits<std::uint64_t>::max() - offset)
            {
                ++totals.errors;
                continue;
            }
            Inspect(source, root_size, offset + entry.offset, entry.size, *normalized, depth + 1U);
        }
    }

    [[nodiscard]] bool WalkScope(const std::string& prefix)
    {
        const auto entries = files.ListFileEntriesChecked(prefix, kMaximumScopeEntries);
        if (!entries)
            return false;
        bool present = false;
        for (const auto& entry : *entries)
        {
            if (entry.game_path.size() <= prefix.size() || entry.game_path[prefix.size()] != '/')
                continue;
            present = true;
            Source source{.files = &files, .path = entry.game_path};
            Inspect(source, entry.byte_size, 0U, entry.byte_size, entry.game_path, 0U);
        }
        return present;
    }
};
} // namespace

int main()
{
    const auto root = PrivateRetailDataPath();
    if (!root)
    {
        std::cout << "SKIP model_decode_disc_tests: OPENOMEGA_PRIVATE_RETAIL_DATA is unset\n";
        return 77;
    }

    auto service = content::GameDataService::Open({.root = *root});
    if (!service)
    {
        std::cout << "ERROR open failed: " << content::GameDataErrorCodeName(service.error().code)
                  << "\n";
        return 1;
    }

    const auto levels = service->ListAvailableLevels();
    if (!levels || levels->empty())
    {
        std::cout << "ERROR no levels enumerated\n";
        return 1;
    }

    vfs::VirtualFileSystem files;
    std::error_code status_error;
    const auto status = std::filesystem::status(*root, status_error);
    std::expected<void, std::string> mounted = std::unexpected("unsupported source");
    if (!status_error && std::filesystem::is_directory(status))
        mounted = files.MountDirectory(*root);
    else if (!status_error && std::filesystem::is_regular_file(status))
        mounted = files.MountIso9660(*root);
    if (!mounted)
    {
        std::cout << "ERROR independent mount failed\n";
        return 1;
    }
    files.Freeze();

    Totals totals{};
    Walker walker{.files = files, .totals = totals};

    std::uint64_t scopes = 0U;
    if (walker.WalkScope("GAMEDATA/COMMON"))
        ++scopes;
    else
        ++totals.errors;

    for (const content::AvailableLevelInfo& info : *levels)
    {
        if (walker.WalkScope("GAMEDATA/" + info.level_code))
            ++scopes;
        else
            ++totals.errors;
    }

    std::cout << "SUMMARY model_decode_disc_tests: scopes=" << scopes
              << " skm_decoded=" << Shown(totals.skm_decoded)
              << " skm_tris=" << Shown(totals.skm_tris)
              << " skm_uv_raw_256_endpoint=" << Shown(totals.skm_uv_raw_256_endpoint)
              << " skm_uv_raw_4096_endpoint=" << Shown(totals.skm_uv_raw_4096_endpoint)
              << " skm_uv_near_unit_span=" << Shown(totals.skm_uv_near_unit_span)
              << " skl_decoded=" << Shown(totals.skl_decoded)
              << " skel_decoded=" << Shown(totals.skel_decoded)
              << " bon_decoded=" << Shown(totals.bon_decoded)
              << " ska_decoded=" << Shown(totals.ska_decoded)
              << " ska_frames=" << Shown(totals.ska_frames)
              << " errors=" << totals.errors << "\n";

    if (scopes == 0U || totals.skm_decoded == 0U || totals.skm_tris == 0U ||
        totals.skl_decoded == 0U || totals.skel_decoded == 0U || totals.bon_decoded == 0U ||
        totals.ska_decoded == 0U || totals.ska_frames == 0U)
    {
        std::cout << "ERROR non-vacuity check failed for model decode disc families\n";
        return 1;
    }

    return totals.errors == 0U ? 0 : 1;
}
