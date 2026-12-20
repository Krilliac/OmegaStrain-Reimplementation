#pragma once

#include "pc_movie_view.h"

#include "opening_movie_player.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace omega::app
{
// Owned metadata from one immutable local mount, never a path on the host.
// Only the interactive PC title panel holds this value. No decoded media or
// persistent selection. Main thread only, independent value copy/move.
struct PcMovieBrowser final
{
    static constexpr std::size_t kMaximumEntries = 512U;

    struct Entry
    {
        std::string member_name;
        std::uint64_t byte_size;
    };

    std::vector<Entry> entries;
    std::size_t selected = 0U;
    bool truncated = false;
    PcMovieHit hover{};
    // Set only to static, path-free application messages.
    std::string_view status = "NO MOVIES FOUND";

    // [main thread] Keep the service order and exact locator for opening.
    // Extension and size only select candidates. Playback still runs the
    // complete source, video and audio validation on each explicit request.
    // Return false only when the bounded list is full. Rejected names
    // never consume a slot or prevent later candidates from appearing.
    [[nodiscard]] bool Append(std::string&& name, const std::uint64_t byte_size)
    {
        if (name.size() < 5U || name[name.size() - 4U] != '.' ||
            name[name.size() - 5U] == '/' || name[name.size() - 5U] == '\\' ||
            byte_size == 0U || byte_size > kOpeningMovieMaximumSourceBytes)
            return true;
        const auto suffix = std::string_view{name}.substr(name.size() - 3U);
        if ((suffix[0] != 'p' && suffix[0] != 'P') ||
            (suffix[1] != 's' && suffix[1] != 'S') ||
            (suffix[2] != 's' && suffix[2] != 'S'))
            return true;
        if (entries.size() >= kMaximumEntries)
        {
            truncated = true;
            return false;
        }
        entries.push_back({std::move(name), byte_size});
        status = {};
        return true;
    }

    // [main thread] UI labels borrow this catalog until any mutation.
    [[nodiscard]] std::size_t FirstRow() const noexcept
    {
        return selected - selected % kPcMoviePageSize;
    }

    [[nodiscard]] std::size_t ReadPage(std::span<PcMovieRow> rows) const noexcept
    {
        if (selected >= entries.size())
            return 0U;
        const auto first = FirstRow();
        const auto count = std::min({rows.size(), kPcMoviePageSize, entries.size() - first});
        for (std::size_t i = 0U; i < count; ++i)
        {
            const auto& item = entries[first + i];
            std::string_view label = item.member_name;
            const auto slash = label.find_last_of("/\\");
            if (slash != std::string_view::npos)
                label.remove_prefix(slash + 1U);
            if (label.size() >= 4U)
                label.remove_suffix(4U);
            rows[i] = {label, item.byte_size};
        }
        return count;
    }

    // [main thread] Rows wrap. Page buttons stop at either end. A short trailing page
    // selects its last entry when the previous row is unavailable.
    void Step(const bool forward, const bool page) noexcept
    {
        if (selected >= entries.size())
            return;
        const auto size = entries.size();
        if (page)
        {
            const auto start = FirstRow();
            const auto last = (size - 1U) / kPcMoviePageSize * kPcMoviePageSize;
            if (forward ? start == last : start == 0U)
                return;
            const auto next = forward ? start + kPcMoviePageSize : start - kPcMoviePageSize;
            selected = std::min(next + selected % kPcMoviePageSize, size - 1U);
        }
        else if (forward)
            selected = selected + 1U == size ? 0U : selected + 1U;
        else
            selected = selected == 0U ? size - 1U : selected - 1U;
        status = {};
    }
};
} // namespace omega::app
