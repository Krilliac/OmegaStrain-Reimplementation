// Opt-in private-data parity test: IndexLevelAudio + LoadIndexedLevelAudio must match the eager
// LoadLevelAudioClips path for every available level on a real disc. Skips (exit 0) unless
// OPENOMEGA_PRIVATE_RETAIL_DATA names an ISO image or extracted disc folder. Reads only; never
// writes disc data or decoded audio, and prints only counts and level codes.
#include "omega/content/game_data_service.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <utility>

namespace
{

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

[[nodiscard]] std::string Describe(const omega::content::GameDataError& error)
{
    std::string text = std::string(omega::content::GameDataErrorCodeName(error.code)) +
                       " message=\"" + error.message + "\"";
    if (error.decode_error)
    {
        text += " decode_code=" +
                std::to_string(static_cast<int>(error.decode_error->code)) + " decode_message=\"" +
                error.decode_error->message + "\"";
    }
    return text;
}

} // namespace

int main()
{
    using namespace omega::content;

    const auto root = PrivateRetailDataPath();
    if (!root)
    {
        // 77 is registered as SKIP_RETURN_CODE so CTest reports "Not Run", not "Passed".
        std::cout << "SKIP level_audio_index_disc_tests: OPENOMEGA_PRIVATE_RETAIL_DATA is unset\n";
        return 77;
    }

    auto service = GameDataService::Open({.root = *root});
    if (!service)
    {
        std::cout << "ERROR open failed: " << GameDataErrorCodeName(service.error().code) << "\n";
        return 1;
    }
    const auto levels = service->ListAvailableLevels();
    if (!levels)
    {
        std::cout << "ERROR list levels failed: " << GameDataErrorCodeName(levels.error().code)
                  << "\n";
        return 1;
    }
    if (levels->empty())
    {
        std::cout << "ERROR no levels enumerated\n";
        return 1;
    }

    std::size_t level_count = 0;
    std::size_t total_clips = 0;
    std::size_t mismatches = 0;
    std::size_t errors = 0;

    for (const AvailableLevelInfo& info : *levels)
    {
        ++level_count;
        const std::string& code = info.level_code;
        const std::size_t capacity = kHardMaximumLevelAudioClips;

        const auto index = service->IndexLevelAudio(code, capacity);
        const auto catalog = service->LoadLevelAudioClips(code, capacity);
        if (index && !catalog)
        {
            // Documented divergence: the eager path fails the whole level on one malformed clip,
            // while the index defers decoding to selection. Parity then means some ordinal fails
            // at selection with the same error code, and the one-past-end ordinal is rejected.
            std::size_t failing = 0;
            bool same_code = false;
            for (std::size_t i = 0; i < index->size(); ++i)
            {
                const auto pcm = service->LoadIndexedLevelAudio(*index, i);
                if (!pcm)
                {
                    ++failing;
                    same_code = same_code || pcm.error().code == catalog.error().code;
                }
            }
            const bool end_rejected =
                !service->LoadIndexedLevelAudio(*index, index->size()).has_value();
            // Level-wide shared input budget: the eager decoder hands each clip only the
            // remaining cumulative input allowance, so DecodeVagAdpcm reports LimitExceeded.
            // Indexed decode uses per-clip limits only. Accepted solely for that exact failure
            // when every ordinal decodes (so the per-clip hard ceiling cannot be the cause).
            const auto& eager = catalog.error();
            const bool aggregate_limit = eager.code == GameDataErrorCode::DecodeFailed &&
                eager.decode_error.has_value() &&
                eager.decode_error->code == omega::asset::DecodeErrorCode::LimitExceeded &&
                eager.message ==
                    "unable to decode level audio clip: VAG input exceeds the decode limit" &&
                failing == 0 && end_rejected && !index->truncated();
            // The aggregate failure only proves the clips decode. Also prove they match: the
            // largest eager prefix that fits the shared budget must equal the indexed prefix.
            std::size_t prefix_compared = 0;
            std::size_t prefix_mismatches = 0;
            if (aggregate_limit)
            {
                std::size_t low = 0;
                std::size_t high = index->size();
                while (low < high)
                {
                    const std::size_t mid = low + (high - low + 1U) / 2U;
                    if (service->LoadLevelAudioClips(code, mid).has_value())
                        low = mid;
                    else
                        high = mid - 1U;
                }
                if (low > 0U)
                {
                    const auto prefix = service->LoadLevelAudioClips(code, low);
                    for (std::size_t i = 0; prefix && i < prefix->clips.size(); ++i)
                    {
                        const auto pcm = service->LoadIndexedLevelAudio(*index, i);
                        if (!pcm || !(*pcm == prefix->clips[i].pcm))
                            ++prefix_mismatches;
                        ++prefix_compared;
                    }
                }
            }
            const bool aggregate_ok =
                aggregate_limit && prefix_compared > 0U && prefix_mismatches == 0U;
            const bool malformed_consistent = failing > 0 && same_code && end_rejected;
            const bool consistent = aggregate_ok || malformed_consistent;
            if (!consistent)
                ++mismatches;
            total_clips += index->size();
            std::cout << "level " << code << ": clips=" << index->size()
                      << " eager_error={" << Describe(catalog.error()) << "}"
                      << " indexed_failing_ordinals=" << failing
                      << " eager_prefix_compared=" << prefix_compared
                      << " prefix_mismatches=" << prefix_mismatches
                      << (aggregate_ok         ? " AGGREGATE_LIMIT_OK"
                          : malformed_consistent ? " CONSISTENT_MALFORMED"
                                                 : " MISMATCH")
                      << "\n";
            continue;
        }
        if (!index || !catalog)
        {
            // Both paths must agree on failing; a one-sided failure is a mismatch.
            if (index.has_value() != catalog.has_value())
            {
                ++mismatches;
                std::cout << "level " << code << ": MISMATCH index="
                          << (index ? "ok" : "error") << " eager=" << (catalog ? "ok" : "error")
                          << "\n";
            }
            else
            {
                ++errors;
                std::cout << "level " << code << ": ERROR both paths failed ("
                          << GameDataErrorCodeName(index.error().code) << ")\n";
            }
            continue;
        }

        std::size_t level_mismatches = 0;
        std::size_t level_errors = 0;
        if (index->size() != catalog->clips.size())
            ++level_mismatches;
        if (index->truncated() != catalog->truncated_by_max_clips)
            ++level_mismatches;

        const std::size_t common = index->size() < catalog->clips.size() ? index->size()
                                                                        : catalog->clips.size();
        for (std::size_t i = 0; i < common; ++i)
        {
            const auto pcm = service->LoadIndexedLevelAudio(*index, i);
            if (!pcm)
            {
                ++level_errors;
                continue;
            }
            if (!(*pcm == catalog->clips[i].pcm))
                ++level_mismatches;
        }

        // One past the end must be rejected, not wrapped or clamped.
        if (service->LoadIndexedLevelAudio(*index, index->size()).has_value())
            ++level_mismatches;

        total_clips += index->size();
        mismatches += level_mismatches;
        errors += level_errors;
        std::cout << "level " << code << ": clips=" << index->size()
                  << " truncated=" << (index->truncated() ? 1 : 0)
                  << " mismatches=" << level_mismatches << " errors=" << level_errors << "\n";
    }

    std::cout << "SUMMARY level_audio_index_disc_tests: levels=" << level_count
              << " total_clips=" << total_clips << " mismatches=" << mismatches
              << " errors=" << errors << "\n";
    // A scan regression that finds no audio would make both paths agree on zero clips.
    if (total_clips == 0U)
    {
        std::cout << "ERROR no audio clips indexed on any level\n";
        return 1;
    }
    return (mismatches == 0 && errors == 0) ? 0 : 1;
}
