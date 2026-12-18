// Opt-in private-data aggregate decode verification for retail .BNK sound bank containers across
// all mounted scopes.
// Skips (exit 77) unless OPENOMEGA_PRIVATE_RETAIL_DATA names an ISO image or extracted disc folder.
// Reads only; never writes disc data.
//
// Scope: structural/provisional candidate decode only; asserts no retail audio playback parity.
//
// Privacy: prints ONE aggregate SUMMARY line. Zero level codes, archive/member names, paths,
// hashes, offsets, or payload bytes are ever printed; any nonzero count below the 32-item cohort
// floor is printed as "suppressed".

#include "omega/archive/hog_archive.h"
#include "omega/content/game_data_service.h"
#include "omega/retail/bnk_sound_bank_decoder.h"
#include "omega/vfs/virtual_file_system.h"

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
constexpr std::uint64_t kMaximumMemberBytes = 16ULL * 1024ULL * 1024ULL;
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

struct Totals
{
    std::uint64_t bnk_decoded = 0U;
    std::uint64_t adpcm_blocks = 0U;
    std::uint64_t extracted_clips = 0U;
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

    void Inspect(
        Source& source, const std::uint64_t root_size, const std::uint64_t offset,
        const std::uint64_t size, const std::string& normalized_name, const std::uint32_t depth)
    {
        if (HasSuffix(normalized_name, ".BNK"))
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
            const auto res = retail::DecodeBnkSoundBank(payload);
            if (!res)
            {
                ++totals.errors;
                return;
            }
            const auto clips = retail::ExtractBnkSoundBankClips(payload, 16U);
            if (!clips)
            {
                ++totals.errors;
                return;
            }
            for (const asset::MonoPcm16IR& clip : *clips)
            {
                if (clip.sample_rate_hz != 22050U ||
                    clip.samples.size() < retail::kBnkMinimumClipBlocks * 28U ||
                    clip.samples.size() > retail::kBnkMaximumClipBlocks * 28U ||
                    (clip.samples.size() % 28U) != 0U ||
                    clip.source_frames.size() != clip.samples.size() / 28U)
                {
                    ++totals.errors;
                    return;
                }
                std::int32_t peak_abs = 0;
                for (const std::int16_t s : clip.samples)
                {
                    const std::int32_t v = static_cast<std::int32_t>(s);
                    const std::int32_t a = v < 0 ? -v : v;
                    if (a > peak_abs)
                        peak_abs = a;
                }
                if (peak_abs < retail::kBnkMinimumClipPeakSample)
                {
                    ++totals.errors;
                    return;
                }
            }
            ++totals.bnk_decoded;
            totals.adpcm_blocks += res->adpcm_block_count;
            totals.extracted_clips += clips->size();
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
        std::cout << "SKIP bnk_sound_bank_disc_tests: OPENOMEGA_PRIVATE_RETAIL_DATA is unset\n";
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

    if (walker.WalkScope("GAMEDATA/FRONTEND"))
        ++scopes;
    if (walker.WalkScope("ZMEDIA"))
        ++scopes;

    for (const content::AvailableLevelInfo& info : *levels)
    {
        if (walker.WalkScope("GAMEDATA/" + info.level_code))
            ++scopes;
        else
            ++totals.errors;
    }

    const auto sample_cues = service->LoadLevelSoundBankCues(levels->front().level_code, 8U);
    if (!sample_cues || sample_cues->empty() || sample_cues->size() > 8U)
    {
        ++totals.errors;
    }
    else
    {
        for (const asset::MonoPcm16IR& cue : *sample_cues)
        {
            if (cue.sample_rate_hz == 0U || cue.samples.empty() ||
                static_cast<std::uint64_t>(cue.samples.size()) * 4ULL >
                    static_cast<std::uint64_t>(cue.sample_rate_hz) * 3ULL)
            {
                ++totals.errors;
                break;
            }
        }
    }

    std::cout << "SUMMARY bnk_sound_bank_disc_tests: scopes=" << scopes
              << " bnk_decoded=" << Shown(totals.bnk_decoded)
              << " adpcm_blocks=" << Shown(totals.adpcm_blocks)
              << " errors=" << totals.errors << "\n";

    if (scopes == 0U || totals.bnk_decoded == 0U || totals.adpcm_blocks == 0U ||
        totals.extracted_clips == 0U)
    {
        std::cout << "ERROR non-vacuity check failed for .BNK disc family\n";
        return 1;
    }

    return totals.errors == 0U ? 0 : 1;
}
