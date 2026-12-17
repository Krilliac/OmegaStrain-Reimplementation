#pragma once

#include "pc_controls_view.h"

#include <charconv>

namespace omega::app
{
inline constexpr std::size_t kPcMoviePageSize = 8U;
enum class PcMovieRegion { None, Row, PreviousPage, NextPage, Play, Back };

// Plain value hits own no resources and may be copied/moved on any thread.
struct PcMovieHit
{
    PcMovieRegion region = PcMovieRegion::None;
    std::size_t row = 0U;
    bool operator==(const PcMovieHit&) const = default;
};

// Label borrows an owner-local display basename, without extension or paths.
// The owner retains its storage through rasterization; copies/moves keep the view.
struct PcMovieRow
{
    std::string_view label{};
    std::uint64_t byte_size = 0U;
};

namespace pc_movie_detail
{
using pc_controls_detail::Rect;
inline constexpr Rect kBack{430U, 34U, 186U, 28U};
inline constexpr Rect kPrevious{24U, 336U, 112U, 28U};
inline constexpr Rect kNext{144U, 336U, 112U, 28U};
inline constexpr Rect kPlay{430U, 336U, 186U, 28U};

[[nodiscard]] constexpr Rect MovieRow(const std::size_t row) noexcept
{
    return {24U, 104U + row * 28U, 592U, 25U};
}

// Bounded integer formatting uses stack storage, no allocations or shared state.
template <class Glyph>
void Number(const std::span<std::byte> pixels, const std::uint64_t value,
    const std::size_t x, const std::size_t y, const pc_controls_detail::Color color,
    const std::size_t scale, Glyph& glyph) noexcept
{
    std::array<char, 20U> buffer{};
    const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
    if (result.ec == std::errc{})
        pc_controls_detail::Text(pixels,
            std::string_view{buffer.data(), static_cast<std::size_t>(result.ptr - buffer.data())},
            x, y, color, scale, buffer.size(), glyph);
}
} // namespace pc_movie_detail

// Stateless half-open geometry, safe for non-finite and out-of-panel coordinates.
// Row hits are page-local; the owner checks occupancy and enabled page actions.
[[nodiscard]] constexpr PcMovieHit PcMovieHitAt(const double x, const double y) noexcept
{
    using namespace pc_movie_detail;
    if (kBack.Contains(x, y)) return {PcMovieRegion::Back};
    if (kPrevious.Contains(x, y)) return {PcMovieRegion::PreviousPage};
    if (kNext.Contains(x, y)) return {PcMovieRegion::NextPage};
    if (kPlay.Contains(x, y)) return {PcMovieRegion::Play};
    for (std::size_t row = 0U; row < kPcMoviePageSize; ++row)
        if (MovieRow(row).Contains(x, y)) return {PcMovieRegion::Row, row};
    return {};
}

// Main-thread RGBA8 view, borrowing all inputs for this call only. Glyph is copied
// by value and supplies the existing seven-row, five-bit project font. No retained
// state, ownership transfer or allocation; only the first 640x448 pixels are written.
// Eight short row loops write contiguous pixels; there is no SIMD dependency.
// The caller synchronizes pixel access and provides a non-throwing glyph callable.
template <class Glyph>
void RasterizePcMovies(const std::span<std::byte> pixels,
    const std::span<const PcMovieRow> rows, const std::size_t total,
    const std::size_t selected, const std::string_view status, Glyph glyph,
    const bool pad_enabled, const PcMovieHit hover = {}, const bool truncated = false) noexcept
{
    using namespace pc_controls_detail;
    using namespace pc_movie_detail;
    if (pixels.size() < kWidth * kHeight * 4U)
        return;
    const auto count = std::min(total, std::size_t{512U});
    const auto active = count == 0U ? 0U : std::min(selected, count - 1U);
    const auto page = active / kPcMoviePageSize;
    const auto pages = count == 0U ? 1U : (count + kPcMoviePageSize - 1U) / kPcMoviePageSize;
    const auto visible = std::min({rows.size(), kPcMoviePageSize,
        count - page * kPcMoviePageSize});
    const auto fill = [&](const Rect rect, const Color color) {
        Rectangle(pixels, rect.x, rect.y, rect.width, rect.height, color);
    };
    const auto button = [&](const Rect rect, const PcMovieRegion region,
                            const bool enabled) {
        fill(rect, enabled && hover.region == region ? Color{44U, 84U, 104U, 255U} :
            enabled ? Color{27U, 53U, 70U, 255U} : Color{15U, 27U, 39U, 255U});
        if (enabled && hover.region == region)
            Rectangle(pixels, rect.x, rect.y + rect.height - 2U, rect.width, 2U, kIce);
    };
    Rectangle(pixels, 0U, 0U, kWidth, kHeight, {9U, 16U, 25U, 255U});
    for (std::size_t y = 0U; y < 72U; ++y)
        Rectangle(pixels, 0U, y, kWidth, 1U,
            {14U, 27U, static_cast<std::uint8_t>(39U - y / 8U), 255U});
    Rectangle(pixels, 24U, 22U, 3U, 34U, kIce);
    Text(pixels, "OPENOMEGA  /  MOUNTED MEDIA", 38U, 21U, kIce, 1U, 40U, glyph);
    Text(pixels, "MOVIES", 36U, 35U, kInk, 3U, 20U, glyph);
    button(pc_movie_detail::kBack, PcMovieRegion::Back, true);
    Text(pixels, pad_enabled ? "EAST/ESC BACK" : "ESC  BACK",
        440U, 41U, kInk, 2U, 14U, glyph);
    Rectangle(pixels, 24U, 71U, 592U, 1U, {44U, 68U, 87U, 255U});
    Text(pixels, "NO.", 36U, 86U, kMuted, 1U, 3U, glyph);
    Text(pixels, "DISPLAY NAME", 82U, 86U, kMuted, 1U, 16U, glyph);
    Text(pixels, "SIZE", 550U, 86U, kMuted, 1U, 6U, glyph);
    for (std::size_t row = 0U; row < visible; ++row)
    {
        const auto rect = MovieRow(row);
        const bool focused = page * kPcMoviePageSize + row == active;
        const bool hovered = hover.region == PcMovieRegion::Row && hover.row == row;
        fill(rect, focused ? Color{27U, 53U, 70U, 255U} :
            hovered ? Color{21U, 41U, 55U, 255U} : Color{15U, 27U, 39U, 255U});
        Rectangle(pixels, rect.x, rect.y, 3U, rect.height,
            focused ? kIce : Color{33U, 49U, 65U, 255U});
        if (hovered)
            Rectangle(pixels, rect.x + 3U, rect.y + rect.height - 1U,
                rect.width - 3U, 1U, kIce);
        Number(pixels, page * kPcMoviePageSize + row + 1U,
            36U, rect.y + 6U, focused ? kIce : kMuted, 2U, glyph);
        const auto label = rows[row].label.empty() ? std::string_view{"UNTITLED"} : rows[row].label;
        const auto scale = label.size() <= 37U ? 2U : 1U;
        const auto limit = scale == 2U ? 37U : 74U;
        Text(pixels, label, 82U, rect.y + (scale == 2U ? 6U : 9U),
            focused || hovered ? kInk : kMuted, scale,
            label.size() > limit ? limit - 3U : limit, glyph);
        if (label.size() > limit)
            Text(pixels, "...", 82U + (limit - 3U) * 6U * scale,
                rect.y + 9U, kMuted, scale, 3U, glyph);
        auto size = rows[row].byte_size;
        constexpr std::array<std::string_view, 7U> units{"B", "KB", "MB", "GB", "TB", "PB", "EB"};
        std::size_t unit = 0U;
        while (size >= 1024U && unit + 1U < units.size())
        {
            size /= 1024U;
            ++unit;
        }
        Number(pixels, size, 550U, rect.y + 5U, kMuted, 1U, glyph);
        Text(pixels, units[unit], 550U, rect.y + 15U, kMuted, 1U, 2U, glyph);
    }
    if (visible == 0U)
    {
        Text(pixels, "NO MOUNTED MOVIES", 150U, 179U, kInk, 2U, 28U, glyph);
        Text(pixels, "RETURN TO CONTROLS WITH BACK", 159U, 205U, kMuted, 1U, 44U, glyph);
    }
    button(kPrevious, PcMovieRegion::PreviousPage, page > 0U);
    button(kNext, PcMovieRegion::NextPage, page + 1U < pages);
    const bool playable = visible > active % kPcMoviePageSize;
    button(kPlay, PcMovieRegion::Play, playable);
    Text(pixels, "< PREVIOUS", 32U, 347U, page > 0U ? kIce : kMuted, 1U, 16U, glyph);
    Text(pixels, "NEXT >", 158U, 347U, page + 1U < pages ? kIce : kMuted, 1U, 12U, glyph);
    Text(pixels, "PAGE", 277U, 342U, kMuted, 1U, 4U, glyph);
    Number(pixels, page + 1U, 313U, 342U, kIce, 1U, glyph);
    Text(pixels, "/", 331U, 342U, kMuted, 1U, 1U, glyph);
    Number(pixels, pages, 343U, 342U, kIce, 1U, glyph);
    Number(pixels, count, 277U, 354U, kMuted, 1U, glyph);
    Text(pixels, truncated ? "MOVIES / LIMITED" : "MOVIES",
        307U, 354U, truncated ? kAmber : kMuted, 1U, 16U, glyph);
    Text(pixels, pad_enabled ? "SOUTH  PLAY" : "ENTER  PLAY", 444U, 343U,
        playable ? kIce : kMuted, 2U, 14U, glyph);
    Rectangle(pixels, 24U, 374U, 592U, 1U, {44U, 68U, 87U, 255U});
    Rectangle(pixels, 24U, 384U, 3U, 16U, kIce);
    Text(pixels, status.empty() ? (playable ? "SELECT A MOVIE AND PRESS PLAY" : "NO SELECTION") :
        status, 37U, 384U, kIce, 2U, 44U, glyph);
    Text(pixels, "UP/DOWN SELECT  LEFT/RIGHT PAGE  ENTER PLAY  ESC BACK",
        24U, 411U, kInk, 1U, 98U, glyph);
    Text(pixels, pad_enabled ? "D-PAD SELECT / PAGE  SOUTH PLAY  EAST BACK" :
        "CLICK ROW TO SELECT  CLICK PLAY TO WATCH", 24U, 424U, kMuted, 1U, 98U, glyph);
    Text(pixels, pad_enabled ? "SKIP WITH SOUTH / ENTER / SPACE" : "SKIP WITH ENTER / ESC / SPACE",
        24U, 437U, kMuted, 1U, 98U, glyph);
}
} // namespace omega::app
