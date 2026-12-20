#include "omega/archive/hog_archive.h"

#include "asset_commands.h"
#include "asset_recon_commands.h"
#include "compat_diff_commands.h"
#include "front_end_screen_survey_commands.h"
#include "frontend_envelope_commands.h"
#include "level_texture_commands.h"
#include "pop_post_terrain_commands.h"
#include "pop_commands.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iostream>
#include <limits>
#include <new>
#include <optional>
#include <string>
#include <string_view>

namespace
{
constexpr std::uint64_t kMaximumTopLevelArchiveCount = 1U << 12U;
constexpr std::uint64_t kMaximumNestedArchiveCount = 1U << 15U;
constexpr std::uint64_t kMaximumIndexedEntryCount = 1U << 20U;
constexpr std::size_t kMaximumNestedArchiveDepth = 32;
constexpr std::uint64_t kMaximumHogCorpusEntries = 1ULL << 20U;
constexpr int kMaximumHogCorpusDepth = 32;

[[nodiscard]] bool IsHog(const std::filesystem::path& path)
{
    std::string extension = path.extension().string();
    std::ranges::transform(extension, extension.begin(),
        [](const unsigned char value) { return static_cast<char>(std::tolower(value)); });
    return extension == ".hog";
}

void PrintUsage()
{
    std::cerr << "usage:\n"
              << "  omega_tool hog-info <archive>\n"
              << "  omega_tool hog-verify-tree <root>\n"
              << "  omega_tool hog-verify-nested-tree <root>\n"
              << "  omega_tool pop-verify-tree <root>\n"
              << "  omega_tool pop-post-terrain-hypotheses-verify-tree <root>\n"
              << "  omega_tool level-manifest-verify-tree <root>\n"
              << "  omega_tool level-spatial-verify-tree <root>\n"
              << "  omega_tool level-material-catalogs-verify-tree <root>\n"
              << "  omega_tool level-texture-store-verify-tree <root>\n"
              << "  omega_tool asset-service-verify-tree <root>\n"
              << "  omega_tool asset-metadata-verify-tree <root>\n"
              << "  omega_tool frontend-envelope-coverage-verify-tree <root>\n"
              << "  omega_tool front-end-screen-survey <root>\n"
              << "  omega_tool asset-recon-tree <root> [--private-jsonl <path>]\n"
              << "  omega_tool asset-recon-iso <iso> [--private-jsonl <path>]\n"
              << "  omega_tool iso-list-levels <iso>\n"
              << "  omega_tool level-model-inventory <source> <level>\n"
              << "  omega_tool common-model-inventory <source>\n"
              << "  omega_tool model-name-coverage <source>\n"
              << "  omega_tool model-stream-coverage <source>\n"
              << "  omega_tool model-array-coverage <source>\n"
              << "  omega_tool vum-visual-inspect-file <path>\n"
              << "  omega_tool vum-visual-export-glb <path> --out-dir <dir>\n"
              << "  omega_tool pop-objects-inspect-file <path>\n"
              << "  omega_tool export-ooscene-glb <scene.ooscene> --out-dir <dir>\n"
              << "  omega_tool inspect-ooscene <scene.ooscene>\n"
              << "  omega_tool validate-glb <file.glb>\n"
              << "  omega_tool ps2-memcard-inspect <image.ps2> [--save <dir>]\n"
              << "  omega_tool diff-cooked <left.oocook> <right.oocook>\n";
}

[[nodiscard]] std::optional<std::uint64_t> CheckedAdd(
    const std::uint64_t left, const std::uint64_t right)
{
    if (right > std::numeric_limits<std::uint64_t>::max() - left)
        return std::nullopt;
    return left + right;
}

int HogInfo(const std::filesystem::path& path)
{
    auto archive = omega::archive::HogIndex::Open(path);
    if (!archive)
    {
        std::cerr << archive.error() << '\n';
        return 1;
    }

    const auto& header = archive->header();
    std::cout << std::format(
        "{{\"path\":\"{}\",\"tag\":\"0x{:08X}\",\"count\":{},\"data_offset\":{},\"bytes\":{}}}\n",
        path.generic_string(), header.tag, header.count, header.data_offset, archive->archive_size());
    for (const auto& entry : archive->entries())
        std::cout << std::format("{}\t{}\t{}\n", entry.offset, entry.size, entry.name);
    return 0;
}

int HogVerifyTree(const std::filesystem::path& root)
{
    std::error_code error;
    std::uint64_t archive_count = 0;
    std::uint64_t valid_count = 0;
    std::uint64_t error_count = 0;
    std::uint64_t entry_count = 0;
    std::uint64_t total_bytes = 0;
    std::uint64_t visited_entry_count = 0;

    std::filesystem::recursive_directory_iterator iterator(root, error), end;
    while (iterator != end && !error)
    {
        if (visited_entry_count >= kMaximumHogCorpusEntries)
        {
            ++error_count;
            std::cerr << "HOG corpus entry count exceeds safety limit\n";
            break;
        }
        ++visited_entry_count;
        if (iterator.depth() > kMaximumHogCorpusDepth)
        {
            ++error_count;
            std::cerr << "HOG corpus depth exceeds safety limit\n";
            break;
        }

        const auto status = iterator->symlink_status(error);
        if (error)
            break;
        if (std::filesystem::is_symlink(status))
        {
            if (IsHog(iterator->path()))
            {
                if (archive_count >= kMaximumTopLevelArchiveCount)
                {
                    ++error_count;
                    std::cerr << "top-level HOG count exceeds safety limit\n";
                    break;
                }
                ++archive_count;
                ++error_count;
                std::cerr << iterator->path().generic_string()
                          << ": symbolic-link corpus inputs are not allowed\n";
            }
            iterator.increment(error);
            continue;
        }
        const bool is_regular_file = std::filesystem::is_regular_file(status);
        if (is_regular_file && IsHog(iterator->path()))
        {
            if (archive_count >= kMaximumTopLevelArchiveCount)
            {
                ++error_count;
                std::cerr << "top-level HOG count exceeds safety limit\n";
                break;
            }
            ++archive_count;
            auto archive = omega::archive::HogIndex::Open(iterator->path());
            if (!archive)
            {
                ++error_count;
                std::cerr << iterator->path().generic_string() << ": " << archive.error() << '\n';
            }
            else
            {
                ++valid_count;
                auto next_entries = CheckedAdd(entry_count, archive->entries().size());
                auto next_bytes = CheckedAdd(total_bytes, archive->archive_size());
                if (!next_entries || *next_entries > kMaximumIndexedEntryCount || !next_bytes)
                {
                    ++error_count;
                    std::cerr << iterator->path().generic_string()
                              << ": top-level corpus counters exceed safety limits\n";
                    break;
                }
                entry_count = *next_entries;
                total_bytes = *next_bytes;
            }
        }
        iterator.increment(error);
    }
    if (error)
    {
        std::cerr << "unable to enumerate tree: " << error.message() << '\n';
        return 1;
    }
    std::cout << std::format(
        "{{\"archives\":{},\"valid\":{},\"errors\":{},\"entries\":{},\"bytes\":{}}}\n",
        archive_count, valid_count, error_count, entry_count, total_bytes);
    if (archive_count == 0)
        std::cerr << "no top-level HOG files were found\n";
    return error_count == 0 && archive_count != 0 ? 0 : 2;
}

struct NestedVerificationStats
{
    std::uint64_t top_level_archives = 0;
    std::uint64_t top_level_valid = 0;
    std::uint64_t top_level_errors = 0;
    std::uint64_t top_level_entries = 0;
    std::uint64_t nested_candidates = 0;
    std::uint64_t nested_valid = 0;
    std::uint64_t nested_errors = 0;
    std::uint64_t nested_entries = 0;
    std::uint64_t indexed_entries = 0;
    std::uint64_t nested_bytes = 0;
    std::uint64_t exact_spans = 0;
    std::uint64_t zero_padded_spans = 0;
    bool stopped_at_safety_limit = false;
};

[[nodiscard]] bool AddCounter(
    std::uint64_t& target, const std::uint64_t amount, const std::string_view description)
{
    auto result = CheckedAdd(target, amount);
    if (!result)
    {
        std::cerr << description << " counter overflow\n";
        return false;
    }
    target = *result;
    return true;
}

[[nodiscard]] bool AddBudgetedCounter(std::uint64_t& target, const std::uint64_t amount,
    const std::uint64_t maximum, const std::string_view description)
{
    if (!AddCounter(target, amount, description))
        return false;
    if (target > maximum)
    {
        std::cerr << description << " exceeds safety limit\n";
        return false;
    }
    return true;
}

void VerifyNestedEntries(
    const std::filesystem::path& backing_path,
    const omega::archive::HogIndex& parent,
    const std::uint64_t parent_file_offset,
    const std::string_view parent_name,
    const std::size_t depth,
    NestedVerificationStats& stats)
{
    if (stats.stopped_at_safety_limit)
        return;

    for (const auto& entry : parent.entries())
    {
        if (!IsHog(std::filesystem::path(entry.name)))
            continue;
        if (stats.nested_candidates >= kMaximumNestedArchiveCount)
        {
            std::cerr << "nested HOG count exceeds safety limit\n";
            ++stats.nested_errors;
            stats.stopped_at_safety_limit = true;
            return;
        }
        ++stats.nested_candidates;

        const std::string nested_name = std::string(parent_name) + "::" + entry.name;
        if (depth >= kMaximumNestedArchiveDepth)
        {
            ++stats.nested_errors;
            std::cerr << nested_name << ": nested HOG depth exceeds safety limit\n";
            continue;
        }

        auto absolute_offset = CheckedAdd(parent_file_offset, entry.offset);
        if (!absolute_offset)
        {
            ++stats.nested_errors;
            std::cerr << nested_name << ": nested HOG file offset overflows\n";
            continue;
        }

        auto nested = omega::archive::HogIndex::OpenRange(
            backing_path,
            omega::archive::HogFileRange{.offset = *absolute_offset, .size = entry.size},
            omega::archive::kDefaultMaximumArchiveLoadBytes);
        if (!nested)
        {
            ++stats.nested_errors;
            std::cerr << nested_name << ": " << nested.error() << '\n';
            continue;
        }

        ++stats.nested_valid;
        if (nested->padding_size() == 0)
            ++stats.exact_spans;
        else
            ++stats.zero_padded_spans;
        if (!AddCounter(stats.nested_entries, nested->entries().size(), "nested entry") ||
            !AddBudgetedCounter(stats.indexed_entries, nested->entries().size(),
                kMaximumIndexedEntryCount, "total indexed entry count") ||
            !AddCounter(stats.nested_bytes, nested->archive_size(), "nested byte"))
        {
            ++stats.nested_errors;
            stats.stopped_at_safety_limit = true;
            return;
        }

        VerifyNestedEntries(
            backing_path, *nested, *absolute_offset, nested_name, depth + 1U, stats);
        if (stats.stopped_at_safety_limit)
            return;
    }
}

int HogVerifyNestedTree(const std::filesystem::path& root)
{
    NestedVerificationStats stats;
    std::error_code error;
    std::uint64_t visited_entry_count = 0;
    std::filesystem::recursive_directory_iterator iterator(root, error), end;
    while (iterator != end && !error && !stats.stopped_at_safety_limit)
    {
        if (visited_entry_count >= kMaximumHogCorpusEntries)
        {
            ++stats.top_level_errors;
            stats.stopped_at_safety_limit = true;
            std::cerr << "HOG corpus entry count exceeds safety limit\n";
            break;
        }
        ++visited_entry_count;
        if (iterator.depth() > kMaximumHogCorpusDepth)
        {
            ++stats.top_level_errors;
            stats.stopped_at_safety_limit = true;
            std::cerr << "HOG corpus depth exceeds safety limit\n";
            break;
        }

        const auto status = iterator->symlink_status(error);
        if (error)
            break;
        if (std::filesystem::is_symlink(status))
        {
            if (IsHog(iterator->path()))
            {
                if (stats.top_level_archives >= kMaximumTopLevelArchiveCount)
                {
                    ++stats.top_level_errors;
                    stats.stopped_at_safety_limit = true;
                    std::cerr << "top-level HOG count exceeds safety limit\n";
                    break;
                }
                ++stats.top_level_archives;
                ++stats.top_level_errors;
                std::cerr << iterator->path().generic_string()
                          << ": symbolic-link corpus inputs are not allowed\n";
            }
            iterator.increment(error);
            continue;
        }
        const bool is_regular_file = std::filesystem::is_regular_file(status);
        if (is_regular_file && IsHog(iterator->path()))
        {
            if (stats.top_level_archives >= kMaximumTopLevelArchiveCount)
            {
                ++stats.top_level_errors;
                stats.stopped_at_safety_limit = true;
                std::cerr << "top-level HOG count exceeds safety limit\n";
                break;
            }
            ++stats.top_level_archives;
            auto archive = omega::archive::HogIndex::Open(iterator->path());
            if (!archive)
            {
                ++stats.top_level_errors;
                std::cerr << iterator->path().generic_string() << ": " << archive.error() << '\n';
            }
            else
            {
                ++stats.top_level_valid;
                if (!AddCounter(stats.top_level_entries, archive->entries().size(), "top-level entry") ||
                    !AddBudgetedCounter(stats.indexed_entries, archive->entries().size(),
                        kMaximumIndexedEntryCount, "total indexed entry count"))
                {
                    ++stats.top_level_errors;
                    stats.stopped_at_safety_limit = true;
                    break;
                }
                VerifyNestedEntries(iterator->path(), *archive, 0,
                    iterator->path().generic_string(), 0, stats);
            }
        }
        iterator.increment(error);
    }
    if (error)
    {
        std::cerr << "unable to enumerate tree: " << error.message() << '\n';
        return 1;
    }

    std::cout << std::format(
        "{{\"top_level_archives\":{},\"top_level_valid\":{},\"top_level_errors\":{},"
        "\"top_level_entries\":{},\"nested_candidates\":{},\"nested_valid\":{},"
        "\"nested_errors\":{},\"nested_entries\":{},\"nested_bytes\":{},"
        "\"exact_spans\":{},\"zero_padded_spans\":{}}}\n",
        stats.top_level_archives, stats.top_level_valid, stats.top_level_errors,
        stats.top_level_entries, stats.nested_candidates, stats.nested_valid,
        stats.nested_errors, stats.nested_entries, stats.nested_bytes,
        stats.exact_spans, stats.zero_padded_spans);
    if (stats.top_level_archives == 0)
        std::cerr << "no top-level HOG files were found\n";
    if (stats.nested_candidates == 0)
        std::cerr << "no nested HOG spans were found\n";
    return stats.top_level_errors == 0 && stats.nested_errors == 0 &&
            !stats.stopped_at_safety_limit && stats.top_level_archives != 0 &&
            stats.nested_candidates != 0
        ? 0
        : 2;
}
// The dispatch body of the former main(). Every dispatch line below implicitly converts a raw
// argv C-string to std::filesystem::path at the call site (the callee parameter type), which is
// not guaranteed non-throwing; several of the commands reached here (hog-info,
// hog-verify-tree, hog-verify-nested-tree, and every pop_commands.cpp verify-tree command) also
// have no containment boundary of their own, unlike level_texture_commands.cpp/
// frontend_envelope_commands.cpp/pop_post_terrain_commands.cpp's *VerifyTreeForTesting
// functions. main() below is this process's true top-level containment boundary.
int RunMain(const int argc, char** argv)
{
    const std::string_view command = argc >= 2 ? argv[1] : "";
    if (command == "model-name-coverage" || command == "model-stream-coverage" ||
        command == "model-array-coverage")
    {
        if (argc != 3 || argv[2][0] == '\0')
        {
            std::cerr << command << " [invalid_args]\n";
            return 64;
        }
        try
        {
            const auto inspect = command == "model-name-coverage"
                ? omega::tool::ModelNameCoverage
                : command == "model-stream-coverage"
                    ? omega::tool::ModelStreamCoverage : omega::tool::ModelArrayCoverage;
            return inspect(std::filesystem::path(argv[2]));
        }
        catch (...)
        {
            std::cerr << command << " [unavailable]\n";
            return 2;
        }
    }
    if (argc < 3)
    {
        PrintUsage();
        return 64;
    }

    if (command == "level-model-inventory")
    {
        if (argc == 4)
            return omega::tool::LevelModelInventory(argv[2], argv[3]);
        PrintUsage();
        return 64;
    }
    if (command == "asset-recon-tree")
    {
        if (argc == 3)
            return omega::tool::AssetReconTree(argv[2], std::nullopt);
        if (argc == 5 && std::string_view(argv[3]) == "--private-jsonl")
            return omega::tool::AssetReconTree(argv[2], std::filesystem::path(argv[4]));
        PrintUsage();
        return 64;
    }
    if (command == "asset-recon-iso")
    {
        if (argc == 3)
            return omega::tool::AssetReconIso(argv[2], std::nullopt);
        if (argc == 5 && std::string_view(argv[3]) == "--private-jsonl")
            return omega::tool::AssetReconIso(argv[2], std::filesystem::path(argv[4]));
        PrintUsage();
        return 64;
    }
    if (command == "export-ooscene-glb")
    {
        if (argc == 5 && std::string_view(argv[3]) == "--out-dir")
            return omega::tool::ExportOosceneGlb(argv[2], argv[4]);
        PrintUsage();
        return 64;
    }
    if (command == "vum-visual-export-glb")
    {
        if (argc == 5 && std::string_view(argv[3]) == "--out-dir")
            return omega::tool::VumVisualExportGlb(argv[2], argv[4]);
        PrintUsage();
        return 64;
    }
    if (command == "ps2-memcard-inspect")
    {
        if (argc == 3)
            return omega::tool::Ps2MemcardInspect(argv[2], std::nullopt);
        if (argc == 5 && std::string_view(argv[3]) == "--save")
            return omega::tool::Ps2MemcardInspect(argv[2], std::string_view(argv[4]));
        PrintUsage();
        return 64;
    }
    if (command == "diff-cooked")
    {
        if (argc == 4)
            return omega::tool::DiffCookedPackages(argv[2], argv[3]);
        PrintUsage();
        return 64;
    }

    if (argc != 3)
    {
        PrintUsage();
        return 64;
    }

    if (command == "vum-visual-inspect-file")
        return omega::tool::VumVisualInspectFile(argv[2]);
    if (command == "pop-objects-inspect-file")
        return omega::tool::PopObjectsInspectFile(argv[2]);
    if (command == "inspect-ooscene")
        return omega::tool::InspectOosceneFile(argv[2]);
    if (command == "validate-glb")
        return omega::tool::ValidateGlbFile(argv[2]);
    if (command == "iso-list-levels")
        return omega::tool::IsoListLevels(argv[2]);
    if (command == "common-model-inventory")
        return omega::tool::CommonModelInventory(argv[2]);
    if (command == "hog-info")
        return HogInfo(argv[2]);
    if (command == "hog-verify-tree")
        return HogVerifyTree(argv[2]);
    if (command == "hog-verify-nested-tree")
        return HogVerifyNestedTree(argv[2]);
    if (command == "pop-verify-tree")
        return omega::tool::PopVerifyTree(argv[2]);
    if (command == "pop-post-terrain-hypotheses-verify-tree")
        return omega::tool::PopPostTerrainHypothesesVerifyTree(argv[2]);
    if (command == "level-manifest-verify-tree")
        return omega::tool::LevelManifestVerifyTree(argv[2]);
    if (command == "level-spatial-verify-tree")
        return omega::tool::LevelSpatialVerifyTree(argv[2]);
    if (command == "level-material-catalogs-verify-tree")
        return omega::tool::LevelMaterialCatalogsVerifyTree(argv[2]);
    if (command == "level-texture-store-verify-tree")
        return omega::tool::LevelTextureStoreVerifyTree(argv[2]);
    if (command == "asset-service-verify-tree")
        return omega::tool::AssetServiceVerifyTree(argv[2]);
    if (command == "asset-metadata-verify-tree")
        return omega::tool::AssetMetadataVerifyTree(argv[2]);
    if (command == "frontend-envelope-coverage-verify-tree")
        return omega::tool::FrontendEnvelopeCoverageVerifyTree(argv[2]);
    if (command == "front-end-screen-survey")
        return omega::tool::FrontEndScreenSurvey(argv[2]);

    PrintUsage();
    return 64;
}
} // namespace

int main(const int argc, char** argv)
{
    // True top-level containment boundary for this CLI process. Contains any exception left
    // uncaught by RunMain's dispatch (argv-to-path conversion, or a command's own internal
    // walk/decode) so a malformed or unusual corpus tree -- exactly what this tool exists to
    // verify -- produces a typed CLI failure instead of an uncontrolled process abort.
    try
    {
        return RunMain(argc, argv);
    }
    catch (const std::bad_alloc&)
    {
        std::cerr << "omega_tool: allocation failed\n";
        return 1;
    }
    catch (...)
    {
        std::cerr << "omega_tool: internal error\n";
        return 1;
    }
}
