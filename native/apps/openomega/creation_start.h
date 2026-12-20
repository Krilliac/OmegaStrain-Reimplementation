#pragma once

#include "ipca_ui_theme.h"

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace omega::app
{
enum class CreationStart { Closed, Training, Campaign };

// New-agent choices only. Never reorder the browser or reinterpret an
// explicit launch target, existing save, or campaign progress bit.
inline constexpr std::string_view kTrainingStart = "TRAINING";
inline constexpr std::string_view kCampaignStart = "TORONTO1";

[[nodiscard]] inline bool HasStartLevel(
    std::span<const std::string> levels, std::string_view code) noexcept
{
    return std::find(levels.begin(), levels.end(), code) != levels.end();
}

[[nodiscard]] inline std::string_view NewAgentLevel(
    std::span<const std::string> levels, CreationStart choice) noexcept
{
    if (choice != CreationStart::Closed)
    {
        const auto requested = choice == CreationStart::Training ? kTrainingStart : kCampaignStart;
        return HasStartLevel(levels, requested) ? requested : std::string_view{};
    }
    if (HasStartLevel(levels, kTrainingStart))
        return kTrainingStart;
    if (HasStartLevel(levels, kCampaignStart))
        return kCampaignStart;
    // Preserve the former fallback for partial and synthetic mounts.
    return levels.empty() ? std::string_view{} : std::string_view{levels.front()};
}

[[nodiscard]] inline std::optional<CreationStart> CreationStartHit(double x, double y) noexcept
{
    if (x >= 28 && x < 316)
    {
        if (y >= 159 && y < 213)
            return CreationStart::Training;
        if (y >= 225 && y < 279)
            return CreationStart::Campaign;
        if (y >= 302 && y < 338)
            return CreationStart::Closed;
    }
    return std::nullopt;
}

inline void DrawCreationStart(std::span<std::uint8_t> pixels,
    CreationStart choice, bool high_contrast) noexcept
{
    using namespace ipca_ui;
    const auto s = MakeSurface(pixels, 640U, 448U);
    if (!s.valid() || choice == CreationStart::Closed)
        return;
    const auto p = IpcaPalette::Make(high_contrast);
    const auto text = [&](std::string_view label, float x, float y, float h, Rgba8 color) {
        DrawIpcaTextRgba8(s, label, x, y, h, color, 0.10F, false);
    };
    FillRectBlend(s, 250, 15, 390, 36, p.backdrop_opaque);
    text("OFFLINE DEPLOYMENT", 350, 28, 10, p.cyan_bright);
    FillRoundedRectAa(s, 10, 56, 324, 332, 7, p.backdrop_opaque, p.border, 1.5F);
    text("STARTING MISSION", 28, 83, 14, p.ink);
    text("CHOOSE WHERE TO BEGIN", 28, 115, 9, p.cyan_bright);
    const auto row = [&](CreationStart value, float y, std::string_view label) {
        const bool active = choice == value;
        FillRoundedRectAa(s, 28, y, 288, 54, 4, active ? p.gold : p.card_bg,
            active ? p.ink : p.border, 1);
        text(label, 45, y + 20, 13, active ? p.dark_ink : p.ink);
    };
    row(CreationStart::Training, 159, "TRAINING");
    row(CreationStart::Campaign, 225, "FIRST MISSION");
    FillRoundedRectAa(s, 28, 302, 288, 36, 4, p.card_bg, p.border, 1);
    text("BACK TO AGENT", 45, 315, 10, p.ink);
    FillRectBlend(s, 0, 400, 640, 48, p.backdrop_opaque);
    DrawLineAa(s, 10, 401, 630, 401, 1, p.border);
    text("UP / DOWN   SELECT", 24, 420, 9, p.ink);
    text("ESC / EAST   BACK", 241, 420, 9, p.ink);
    text("ENTER / SOUTH   DEPLOY", 433, 420, 9, p.gold);
}
} // namespace omega::app
