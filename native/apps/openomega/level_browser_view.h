#pragma once

#include "ipca_ui_theme.h"
#include "pc_controls_view.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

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

// Traces and draws a bounded label with ellipsis into an IPCA surface without heap allocation.
template <class Glyph>
void DrawTracedLabel(const ipca_ui::Rgba8Surface s, const std::string_view text,
    const float x, const float y, const float pixel_height, const ipca_ui::Rgba8 color,
    const std::size_t limit, const float max_width, Glyph& glyph,
    const float tracking = 0.12F, const bool drop_shadow = false) noexcept
{
    const std::string_view shown = text.empty() ? std::string_view{"UNNAMED"} : text;
    const std::size_t prefix = shown.size() > limit ? (limit - 3U) : limit;
    ipca_ui::TraceGlyphText(shown, prefix, glyph);
    if (shown.size() > limit)
        ipca_ui::TraceGlyphText("...", 3U, glyph);

    ipca_ui::StackText buf;
    buf.Append(shown.substr(0U, std::min(shown.size(), prefix)));
    if (shown.size() > limit)
        buf.Append("...");
    ipca_ui::DrawIpcaTextRgba8(s, buf.View(), x, y, pixel_height, color, tracking, drop_shadow,
        {0U, 0U, 0U, 0U}, max_width);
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

// Exclusive UI-thread RGBA8 render upgraded onto the IPCA Agency theme.
// Preserves every card/badge coordinate, exact probed RGB invariants (kIce, kRule,
// kGreen, kAmber, kViewBg, unused-slot background {9,16,25,255}), opaque alpha=255,
// glyph trace order, trailing guards, and keyboard/gamepad pixel identity above y=388
// and left of x=436 inside y=[388..407].
template <class Glyph>
void RasterizeLevelBrowser(const std::span<std::byte> pixels,
    const BriefingRoomSession& session, const std::string_view active_level,
    const bool deploy_failed, Glyph glyph, const bool gamepad = false,
    const std::span<const BrowserBookmark> bookmarks = {},
    const bool view_requested = false) noexcept
{
    using namespace pc_controls_detail;
    using namespace ipca_ui;
    using level_browser_detail::DrawTracedLabel;
    using level_browser_detail::kPageSize;
    using level_browser_detail::SameLevel;
    const Rgba8Surface s = MakeSurface(pixels,
        static_cast<std::uint32_t>(kWidth), static_cast<std::uint32_t>(kHeight));
    if (!s.valid())
        return;

    const IpcaPalette p = IpcaPalette::Make(false);
    constexpr Color kBrowserBg{9U, 16U, 25U, 255U};
    constexpr Color kGreen{151U, 224U, 176U, 255U};
    constexpr Color kCard{13U, 25U, 42U, 255U};
    constexpr Color kCardFocused{20U, 48U, 82U, 255U};
    constexpr Color kRule{44U, 68U, 87U, 255U};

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

    // Preserve exact {9,16,25,255} base so any unused card slot origin matches probe invariant.
    ClearSurface(s, kBrowserBg);

    // Subtle outer IPCA corner brackets strictly outside the [24..616) card columns.
    DrawIpcaCornerBrackets(s, 8.0F, 6.0F, 624.0F, 436.0F, 12.0F,
        WithAlpha(p.cyan_bright, 200U), p.electric_glow, 1.4F, 1.8F);

    // Glowing IPCA header banner (y = 0..72) with subtle scanlines.
    for (int py = 0; py < 72; ++py)
    {
        const float v = static_cast<float>(py) / 72.0F;
        const Rgba8 band = LerpColor(Rgba8{16U, 42U, 76U, 255U}, Rgba8{9U, 20U, 36U, 255U}, v);
        FillRectBlend(s, 0, py, static_cast<int>(kWidth), 1, band);
    }
    DrawIpcaScanlines(s, 0, 6, static_cast<int>(kWidth), 62, false, 3, 14U);
    DrawLineAa(s, 24.0F, 4.5F, 616.0F, 4.5F, 1.4F, p.electric_blue, p.electric_glow, 2.0F);
    DrawLineAa(s, 24.0F, 70.5F, 616.0F, 70.5F, 1.5F, p.electric_blue, p.electric_glow, 2.2F);
    DrawLineAa(s, 25.0F, 19.0F, 25.0F, 58.0F, 3.0F, p.cyan_bright, p.electric_glow, 2.2F);

    TraceGlyphText("OPENOMEGA / MOUNTED SCENES", 40U, glyph);
    DrawIpcaTextRgba8(s, "OPENOMEGA // MOUNTED SCENES", 38.0F, 18.0F, 8.5F, p.cyan_bright,
        0.14F, false, {0U, 0U, 0U, 0U}, 400.0F);
    TraceGlyphText("LEVEL BROWSER", 24U, glyph);
    DrawIpcaTextRgba8(s, "LEVEL BROWSER", 38.0F, 33.5F, 17.5F, p.ink, 0.16F, true,
        WithAlpha(p.electric_blue, 95U), 400.0F);

    // Right-side roster pagination badge.
    FillRoundedRectAa(s, 466.0F, 14.0F, 150.0F, 48.0F, 3.5F, p.card_bg,
        WithAlpha(p.electric_blue, 205U), 1.0F);
    TraceGlyphText("LOCAL ROSTER", 20U, glyph);
    DrawIpcaTextRgba8(s, "LOCAL ROSTER", 478.0F, 20.0F, 8.0F, p.muted, 0.14F, false);
    // Session capacity is 32, so both page numbers fit a single decimal digit.
    const std::array<char, 10U> page_label{{'P', 'A', 'G', 'E', ' ',
        static_cast<char>('1' + page), ' ', '/', ' ', static_cast<char>('0' + page_count)}};
    const std::string_view page_sv{page_label.data(), page_label.size()};
    TraceGlyphText(page_sv, 10U, glyph);
    DrawIpcaTextRgba8(s, page_sv, 478.0F, 36.5F, 13.5F, p.gold, 0.14F, true,
        WithAlpha(p.electric_blue, 70U));

    // Top summary glass cards (y = 82..134).
    FillRoundedRectAa(s, 24.0F, 82.0F, 284.0F, 50.0F, 3.5F, p.card_bg,
        WithAlpha(p.border, 195U), 1.0F);
    FillRectBlend(s, 24, 86, 3, 42, kGreen);
    TraceGlyphText("CURRENT / LOADED", 24U, glyph);
    DrawIpcaTextRgba8(s, "CURRENT / LOADED", 38.0F, 91.0F, 8.0F, kGreen, 0.14F, false);
    DrawTracedLabel(s, active_level.empty() ? std::string_view{"NONE"} : active_level,
        38.0F, 107.0F, 13.0F, p.ink, 21U, 258.0F, glyph, 0.13F, true);

    FillRoundedRectAa(s, 332.0F, 82.0F, 284.0F, 50.0F, 3.5F, p.row_selected,
        WithAlpha(p.electric_blue, 210U), 1.1F);
    FillRectBlend(s, 332, 86, 3, 42, p.cyan_bright);
    TraceGlyphText("SELECTED / LOAD TARGET", 30U, glyph);
    DrawIpcaTextRgba8(s, "SELECTED / LOAD TARGET", 346.0F, 91.0F, 8.0F, p.cyan_bright, 0.14F, false);
    DrawTracedLabel(s,
        count == 0U ? std::string_view{"NONE"} : std::string_view{scenes[selected].scene_id},
        346.0F, 107.0F, 13.0F, p.gold, 21U, 258.0F, glyph, 0.13F, true);

    TraceGlyphText("MOUNTED ENTRIES / ROSTER POSITION", 45U, glyph);
    DrawIpcaTextRgba8(s, "MOUNTED ENTRIES // ROSTER POSITION", 24.0F, 144.5F, 8.0F,
        p.muted, 0.13F, false);
    TraceGlyphText("BRIGHT BORDER = SELECTED", 28U, glyph);
    {
        const float bw = MeasureIpcaTextWidth("BRIGHT BORDER = SELECTED", 8.0F, 0.12F);
        DrawIpcaTextRgba8(s, "BRIGHT BORDER = SELECTED", 616.0F - bw, 144.5F, 8.0F,
            p.cyan_bright, 0.12F, false);
    }

    // 18-card two-column roster grid preserving exact card/badge coordinates & probed RGB values.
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
            focused ? kCardFocused : kCard);
        // Subtle IPCA horizontal midline highlight inside focused card (strictly right of active marker).
        if (focused)
        {
            FillRectBlend(s, static_cast<int>(x + 10U), static_cast<int>(y + 10U),
                static_cast<int>(level_browser_detail::kCardWidth - 14U), 1,
                WithAlpha(p.electric_blue, 55U));
        }

        // Probed card-origin border at (x, y): exact kIce when focused, exact kRule when unfocused.
        Rectangle(pixels, x, y, focused ? 4U : 2U, 21U, focused ? kIce : kRule);
        if (focused)
        {
            Rectangle(pixels, x, y, 284U, 1U, kIce);
            Rectangle(pixels, x, y + 20U, 284U, 1U, kIce);
            Rectangle(pixels, x + 283U, y, 1U, 21U, kIce);
        }
        else
        {
            FillRectBlend(s, static_cast<int>(x + 2U), static_cast<int>(y), 282, 1,
                WithAlpha(p.border, 110U));
            FillRectBlend(s, static_cast<int>(x + 2U), static_cast<int>(y + 20U), 282, 1,
                WithAlpha(p.border, 90U));
            FillRectBlend(s, static_cast<int>(x + 283U), static_cast<int>(y), 1, 21,
                WithAlpha(p.border, 110U));
        }

        // Probed active-level marker at (x + 6, y + 4): exact kGreen {151, 224, 176, 255}.
        if (current)
            Rectangle(pixels, x + 6U, y + 4U, 2U, 13U, kGreen);

        const std::array<char, 2U> number{{static_cast<char>('0' + (i + 1U) / 10U),
            static_cast<char>('0' + (i + 1U) % 10U)}};
        const std::string_view num_sv{number.data(), number.size()};
        TraceGlyphText(num_sv, 2U, glyph);
        DrawIpcaTextRgba8(s, num_sv, static_cast<float>(x) + 12.0F, static_cast<float>(y) + 6.5F,
            8.0F, focused ? p.gold : p.muted, 0.10F, false);

        const std::string_view label = scenes[i].display_label.empty()
            ? std::string_view{scenes[i].scene_id} : std::string_view{scenes[i].display_label};
        DrawTracedLabel(s, label, static_cast<float>(x) + 33.0F, static_cast<float>(y) + 6.5F,
            7.8F, focused ? p.ink : p.muted, saved ? 21U : 29U, saved ? 128.0F : 178.0F,
            glyph, 0.08F, false);

        if (saved)
        {
            using namespace level_browser_detail;
            // Probed VIEW badge at (x + 166, y + 2): exact {26, 54, 43, 255} when unlocked.
            Rectangle(pixels, x + kViewLeft, y + kViewTop, kViewWidth, kViewHeight,
                locked ? Color{22U, 40U, 55U, 255U} : Color{26U, 54U, 43U, 255U});
            TraceGlyphText("VIEW", 4U, glyph);
            const float vw = MeasureIpcaTextWidth("VIEW", 7.5F, 0.12F);
            DrawIpcaTextRgba8(s, "VIEW",
                static_cast<float>(x + kViewLeft) + (static_cast<float>(kViewWidth) - vw) * 0.5F,
                static_cast<float>(y) + 6.8F, 7.5F, locked ? p.muted : kGreen, 0.12F, false);
        }

        const Rgba8 badge_bg = locked
            ? Rgba8{69U, 48U, 28U, 255U}
            : (current ? Rgba8{26U, 54U, 43U, 255U} : Rgba8{20U, 40U, 62U, 255U});
        const Rgba8 badge_border = locked
            ? WithAlpha(kAmber, 185U)
            : (current ? WithAlpha(kGreen, 185U) : WithAlpha(p.border, 175U));
        FillRoundedRectAa(s, static_cast<float>(x + 216U), static_cast<float>(y + 3U),
            62.0F, 15.0F, 2.0F, badge_bg, badge_border, 0.9F);
        const std::string_view badge_txt = locked ? "LOCKED" : (current ? "CURRENT" : "READY");
        TraceGlyphText(badge_txt, 7U, glyph);
        const float stw = MeasureIpcaTextWidth(badge_txt, 7.2F, 0.11F);
        DrawIpcaTextRgba8(s, badge_txt,
            static_cast<float>(x + 216U) + (62.0F - stw) * 0.5F,
            static_cast<float>(y) + 6.8F, 7.2F, locked ? accent : (current ? kGreen : kIce),
            0.11F, false);
    }

    if (count == 0U)
    {
        FillRoundedRectAa(s, 96.0F, 224.0F, 448.0F, 78.0F, 4.0F, p.card_bg,
            WithAlpha(p.border, 195U), 1.1F);
        TraceGlyphText("NO MOUNTED LEVELS", 24U, glyph);
        TraceGlyphText("THE LOCAL ROSTER IS EMPTY", 32U, glyph);
        const float tw1 = MeasureIpcaTextWidth("NO MOUNTED LEVELS", 15.0F, 0.15F);
        DrawIpcaTextRgba8(s, "NO MOUNTED LEVELS", 320.0F - tw1 * 0.5F, 238.0F, 15.0F,
            p.ink, 0.15F, true);
        const float tw2 = MeasureIpcaTextWidth("THE LOCAL ROSTER IS EMPTY", 9.5F, 0.14F);
        DrawIpcaTextRgba8(s, "THE LOCAL ROSTER IS EMPTY", 320.0F - tw2 * 0.5F, 270.0F, 9.5F,
            p.muted, 0.14F, false);
    }

    // Status strip (y = 382..408): pixel (24, 382) stays exact status_color (kAmber / kIce),
    // and rows y < 388 plus columns x < 436 inside y = [388..407] remain 100% gamepad-independent.
    FillRoundedRectAa(s, 24.0F, 382.0F, 592.0F, 26.0F, 3.0F, p.row_bg,
        WithAlpha(p.electric_blue, 185U), 1.0F);
    const std::string_view status = count == 0U ? "NO LEVEL AVAILABLE"
        : deploy_failed ? "LOAD FAILED / SELECT AND RETRY"
        : !unlocked ? "SELECTED LEVEL LOCKED"
        : view_requested && selected_bookmark == BrowserBookmark::Unavailable ? "VIEW UNAVAILABLE"
        : view_requested && selected_bookmark != BrowserBookmark::Saved ? "NO SAVED VIEW"
        : "READY TO LOAD SELECTED LEVEL";
    const auto status_color = count == 0U || deploy_failed || !unlocked ||
        (view_requested && selected_bookmark != BrowserBookmark::Saved) ? kAmber : kIce;
    Rectangle(pixels, 24U, 382U, 3U, 26U, status_color);
    TraceGlyphText(status, 46U, glyph);
    DrawIpcaTextRgba8(s, status, 38.0F, 390.0F, 9.5F, status_color, 0.13F, false,
        {0U, 0U, 0U, 0U}, 392.0F);

    if (unlocked && selected_bookmark == BrowserBookmark::Saved)
    {
        const std::string_view hint = gamepad ? "WEST OPEN VIEW" : "F7 OPEN VIEW";
        TraceGlyphText(hint, 14U, glyph);
        // Strictly bounded inside x >= 452 (> 436) and y in [388..407] (including AA pad).
        FillRoundedRectAa(s, 454.0F, 389.5F, 152.0F, 16.0F, 2.0F,
            Rgba8{18U, 46U, 42U, 255U}, WithAlpha(kGreen, 210U), 1.0F);
        const float hw = MeasureIpcaTextWidth(hint, 8.0F, 0.12F);
        DrawIpcaTextRgba8(s, hint, 530.0F - hw * 0.5F, 393.5F, 8.0F, kGreen, 0.12F, false);
    }

    // Footer IPCA key-badge pills strictly below y >= 412.
    FillRectBlend(s, 24, 414, 592, 1, p.electric_blue);
    if (gamepad)
    {
        TraceGlyphText("LB/RB SELECT  SOUTH LOAD  EAST BACK  L3 CLEAN", 49U, glyph);
        float kx = 24.0F;
        kx = DrawIpcaKeyLegendPill(s, kx, 421.5F, "LB/RB", "SELECT", false);
        kx = DrawIpcaKeyLegendPill(s, kx, 421.5F, "SOUTH", "LOAD", false);
        kx = DrawIpcaKeyLegendPill(s, kx, 421.5F, "EAST", "BACK", false);
        (void)DrawIpcaKeyLegendPill(s, kx, 421.5F, "L3", "CLEAN", false);
    }
    else
    {
        TraceGlyphText("[ ] SELECT   ENTER LOAD   F1 BACK   F11 CLEAN", 49U, glyph);
        float kx = 24.0F;
        kx = DrawIpcaKeyLegendPill(s, kx, 421.5F, "[ ]", "SELECT", false);
        kx = DrawIpcaKeyLegendPill(s, kx, 421.5F, "ENTER", "LOAD", false);
        kx = DrawIpcaKeyLegendPill(s, kx, 421.5F, "F1", "BACK", false);
        (void)DrawIpcaKeyLegendPill(s, kx, 421.5F, "F11", "CLEAN", false);
    }
}
} // namespace omega::app
