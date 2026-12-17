#pragma once

#include "pc_controls_view.h"

#include <optional>

namespace omega::app
{
// Caller-owned bookmark availability snapshot; ordinary scalar copy/move, no
// storage ownership or thread affinity. Concurrent mutation is caller-managed.
enum class BrowserBookmark : std::uint8_t { None, Saved, Unavailable };

namespace level_browser_detail
{
inline constexpr std::size_t kRows = 9U;
inline constexpr std::size_t kPageSize = kRows * 2U;
struct Card { std::size_t x, y; };
inline constexpr std::size_t kCardWidth = 284U;
inline constexpr std::size_t kCardHeight = 21U;
inline constexpr std::size_t kViewLeft = 166U;
inline constexpr std::size_t kViewTop = 2U;
inline constexpr std::size_t kViewWidth = 46U;
inline constexpr std::size_t kViewHeight = 17U;

[[nodiscard]] constexpr Card CardAt(const std::size_t slot) noexcept
{
    return {24U + (slot / kRows) * 308U, 164U + (slot % kRows) * 23U};
}

// Borrowed ASCII identifiers only; no locale, allocation, mutation, or retained
// storage. Safe on any thread when the caller keeps both views alive and stable.
inline bool SameLevel(const std::string_view left, const std::string_view right) noexcept
{
    if (left.empty() || left.size() != right.size())
        return false;
    const auto upper = [](const char ch) noexcept {
        return ch >= 'a' && ch <= 'z' ? static_cast<char>(ch - ('a' - 'A')) : ch;
    };
    for (std::size_t i = 0U; i < left.size(); ++i)
        if (upper(left[i]) != upper(right[i]))
            return false;
    return true;
}

// Local text helper borrows pixels/text/glyph for this call and retains nothing.
// UI-thread access matches the panel. A trailing ellipsis preserves the card
// boundary even for very long labels; all internal limits are at least three.
template <class Glyph>
void Label(const std::span<std::byte> pixels, const std::string_view text,
    const std::size_t x, const std::size_t y, const pc_controls_detail::Color color,
    const std::size_t scale, const std::size_t limit, Glyph& glyph) noexcept
{
    using pc_controls_detail::Text;
    const auto shown = text.empty() ? std::string_view{"UNNAMED"} : text;
    const auto prefix = shown.size() > limit ? limit - 3U : limit;
    Text(pixels, shown, x, y, color, scale, prefix, glyph);
    if (shown.size() > limit)
        Text(pixels, "...", x + prefix * 6U * scale, y, color, scale, 3U, glyph);
}
} // namespace level_browser_detail

// Like the renderer, use column-major card order and only the visible page.
// A locked row can be selected, but the normal deployment gate still applies.
[[nodiscard]] inline std::optional<std::size_t> LevelBrowserRowAt(
    const BriefingRoomSession& session, const double x, const double y) noexcept
{
    using namespace level_browser_detail;
    const auto count = std::min(session.scenes().size(), kMaxBriefingScenes);
    if (count == 0U)
        return std::nullopt;
    const auto first = std::min(session.selected_index(), count - 1U) / kPageSize * kPageSize;
    for (auto i = first; i < std::min(first + kPageSize, count); ++i)
    {
        const auto card = CardAt(i - first);
        if (x >= static_cast<double>(card.x) && x < static_cast<double>(card.x + kCardWidth) &&
            y >= static_cast<double>(card.y) && y < static_cast<double>(card.y + kCardHeight))
            return i;
    }
    return std::nullopt;
}

// Geometry only: the caller validates the roster index, Saved state and unlock
// gate. No storage, allocations or mutation; safe on any thread. Modulo uses the
// same page slot as rendering and bounds all card arithmetic before conversion.
[[nodiscard]] inline bool LevelBrowserViewHit(const std::size_t row,
    const double x, const double y) noexcept
{
    using namespace level_browser_detail;
    const auto card = CardAt(row % kPageSize);
    return x >= static_cast<double>(card.x + kViewLeft) &&
        x < static_cast<double>(card.x + kViewLeft + kViewWidth) &&
        y >= static_cast<double>(card.y + kViewTop) &&
        y < static_cast<double>(card.y + kViewTop + kViewHeight);
}

// Exclusive UI-thread RGBA8 render. Borrows writable pixels and const session /
// active-level / bookmark storage for this call; retains nothing. Glyph has ordinary value
// copy/move semantics and supplies seven five-bit rows without throwing. No heap
// allocations, data I/O, or platform-specific code. Short buffers are untouched.
// Fixed fills are sequential; bounded glyph branches and at most 18 roster rows
// dominate remaining work. No SIMD assumptions. Session mutation during this
// call would invalidate borrowed storage and is forbidden by thread affinity.
template <class Glyph>
void RasterizeLevelBrowser(const std::span<std::byte> pixels,
    const BriefingRoomSession& session, const std::string_view active_level,
    const bool deploy_failed, Glyph glyph, const bool gamepad = false,
    const std::span<const BrowserBookmark> bookmarks = {},
    const bool view_requested = false) noexcept
{
    using namespace pc_controls_detail;
    using level_browser_detail::Label;
    using level_browser_detail::SameLevel;
    if (pixels.size() < kWidth * kHeight * 4U)
        return;

    constexpr Color kGreen{151U, 224U, 176U, 255U};
    constexpr Color kCard{15U, 27U, 39U, 255U};
    constexpr Color kRule{44U, 68U, 87U, 255U};
    using level_browser_detail::kPageSize;
    const auto& scenes = session.scenes();
    const auto count = std::min(scenes.size(), kMaxBriefingScenes);
    const auto selected = count == 0U ? 0U : std::min(session.selected_index(), count - 1U);
    const auto page = selected / kPageSize;
    const auto page_count = count == 0U ? 1U : (count + kPageSize - 1U) / kPageSize;
    const auto begin = page * kPageSize;
    const auto end = std::min(count, begin + kPageSize);
    const bool unlocked = count != 0U && session.IsSceneUnlocked(selected);
    const auto selected_bookmark = selected < bookmarks.size()
        ? bookmarks[selected] : BrowserBookmark::None;

    Rectangle(pixels, 0U, 0U, kWidth, kHeight, {9U, 16U, 25U, 255U});
    for (std::size_t y = 0U; y < 72U; ++y)
        Rectangle(pixels, 0U, y, kWidth, 1U,
            {14U, 27U, static_cast<std::uint8_t>(39U - y / 8U), 255U});
    Rectangle(pixels, 24U, 22U, 3U, 34U, kIce);
    Text(pixels, "OPENOMEGA / MOUNTED SCENES", 38U, 20U, kIce, 1U, 40U, glyph);
    Text(pixels, "LEVEL BROWSER", 38U, 37U, kInk, 2U, 24U, glyph);
    Text(pixels, "LOCAL ROSTER", 478U, 20U, kMuted, 1U, 20U, glyph);
    // Session capacity is 32, so both page numbers fit a single decimal digit.
    const std::array<char, 10U> page_label{{'P', 'A', 'G', 'E', ' ',
        static_cast<char>('1' + page), ' ', '/', ' ', static_cast<char>('0' + page_count)}};
    Text(pixels, std::string_view{page_label.data(), page_label.size()},
        478U, 42U, kInk, 2U, 10U, glyph);

    Rectangle(pixels, 24U, 84U, 284U, 49U, kCard);
    Rectangle(pixels, 24U, 84U, 3U, 49U, kGreen);
    Text(pixels, "CURRENT / LOADED", 38U, 94U, kGreen, 1U, 24U, glyph);
    Label(pixels, active_level.empty() ? std::string_view{"NONE"} : active_level,
        38U, 111U, kInk, 2U, 21U, glyph);
    Rectangle(pixels, 332U, 84U, 284U, 49U, {27U, 53U, 70U, 255U});
    Rectangle(pixels, 332U, 84U, 3U, 49U, kIce);
    Text(pixels, "SELECTED / LOAD TARGET", 346U, 94U, kIce, 1U, 30U, glyph);
    Label(pixels, count == 0U ? std::string_view{"NONE"} : std::string_view{scenes[selected].scene_id},
        346U, 111U, kInk, 2U, 21U, glyph);
    Text(pixels, "MOUNTED ENTRIES / ROSTER POSITION", 24U, 146U, kMuted, 1U, 45U, glyph);
    Text(pixels, "BRIGHT BORDER = SELECTED", 448U, 146U, kIce, 1U, 28U, glyph);

    for (std::size_t i = begin; i < end; ++i)
    {
        const auto slot = i - begin;
        const auto [x, y] = level_browser_detail::CardAt(slot);
        const bool focused = i == selected;
        const bool current = SameLevel(scenes[i].scene_id, active_level);
        const bool locked = !session.IsSceneUnlocked(i);
        const bool saved = i < bookmarks.size() && bookmarks[i] == BrowserBookmark::Saved;
        const auto accent = locked ? kAmber : kIce;
        Rectangle(pixels, x, y, level_browser_detail::kCardWidth, level_browser_detail::kCardHeight,
            focused ? Color{27U, 53U, 70U, 255U} : kCard);
        Rectangle(pixels, x, y, focused ? 4U : 2U, 21U, focused ? kIce : kRule);
        if (focused)
        {
            Rectangle(pixels, x, y, 284U, 1U, kIce);
            Rectangle(pixels, x, y + 20U, 284U, 1U, kIce);
            Rectangle(pixels, x + 283U, y, 1U, 21U, kIce);
        }
        if (current)
            Rectangle(pixels, x + 6U, y + 4U, 2U, 13U, kGreen);
        const std::array<char, 2U> number{{static_cast<char>('0' + (i + 1U) / 10U),
            static_cast<char>('0' + (i + 1U) % 10U)}};
        Text(pixels, std::string_view{number.data(), number.size()},
            x + 13U, y + 7U, focused ? kIce : kMuted, 1U, 2U, glyph);
        const std::string_view label = scenes[i].display_label.empty()
            ? std::string_view{scenes[i].scene_id} : std::string_view{scenes[i].display_label};
        Label(pixels, label, x + 34U, y + 7U, focused ? kInk : kMuted,
            1U, saved ? 21U : 29U, glyph);
        if (saved)
        {
            using namespace level_browser_detail;
            Rectangle(pixels, x + kViewLeft, y + kViewTop, kViewWidth, kViewHeight,
                locked ? Color{22U, 40U, 55U, 255U} : Color{26U, 54U, 43U, 255U});
            Text(pixels, "VIEW", x + 177U, y + 7U, locked ? kMuted : kGreen,
                1U, 4U, glyph);
        }
        Rectangle(pixels, x + 216U, y + 3U, 62U, 15U, locked
            ? Color{69U, 48U, 28U, 255U} : current
            ? Color{26U, 54U, 43U, 255U} : Color{22U, 40U, 55U, 255U});
        Text(pixels, locked ? "LOCKED" : current ? "CURRENT" : "READY",
            x + 225U, y + 7U, locked ? accent : current ? kGreen : kIce, 1U, 7U, glyph);
    }
    if (count == 0U)
    {
        Text(pixels, "NO MOUNTED LEVELS", 164U, 242U, kInk, 3U, 24U, glyph);
        Text(pixels, "THE LOCAL ROSTER IS EMPTY", 176U, 277U, kMuted, 2U, 32U, glyph);
    }

    Rectangle(pixels, 24U, 382U, 592U, 26U, {22U, 40U, 55U, 255U});
    const auto status = count == 0U ? "NO LEVEL AVAILABLE"
        : deploy_failed ? "LOAD FAILED / SELECT AND RETRY"
        : !unlocked ? "SELECTED LEVEL LOCKED"
        : view_requested && selected_bookmark == BrowserBookmark::Unavailable ? "VIEW UNAVAILABLE"
        : view_requested && selected_bookmark != BrowserBookmark::Saved ? "NO SAVED VIEW"
        : "READY TO LOAD SELECTED LEVEL";
    const auto status_color = count == 0U || deploy_failed || !unlocked ||
        (view_requested && selected_bookmark != BrowserBookmark::Saved) ? kAmber : kIce;
    Rectangle(pixels, 24U, 382U, 3U, 26U, status_color);
    Text(pixels, status, 38U, 388U, status_color, 2U, 46U, glyph);
    if (unlocked && selected_bookmark == BrowserBookmark::Saved)
    {
        const std::string_view hint = gamepad ? "WEST OPEN VIEW" : "F7 OPEN VIEW";
        Text(pixels, hint, 604U - hint.size() * 12U, 388U, kGreen, 2U, 14U, glyph);
    }
    Rectangle(pixels, 24U, 418U, 592U, 1U, kRule);
    Text(pixels, gamepad ? "LB/RB SELECT  SOUTH LOAD  EAST BACK  L3 CLEAN"
                         : "[ ] SELECT   ENTER LOAD   F1 BACK   F11 CLEAN",
        24U, 429U, kInk, 2U, 49U, glyph);
}
} // namespace omega::app
