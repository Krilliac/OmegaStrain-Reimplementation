#pragma once

#include "ipca_ui_theme.h"
#include "vanilla_fnt_text_renderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace omega::app
{
inline constexpr std::uint32_t kEnhancedHudWidth = 640U;
inline constexpr std::uint32_t kEnhancedHudHeight = 448U;
inline constexpr std::size_t kEnhancedHudSubRectCount = 5U;

struct EnhancedHudSubRect
{
    std::uint32_t x = 0U;
    std::uint32_t y = 0U;
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
};

// Preserved legacy sub-rect table for source compatibility; Wave 29 composites
// the authentic full-screen transparent RGBA8 HUD in a single alpha-blended blit.
inline constexpr std::array<EnhancedHudSubRect, kEnhancedHudSubRectCount> kEnhancedHudSubRects{{
    {96U, 8U, 448U, 24U},
    {14U, 386U, 204U, 50U},
    {422U, 386U, 204U, 50U},
    {310U, 223U, 20U, 2U},
    {319U, 214U, 2U, 20U},
}};

struct EnhancedHudRadarBlip
{
    float right_meters = 0.0F;
    float forward_meters = 0.0F;
    std::uint8_t kind = 0U; // 0=patrol yellow, 1=search amber, 2=alert red, 3=pickup green, 4=allied co-op teammate cyan
};

struct EnhancedHudSquadMate
{
    std::uint8_t slot = 0U;
    std::uint8_t health_percent = 100U;
    bool downed = false;
    bool firing = false;
};

enum class EnhancedHudWeaponSilhouette : std::uint8_t
{
    Auto = 0U,
    Carbine = 1U,
    Smg = 2U,
    Marksman = 3U,
    Sidearm = 4U,
    Gadget = 5U,
};

enum class ObjectiveElevation : std::uint8_t
{
    Level,
    Above,
    Below,
};

struct EnhancedTacticalHudData
{
    std::string_view level_code;
    std::uint32_t health_percent = 100U;
    std::uint32_t armor_percent = 100U;
    float danger_level = 0.0F; // [0..1]
    std::uint32_t ammo_in_mag = 0U;
    std::uint32_t ammo_reserve = 0U;
    std::uint32_t weapon_slot = 0U;
    std::string_view weapon_label = "PRIMARY";
    EnhancedHudWeaponSilhouette weapon_silhouette = EnhancedHudWeaponSilhouette::Auto;
    std::uint32_t objectives_completed = 0U;
    std::uint32_t objectives_total = 0U;
    std::uint32_t objective_distance_meters = 0U;
    ObjectiveElevation objective_elevation = ObjectiveElevation::Level;
    float objective_bearing_radians = 0.0F;
    char objective_bearing_arrow = '^';
    bool has_objective_target = false;
    bool objective_banner_active = false;
    std::uint8_t awareness_level = 0U; // 0=HIDDEN, 1=SEARCH, 2=ALERT
    bool in_cover = false;
    bool flashlight_on = false;
    bool aiming = false;
    bool target_locked = false;
    std::uint32_t target_lock_x = 320U;
    std::uint32_t target_lock_y = 224U;
    std::uint32_t target_health_percent = 100U;
    bool hit_marker_active = false;
    bool high_contrast = false;
    bool enhanced_preset = true;
    std::array<EnhancedHudRadarBlip, 16U> radar_blips{};
    std::size_t radar_blip_count = 0U;
    std::string objective_stage_label;
    std::uint32_t bonus_completed = 0U;
    std::uint32_t bonus_total = 0U;
    bool has_projected_objective = false;
    bool projected_objective_clamped = false;
    float projected_objective_x = 0.0F;
    float projected_objective_y = 0.0F;
    std::optional<float> objective_edge_y{};
    std::uint8_t objective_edge_blend = 0U;
    bool vanilla_style = false;
    VanillaBitmapFontView vanilla_font{};
    std::span<const std::uint8_t> disc_composed_rgba8{};
    std::array<EnhancedHudSquadMate, 3U> squad_mates{};
    std::size_t squad_mate_count = 0U;
    bool crouching = false;
    bool reloading = false;
    float reload_progress = 0.0F; // [0..1]
    float reticle_spread_px = 0.0F; // extra radial expansion in pixels [0..18]
};

namespace enhanced_tactical_hud_detail
{
// A guard can stand directly upstairs. Use the same center-to-center
// distance as guard selection, independent of camera pitch and pose.
// Zone radii and the VanillaDisc readout remain horizontal.
inline void SetObjectiveRange(EnhancedTacticalHudData& data, const float horizontal,
    const float height_delta, const bool guard) noexcept
{
    data.objective_elevation = ObjectiveElevation::Level;
    float distance = horizontal;
    if (guard && !data.vanilla_style && std::isfinite(height_delta))
    {
        distance = std::hypot(horizontal, height_delta);
        // Leave small ramps, stance changes and ordinary jumps unmarked.
        constexpr float elevation_threshold = 6.0F;
        if (std::fabs(height_delta) >= elevation_threshold)
            data.objective_elevation = height_delta > 0.0F
                ? ObjectiveElevation::Above : ObjectiveElevation::Below;
    }
    data.objective_distance_meters = std::isfinite(distance)
        ? static_cast<std::uint32_t>(std::clamp(distance + 0.5F, 0.0F, 9999.0F)) : 0U;
}

// The label ends 24 HUD pixels below the diamond. Leave a further
// seven pixels above the silhouette and stay below the top banner.
[[nodiscard]] inline float WaypointYAboveActor(float y, float top) noexcept
{
    if (!std::isfinite(top))
        return y;
    return std::min(y, std::max(62.0F, top - 31.0F));
}

[[nodiscard]] inline float WaypointYAbovePlayer(const float x, const float y,
    const float left, const float top, const float right, const float bottom,
    const bool npc_target = false) noexcept
{
    if (right <= left || bottom <= top || bottom <= 0.0F || top >= kEnhancedHudHeight)
        return y;
    const float clearance = std::max({left - x, x - right, y - bottom});
    const float raised = WaypointYAboveActor(y, top);
    if (npc_target)
    {
        // A nearby guard can cross the shoulder in one camera step. Bound
        // the vertical release by horizontal travel, independent of depth.
        return std::min(y, raised + 0.5F * std::max(0.0F, clearance - 22.0F));
    }
    const float weight = std::clamp((42.0F - clearance) / 20.0F, 0.0F, 1.0F);
    return y - weight * (y - raised);
}

[[nodiscard]] constexpr EnhancedHudWeaponSilhouette ResolveWeaponSilhouette(
    const EnhancedHudWeaponSilhouette requested, const std::uint32_t slot) noexcept
{
    switch (requested)
    {
    case EnhancedHudWeaponSilhouette::Carbine:
    case EnhancedHudWeaponSilhouette::Smg:
    case EnhancedHudWeaponSilhouette::Marksman:
    case EnhancedHudWeaponSilhouette::Sidearm:
    case EnhancedHudWeaponSilhouette::Gadget:
        return requested;
    case EnhancedHudWeaponSilhouette::Auto:
    default:
        break;
    }
    if (slot == 0U)
        return EnhancedHudWeaponSilhouette::Carbine;
    if (slot == 1U)
        return EnhancedHudWeaponSilhouette::Sidearm;
    return EnhancedHudWeaponSilhouette::Gadget;
}

inline void DrawWeaponSilhouette(const ipca_ui::Rgba8Surface s, const float x, const float y,
    const EnhancedHudWeaponSilhouette silhouette, const ipca_ui::Rgba8 fill,
    const ipca_ui::Rgba8 edge) noexcept
{
    using namespace ipca_ui;
    switch (silhouette)
    {
    case EnhancedHudWeaponSilhouette::Carbine:
        // Compact side-profile tactical carbine silhouette.
        FillRoundedRectAa(s, x + 2.0F, y + 6.0F, 12.0F, 7.0F, 1.5F, fill, edge, 0.8F); // stock
        FillRoundedRectAa(s, x + 13.0F, y + 4.0F, 24.0F, 7.5F, 1.5F, fill, edge, 0.8F); // receiver
        FillRoundedRectAa(s, x + 19.0F, y + 1.0F, 11.0F, 3.0F, 1.0F, fill, edge, 0.6F); // optic
        FillRoundedRectAa(s, x + 36.0F, y + 5.5F, 18.0F, 3.2F, 1.0F, fill, edge, 0.7F); // barrel
        DrawLineAa(s, x + 16.0F, y + 11.0F, x + 13.5F, y + 17.5F, 3.0F, fill); // grip
        DrawLineAa(s, x + 27.0F, y + 11.0F, x + 29.0F, y + 18.0F, 3.2F, fill); // magazine
        break;

    case EnhancedHudWeaponSilhouette::Smg:
        // Compact PDW / SMG silhouette: folding stock, boxy receiver, stick mag, vertical foregrip, stubby muzzle.
        DrawLineAa(s, x + 9.0F, y + 6.5F, x + 19.0F, y + 6.5F, 1.8F, fill, edge, 0.4F); // upper stock bar
        DrawLineAa(s, x + 9.0F, y + 6.0F, x + 9.0F, y + 12.5F, 2.2F, fill); // buttpad
        DrawLineAa(s, x + 9.5F, y + 12.0F, x + 18.5F, y + 9.5F, 1.4F, edge); // lower strut
        FillRoundedRectAa(s, x + 18.0F, y + 4.0F, 20.0F, 8.0F, 1.4F, fill, edge, 0.8F); // boxy receiver
        DrawLineAa(s, x + 20.0F, y + 4.0F, x + 20.0F, y + 2.0F, 1.5F, edge); // rear sight
        DrawLineAa(s, x + 36.5F, y + 4.0F, x + 36.5F, y + 1.8F, 1.5F, edge); // front sight
        FillRoundedRectAa(s, x + 37.5F, y + 5.5F, 10.5F, 4.0F, 1.2F, fill, edge, 0.7F); // stubby barrel/shroud
        DrawLineAa(s, x + 21.0F, y + 11.5F, x + 19.0F, y + 18.0F, 3.2F, fill); // rear grip
        FillRoundedRectAa(s, x + 27.5F, y + 11.0F, 3.6F, 8.5F, 0.8F, fill, edge, 0.7F); // vertical stick mag
        DrawLineAa(s, x + 35.5F, y + 11.5F, x + 35.5F, y + 17.5F, 2.5F, fill); // vertical foregrip
        break;

    case EnhancedHudWeaponSilhouette::Marksman:
        // Long precision sniper / DMR silhouette: cheek-rest stock, top tubular scope, long barrel + brake, bipod.
        FillRoundedRectAa(s, x + 0.0F, y + 7.0F, 14.0F, 6.5F, 1.4F, fill, edge, 0.8F); // stock
        FillRoundedRectAa(s, x + 4.0F, y + 5.0F, 7.5F, 2.5F, 0.8F, fill, edge, 0.5F); // cheek riser
        FillRoundedRectAa(s, x + 13.0F, y + 6.0F, 22.0F, 5.8F, 1.2F, fill, edge, 0.8F); // long receiver
        DrawLineAa(s, x + 18.0F, y + 6.0F, x + 18.0F, y + 3.2F, 1.6F, edge); // rear scope ring
        DrawLineAa(s, x + 28.0F, y + 6.0F, x + 28.0F, y + 3.2F, 1.6F, edge); // front scope ring
        FillRoundedRectAa(s, x + 14.5F, y + 0.8F, 18.5F, 2.8F, 0.9F, fill, edge, 0.6F); // optic tube
        FillRoundedRectAa(s, x + 31.0F, y + 0.0F, 4.5F, 4.2F, 0.9F, fill, edge, 0.7F); // objective bell
        FillRoundedRectAa(s, x + 34.5F, y + 7.2F, 23.5F, 2.5F, 0.8F, fill, edge, 0.6F); // long barrel
        FillRoundedRectAa(s, x + 57.5F, y + 6.5F, 4.5F, 3.8F, 0.8F, fill, edge, 0.7F); // muzzle brake
        DrawLineAa(s, x + 16.5F, y + 11.5F, x + 14.0F, y + 17.5F, 2.8F, fill); // grip
        FillRoundedRectAa(s, x + 23.0F, y + 11.5F, 6.5F, 4.2F, 0.8F, fill, edge, 0.6F); // low box mag
        DrawLineAa(s, x + 46.0F, y + 9.5F, x + 42.0F, y + 18.5F, 1.7F, edge); // bipod left leg
        DrawLineAa(s, x + 46.0F, y + 9.5F, x + 51.0F, y + 18.5F, 1.7F, edge); // bipod right leg
        break;

    case EnhancedHudWeaponSilhouette::Sidearm:
        // Sleek side-profile agency sidearm silhouette: slide, sights, trigger guard, angled grip.
        FillRoundedRectAa(s, x + 15.0F, y + 3.0F, 26.0F, 6.0F, 1.4F, fill, edge, 0.8F); // slide
        DrawLineAa(s, x + 17.0F, y + 2.8F, x + 17.0F, y + 1.5F, 1.5F, edge); // rear sight
        DrawLineAa(s, x + 39.0F, y + 2.8F, x + 39.0F, y + 1.5F, 1.5F, edge); // front sight
        FillRoundedRectAa(s, x + 40.5F, y + 4.5F, 5.0F, 2.5F, 0.8F, fill, edge, 0.6F); // muzzle
        DrawLineAa(s, x + 20.0F, y + 9.0F, x + 16.0F, y + 18.2F, 4.6F, fill); // angled grip
        DrawLineAa(s, x + 22.5F, y + 12.2F, x + 29.5F, y + 12.2F, 1.3F, edge); // trigger guard bottom
        DrawLineAa(s, x + 29.5F, y + 9.0F, x + 29.5F, y + 12.2F, 1.3F, edge); // trigger guard front
        DrawLineAa(s, x + 25.0F, y + 9.2F, x + 24.0F, y + 11.4F, 1.1F, fill); // trigger
        break;

    case EnhancedHudWeaponSilhouette::Gadget:
    case EnhancedHudWeaponSilhouette::Auto:
    default:
        // Tactical agency field canister/scanner silhouette: rugged housing, antenna, latch, emitter lens.
        FillRoundedRectAa(s, x + 17.0F, y + 4.0F, 22.0F, 13.0F, 2.8F, fill, edge, 0.9F); // chassis
        DrawLineAa(s, x + 21.0F, y + 4.0F, x + 21.0F, y + 0.5F, 1.6F, edge); // antenna
        DrawLineAa(s, x + 25.0F, y + 4.0F, x + 25.0F, y + 1.8F, 1.3F, edge); // latch left
        DrawLineAa(s, x + 25.0F, y + 1.8F, x + 33.0F, y + 1.8F, 1.3F, edge); // latch top
        DrawLineAa(s, x + 33.0F, y + 1.8F, x + 33.0F, y + 4.0F, 1.3F, edge); // latch right
        DrawFilledCircleAa(s, x + 31.5F, y + 10.5F, 3.6F, edge); // outer lens
        DrawFilledCircleAa(s, x + 31.5F, y + 10.5F, 1.7F, fill); // inner core
        DrawLineAa(s, x + 20.5F, y + 8.0F, x + 24.5F, y + 8.0F, 1.3F, edge); // status bar 1
        DrawLineAa(s, x + 20.5F, y + 11.0F, x + 24.5F, y + 11.0F, 1.3F, edge); // status bar 2
        DrawLineAa(s, x + 20.5F, y + 14.0F, x + 23.0F, y + 14.0F, 1.3F, edge); // status bar 3
        break;
    }
}

inline void DrawFlashlightIcon(const ipca_ui::Rgba8Surface s, const float x, const float y,
    const bool active, const bool high_contrast, const bool vanilla_mode = false) noexcept
{
    using namespace ipca_ui;
    const IpcaPalette p = IpcaPalette::Make(high_contrast);
    if (vanilla_mode && !high_contrast)
    {
        // Authentic chunky 2004 PS2 glowing sky-blue flashlight silhouette below the weapon bars.
        const Rgba8 body_fill = active
            ? Rgba8{72U, 168U, 246U, 236U}
            : Rgba8{36U, 102U, 188U, 188U};
        const Rgba8 edge = active
            ? Rgba8{192U, 234U, 255U, 255U}
            : Rgba8{88U, 174U, 244U, 230U};
        const Rgba8 glow = active
            ? Rgba8{56U, 152U, 242U, 180U}
            : Rgba8{32U, 108U, 208U, 95U};
        const float glow_r = active ? 3.4F : 1.8F;

        // Chunky flashlight handle + flared head bezel.
        FillRoundedRectAa(s, x, y + 3.0F, 15.0F, 7.5F, 1.8F, body_fill, edge, 1.2F);
        DrawFilledTriangleAa(s, x + 14.0F, y + 3.0F, x + 22.0F, y + 0.0F, x + 22.0F, y + 13.5F, body_fill);
        DrawFilledTriangleAa(s, x + 14.0F, y + 3.0F, x + 14.0F, y + 10.5F, x + 22.0F, y + 13.5F, body_fill);
        DrawLineAa(s, x + 14.0F, y + 3.0F, x + 22.0F, y + 0.0F, 1.5F, edge, glow, glow_r);
        DrawLineAa(s, x + 14.0F, y + 10.5F, x + 22.0F, y + 13.5F, 1.5F, edge, glow, glow_r);
        DrawLineAa(s, x + 22.0F, y + 0.0F, x + 22.0F, y + 13.5F, 1.8F, edge, glow, glow_r);
        if (active)
        {
            DrawLineAa(s, x + 25.0F, y + 6.8F, x + 35.0F, y + 6.8F, 1.8F, edge, glow, 3.2F);
            DrawLineAa(s, x + 25.0F, y + 3.2F, x + 34.0F, y + 0.2F, 1.5F, edge, glow, 2.6F);
            DrawLineAa(s, x + 25.0F, y + 10.4F, x + 34.0F, y + 13.4F, 1.5F, edge, glow, 2.6F);
        }
        return;
    }

    const Rgba8 outline = active
        ? (high_contrast ? Rgba8{255U, 255U, 0U, 255U} : Rgba8{198U, 246U, 255U, 255U})
        : WithAlpha(p.electric_blue, 175U);
    const Rgba8 glow = active
        ? WithAlpha(p.cyan_bright, 170U)
        : WithAlpha(p.electric_blue, 60U);
    const float glow_r = active ? 3.2F : 1.5F;

    // Handle cylinder + flared bezel.
    DrawLineAa(s, x, y + 3.0F, x + 12.0F, y + 3.0F, 1.5F, outline, glow, glow_r);
    DrawLineAa(s, x, y + 9.0F, x + 12.0F, y + 9.0F, 1.5F, outline, glow, glow_r);
    DrawLineAa(s, x, y + 3.0F, x, y + 9.0F, 1.5F, outline, glow, glow_r);
    DrawLineAa(s, x + 12.0F, y + 3.0F, x + 17.0F, y + 0.5F, 1.5F, outline, glow, glow_r);
    DrawLineAa(s, x + 12.0F, y + 9.0F, x + 17.0F, y + 11.5F, 1.5F, outline, glow, glow_r);
    DrawLineAa(s, x + 17.0F, y + 0.5F, x + 17.0F, y + 11.5F, 1.6F, outline, glow, glow_r);

    if (active)
    {
        // Glowing beam rays radiating from lens.
        DrawLineAa(s, x + 20.0F, y + 6.0F, x + 29.0F, y + 6.0F, 1.5F, outline, glow, 3.0F);
        DrawLineAa(s, x + 20.0F, y + 3.0F, x + 28.0F, y + 0.5F, 1.3F, outline, glow, 2.4F);
        DrawLineAa(s, x + 20.0F, y + 9.0F, x + 28.0F, y + 11.5F, 1.3F, outline, glow, 2.4F);
    }
}

inline void DrawEnhancedHudSquadStrip(const ipca_ui::Rgba8Surface s,
    const EnhancedTacticalHudData& data, const bool vanilla_mode) noexcept
{
    if (data.squad_mate_count == 0U || !s.valid())
        return;

    using namespace ipca_ui;
    const std::size_t count = std::min(data.squad_mate_count, data.squad_mates.size());
    constexpr float kTopY = 16.0F;
    constexpr float kRowStep = 16.0F;

    if (vanilla_mode)
    {
        // Compact, non-intrusive cyan .FNT teammate pills top-right (strictly y >= 16)
        // so VanillaDisc base backdrop, radar, and weapon bars stay undisturbed.
        constexpr float kPillX = 472.0F;
        constexpr float kPillW = 152.0F;
        constexpr float kPillH = 14.0F;
        for (std::size_t i = 0U; i < count; ++i)
        {
            const EnhancedHudSquadMate& mate = data.squad_mates[i];
            const std::uint32_t hp =
                mate.downed ? 0U : std::min<std::uint32_t>(mate.health_percent, 100U);
            const float ry = kTopY + static_cast<float>(i) * kRowStep;

            const Rgba8 pill_border = mate.downed
                ? Rgba8{214U, 48U, 48U, 232U}
                : Rgba8{66U, 158U, 238U, 224U};
            FillRoundedRectAa(s, kPillX, ry, kPillW, kPillH, 2.0F,
                Rgba8{4U, 13U, 24U, 206U}, pill_border, 1.0F);

            const Rgba8 dot_col = mate.downed
                ? Rgba8{232U, 54U, 54U, 255U}
                : (mate.firing
                    ? Rgba8{255U, 217U, 51U, 255U}
                    : (hp <= 35U ? Rgba8{244U, 184U, 56U, 255U} : Rgba8{116U, 218U, 255U, 255U}));
            DrawFilledCircleAa(s, kPillX + 7.0F, ry + 7.0F, 2.0F, dot_col);

            StackText label;
            label.AppendChar('P');
            label.AppendU32(static_cast<std::uint32_t>(mate.slot) + 1U);
            label.AppendChar(' ');
            if (mate.downed)
            {
                label.Append("DOWN");
            }
            else
            {
                label.AppendU32(hp);
                label.AppendChar('%');
            }

            const Rgba8 text_col = mate.downed
                ? Rgba8{255U, 128U, 128U, 255U}
                : Rgba8{166U, 228U, 255U, 255U};
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, label.View(),
                kPillX + 13.0F, ry + 3.0F, 8.0F, text_col, false, Rgba8{0U, 0U, 0U, 0U}, 84.0F);

            constexpr float kBarX = 572.0F;
            constexpr float kBarW = 46.0F;
            constexpr float kBarH = 5.0F;
            const float bar_y = ry + 4.5F;
            FillRoundedRectAa(s, kBarX, bar_y, kBarW, kBarH, 1.0F,
                Rgba8{8U, 22U, 40U, 230U}, Rgba8{66U, 158U, 238U, 165U}, 0.75F);
            if (mate.downed)
            {
                FillRoundedRectAa(s, kBarX + 1.0F, bar_y + 1.0F, kBarW - 2.0F, kBarH - 2.0F, 0.75F,
                    Rgba8{204U, 38U, 44U, 232U});
            }
            else if (hp > 0U)
            {
                const float fill_w = std::max(
                    2.0F, (kBarW - 2.0F) * (static_cast<float>(hp) / 100.0F));
                const Rgba8 fill_col = hp <= 35U
                    ? Rgba8{244U, 184U, 56U, 255U}
                    : Rgba8{84U, 208U, 255U, 255U};
                FillRoundedRectAa(s, kBarX + 1.0F, bar_y + 1.0F, fill_w, kBarH - 2.0F, 0.75F,
                    fill_col);
            }
        }
        return;
    }

    const IpcaPalette p = IpcaPalette::Make(data.high_contrast);
    bool any_downed = false;
    for (std::size_t i = 0U; i < count; ++i)
    {
        if (data.squad_mates[i].downed)
            any_downed = true;
    }

    constexpr float kStripX = 464.0F;
    constexpr float kStripW = 162.0F;
    const float strip_h = static_cast<float>(count) * kRowStep;
    const Rgba8 strip_fill = data.high_contrast
        ? Rgba8{0U, 0U, 0U, 240U}
        : Rgba8{7U, 15U, 28U, 196U};
    const Rgba8 strip_border = data.high_contrast
        ? Rgba8{255U, 255U, 255U, 255U}
        : (any_downed ? WithAlpha(p.danger_red, 224U) : WithAlpha(p.electric_blue, 210U));
    FillRoundedRectAa(s, kStripX, kTopY, kStripW, strip_h, 3.0F, strip_fill, strip_border, 1.1F);

    for (std::size_t i = 0U; i < count; ++i)
    {
        const EnhancedHudSquadMate& mate = data.squad_mates[i];
        const std::uint32_t hp =
            mate.downed ? 0U : std::min<std::uint32_t>(mate.health_percent, 100U);
        const float ry = kTopY + static_cast<float>(i) * kRowStep;

        if (i > 0U)
        {
            const Rgba8 sep_col = data.high_contrast
                ? Rgba8{176U, 176U, 176U, 190U}
                : WithAlpha(p.electric_blue, 84U);
            DrawLineAa(s, kStripX + 5.0F, ry, kStripX + kStripW - 5.0F, ry, 0.75F, sep_col);
        }

        const Rgba8 dot_col = mate.downed
            ? (data.high_contrast ? Rgba8{255U, 96U, 96U, 255U} : p.danger_red)
            : (mate.firing
                ? (data.high_contrast ? Rgba8{255U, 255U, 0U, 255U} : p.gold)
                : (hp <= 35U
                    ? (data.high_contrast ? Rgba8{255U, 214U, 0U, 255U} : p.amber_warn)
                    : (data.high_contrast ? Rgba8{0U, 255U, 255U, 255U} : p.cyan_bright)));
        DrawFilledCircleAa(s, kStripX + 8.0F, ry + 8.0F, 2.4F, dot_col);

        StackText label;
        label.AppendChar('P');
        label.AppendU32(static_cast<std::uint32_t>(mate.slot) + 1U);
        label.AppendChar(' ');
        if (mate.downed)
        {
            label.Append("DOWN");
        }
        else
        {
            label.AppendU32(hp);
            label.AppendChar('%');
        }

        const Rgba8 text_col = mate.downed
            ? (data.high_contrast ? Rgba8{255U, 120U, 120U, 255U} : Rgba8{255U, 118U, 118U, 255U})
            : (data.high_contrast ? Rgba8{255U, 255U, 255U, 255U} : p.ink);
        DrawIpcaTextRgba8(s, label.View(), kStripX + 14.0F, ry + 4.2F, 7.5F,
            text_col, 0.11F, false);

        constexpr float kBarX = 562.0F;
        constexpr float kBarW = 56.0F;
        constexpr float kBarH = 5.5F;
        const float bar_y = ry + 5.2F;
        const Rgba8 track_fill = data.high_contrast
            ? Rgba8{40U, 40U, 40U, 255U}
            : Rgba8{14U, 28U, 46U, 224U};
        const Rgba8 track_border = data.high_contrast
            ? Rgba8{220U, 220U, 220U, 255U}
            : WithAlpha(p.electric_blue, 140U);
        FillRoundedRectAa(s, kBarX, bar_y, kBarW, kBarH, 1.2F, track_fill, track_border, 0.75F);

        if (mate.downed)
        {
            const Rgba8 downed_fill = data.high_contrast
                ? Rgba8{255U, 82U, 82U, 255U}
                : Rgba8{196U, 36U, 44U, 236U};
            FillRoundedRectAa(s, kBarX + 1.0F, bar_y + 1.0F, kBarW - 2.0F, kBarH - 2.0F, 0.8F,
                downed_fill);
        }
        else if (hp > 0U)
        {
            const float fill_w = std::max(
                2.0F, (kBarW - 2.0F) * (static_cast<float>(hp) / 100.0F));
            const Rgba8 fill_col = hp <= 35U
                ? (data.high_contrast ? Rgba8{255U, 214U, 0U, 255U} : p.amber_warn)
                : (data.high_contrast ? Rgba8{0U, 255U, 255U, 255U} : p.cyan_bright);
            FillRoundedRectAa(s, kBarX + 1.0F, bar_y + 1.0F, fill_w, kBarH - 2.0F, 0.8F, fill_col);
        }
    }
}

inline void DrawEnhancedHudReticle(const ipca_ui::Rgba8Surface s,
    const std::uint32_t width, const std::uint32_t height,
    const EnhancedTacticalHudData& data, const ipca_ui::IpcaPalette& p) noexcept
{
    using namespace ipca_ui;
    if (!data.aiming)
        return;
    const float cx = static_cast<float>(width) * 0.5F;
    const float cy = static_cast<float>(height) * 0.5F;
    const float spread = std::isfinite(data.reticle_spread_px)
        ? std::clamp(data.reticle_spread_px, 0.0F, 18.0F)
        : 0.0F;
    const float inner = 4.0F + spread;
    const float outer = 14.0F + spread;
    const Rgba8 ret_core =
        data.high_contrast ? Rgba8{255U, 255U, 0U, 255U} : Rgba8{192U, 242U, 255U, 245U};
    const Rgba8 ret_glow = WithAlpha(p.electric_blue, 140U);
    DrawLineAa(s, cx - outer, cy, cx - inner, cy, 1.3F, ret_core, ret_glow, 1.8F);
    DrawLineAa(s, cx + inner, cy, cx + outer, cy, 1.3F, ret_core, ret_glow, 1.8F);
    DrawLineAa(s, cx, cy - outer, cx, cy - inner, 1.3F, ret_core, ret_glow, 1.8F);
    DrawLineAa(s, cx, cy + inner, cx, cy + outer, 1.3F, ret_core, ret_glow, 1.8F);
    DrawFilledCircleAa(s, cx, cy, 1.2F, Rgba8{255U, 255U, 255U, 255U});
}

inline void DrawEnhancedHudHitMarker(const ipca_ui::Rgba8Surface s,
    const std::uint32_t width, const std::uint32_t height,
    const EnhancedTacticalHudData& data, const ipca_ui::IpcaPalette& p) noexcept
{
    using namespace ipca_ui;
    if (!data.hit_marker_active)
        return;
    const float cx = static_cast<float>(width) * 0.5F;
    const float cy = static_cast<float>(height) * 0.5F;
    const Rgba8 hit_col = p.danger_red;
    const Rgba8 hit_glow = WithAlpha(p.danger_red, 165U);
    DrawLineAa(s, cx - 10.0F, cy - 10.0F, cx - 4.0F, cy - 4.0F, 1.8F, hit_col, hit_glow, 2.0F);
    DrawLineAa(s, cx + 4.0F, cy - 4.0F, cx + 10.0F, cy - 10.0F, 1.8F, hit_col, hit_glow, 2.0F);
    DrawLineAa(s, cx - 10.0F, cy + 10.0F, cx - 4.0F, cy + 4.0F, 1.8F, hit_col, hit_glow, 2.0F);
    DrawLineAa(s, cx + 4.0F, cy + 4.0F, cx + 10.0F, cy + 10.0F, 1.8F, hit_col, hit_glow, 2.0F);
}

inline void DrawEnhancedHudStanceAndReload(const ipca_ui::Rgba8Surface s,
    const std::uint32_t width, const std::uint32_t height,
    const EnhancedTacticalHudData& data, const ipca_ui::IpcaPalette& p,
    const bool vanilla_mode) noexcept
{
    using namespace ipca_ui;
    if ((!data.crouching && !data.reloading && data.ammo_in_mag > 0U) ||
        width < 320U || height < 420U)
        return;

    const float cx = static_cast<float>(width) * 0.5F;
    const Rgba8 ps2_ring_core{66U, 158U, 238U, 240U};
    const Rgba8 ps2_gold{255U, 217U, 51U, 255U};
    const Rgba8 ps2_white{244U, 248U, 255U, 255U};

    // Compact live reload progress bar centered at y=352..370 (clear of radar, weapon cluster,
    // VanillaDisc objective subtitle at y=398, and caption strip at y>=412).
    if (data.reloading)
    {
        constexpr float kBarW = 128.0F;
        constexpr float kBarH = 18.0F;
        const float bx = cx - kBarW * 0.5F;
        constexpr float kBy = 352.0F;
        const float progress = std::isfinite(data.reload_progress)
            ? std::clamp(data.reload_progress, 0.0F, 1.0F)
            : 0.0F;
        const Rgba8 bg = data.high_contrast
            ? Rgba8{0U, 0U, 0U, 242U}
            : (vanilla_mode ? Rgba8{4U, 13U, 24U, 224U} : Rgba8{8U, 18U, 34U, 212U});
        const Rgba8 bd = data.high_contrast
            ? p.gold
            : (vanilla_mode ? ps2_ring_core : WithAlpha(p.electric_blue, 215U));
        const Rgba8 fill_col = data.high_contrast ? p.gold : (vanilla_mode ? ps2_gold : p.amber_warn);
        const Rgba8 track_col = data.high_contrast
            ? Rgba8{24U, 24U, 24U, 240U}
            : Rgba8{10U, 22U, 38U, 220U};

        FillRoundedRectAa(s, bx, kBy, kBarW, kBarH, 2.5F, bg, bd, 1.0F);
        if (vanilla_mode)
        {
            const float tw = std::min(kBarW - 10.0F,
                MeasureVanillaBitmapTextWidth(data.vanilla_font, "RELOADING", 7.2F, 0.9F));
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "RELOADING",
                cx - tw * 0.5F, kBy + 2.0F, 7.2F, ps2_gold, false, {0U, 0U, 0U, 0U}, kBarW - 10.0F);
        }
        else
        {
            const float tw = MeasureIpcaTextWidth("RELOADING", 7.0F, 0.14F);
            DrawIpcaTextRgba8(s, "RELOADING", cx - tw * 0.5F, kBy + 2.2F, 7.0F,
                fill_col, 0.14F, false, {0U, 0U, 0U, 0U}, kBarW - 10.0F);
        }
        constexpr float kTrackInset = 5.0F;
        const float track_w = kBarW - kTrackInset * 2.0F;
        FillRoundedRectAa(s, bx + kTrackInset, kBy + 11.2F, track_w, 4.4F, 1.0F,
            track_col, WithAlpha(bd, 180U), 0.75F);
        if (progress > 0.01F)
        {
            FillRoundedRectAa(s, bx + kTrackInset + 1.0F, kBy + 12.1F,
                std::max(2.0F, (track_w - 2.0F) * progress), 2.6F, 0.6F, fill_col);
        }
    }
    else if (data.ammo_in_mag == 0U)
    {
        // Compact empty-magazine cue in the reload slot (y=354..369; zero diff when ammo_in_mag > 0U).
        const bool has_reserve = data.ammo_reserve > 0U;
        const std::string_view cue_lbl = has_reserve ? "[R] RELOAD" : "EMPTY";
        const float kCueW = has_reserve ? 90.0F : 66.0F;
        constexpr float kCueH = 15.0F;
        const float px = cx - kCueW * 0.5F;
        constexpr float kPy = 354.0F;
        const Rgba8 bg = data.high_contrast
            ? Rgba8{0U, 0U, 0U, 242U}
            : (vanilla_mode ? Rgba8{4U, 13U, 24U, 224U} : Rgba8{10U, 24U, 42U, 216U});
        const Rgba8 accent = data.high_contrast
            ? p.gold
            : (has_reserve ? (vanilla_mode ? ps2_gold : p.gold)
                           : Rgba8{236U, 64U, 56U, 255U});
        FillRoundedRectAa(s, px, kPy, kCueW, kCueH, 2.5F, bg, accent, 1.0F);
        if (vanilla_mode)
        {
            const float tw = std::min(kCueW - 8.0F,
                MeasureVanillaBitmapTextWidth(data.vanilla_font, cue_lbl, 8.0F, 0.9F));
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, cue_lbl,
                cx - tw * 0.5F, kPy + 3.2F, 8.0F, accent, false, {0U, 0U, 0U, 0U}, kCueW - 8.0F);
        }
        else
        {
            const float tw = MeasureIpcaTextWidth(cue_lbl, 7.8F, 0.13F);
            DrawIpcaTextRgba8(s, cue_lbl, cx - tw * 0.5F, kPy + 3.6F, 7.8F,
                accent, 0.13F, false, {0U, 0U, 0U, 0U}, kCueW - 8.0F);
        }
    }

    // Put stance beside the weapon cluster, clear of the crouched hands.
    // Keep the same vertical band between reload and the objective text.
    if (data.crouching)
    {
        const std::string_view label = data.in_cover ? "COVER" : "CROUCH";
        constexpr float kPillW = 66.0F;
        constexpr float kPillH = 15.0F;
        const float stance_x = width >= kEnhancedHudWidth
            ? static_cast<float>(width) - 236.0F : cx;
        const float px = stance_x - kPillW * 0.5F;
        constexpr float kPy = 376.0F;
        const Rgba8 bg = data.high_contrast
            ? Rgba8{0U, 0U, 0U, 242U}
            : (vanilla_mode ? Rgba8{4U, 13U, 24U, 224U} : Rgba8{10U, 24U, 42U, 216U});
        const Rgba8 accent = data.high_contrast
            ? p.gold
            : (data.in_cover ? (vanilla_mode ? ps2_gold : p.gold)
                             : (vanilla_mode ? ps2_ring_core : p.cyan_bright));
        FillRoundedRectAa(s, px, kPy, kPillW, kPillH, 2.5F, bg, accent, 1.0F);
        if (vanilla_mode)
        {
            const float tw = std::min(kPillW - 8.0F,
                MeasureVanillaBitmapTextWidth(data.vanilla_font, label, 8.0F, 0.9F));
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, label,
                stance_x - tw * 0.5F, kPy + 3.2F, 8.0F,
                data.in_cover ? ps2_gold : ps2_white, false, {0U, 0U, 0U, 0U}, kPillW - 8.0F);
        }
        else
        {
            const float tw = MeasureIpcaTextWidth(label, 7.8F, 0.14F);
            DrawIpcaTextRgba8(s, label, stance_x - tw * 0.5F, kPy + 3.6F, 7.8F,
                accent, 0.14F, false, {0U, 0U, 0U, 0U}, kPillW - 8.0F);
        }
    }
}

inline void DrawEnhancedHudTargetLock(const ipca_ui::Rgba8Surface s,
    const std::uint32_t width, const std::uint32_t height,
    const EnhancedTacticalHudData& data, const ipca_ui::IpcaPalette& p,
    const bool vanilla_mode) noexcept
{
    using namespace ipca_ui;
    if (!data.target_locked)
        return;

    if (vanilla_mode)
    {
        // Authentic 2004 PS2 green 4-arc circular target lock + 4 outward ticks (psxdc_19_ss12.jpg).
        const float tx = static_cast<float>(
            std::clamp<std::uint32_t>(data.target_lock_x, 28U, width > 28U ? width - 28U : width));
        const float ty = static_cast<float>(
            std::clamp<std::uint32_t>(data.target_lock_y, 88U, height > 28U ? height - 28U : height));
        constexpr float kLockR = 17.5F;
        const Rgba8 green_core{46U, 214U, 68U, 245U};
        const Rgba8 green_glow{26U, 168U, 46U, 130U};
        const Rgba8 ps2_danger_red{214U, 28U, 28U, 242U};

        // 4 green curved circle arcs (top, bottom, right, left) with diagonal gaps.
        DrawGlowingArcAa(s, tx, ty, kLockR, -0.68F * kPi, -0.32F * kPi, 2.0F, green_core, green_glow, 2.2F);
        DrawGlowingArcAa(s, tx, ty, kLockR, 0.32F * kPi, 0.68F * kPi, 2.0F, green_core, green_glow, 2.2F);
        DrawGlowingArcAa(s, tx, ty, kLockR, -0.18F * kPi, 0.18F * kPi, 2.0F, green_core, green_glow, 2.2F);
        DrawGlowingArcAa(s, tx, ty, kLockR, 0.82F * kPi, 1.18F * kPi, 2.0F, green_core, green_glow, 2.2F);

        // 4 outward green cardinal ticks.
        DrawLineAa(s, tx, ty - kLockR - 1.5F, tx, ty - kLockR - 6.5F, 1.8F, green_core, green_glow, 1.8F);
        DrawLineAa(s, tx, ty + kLockR + 1.5F, tx, ty + kLockR + 6.5F, 1.8F, green_core, green_glow, 1.8F);
        DrawLineAa(s, tx - kLockR - 1.5F, ty, tx - kLockR - 6.5F, ty, 1.8F, green_core, green_glow, 1.8F);
        DrawLineAa(s, tx + kLockR + 1.5F, ty, tx + kLockR + 6.5F, ty, 1.8F, green_core, green_glow, 1.8F);

        // Compact center pip + subtle target HP bar underneath.
        DrawFilledCircleAa(s, tx, ty, 1.8F, green_core);
        const float thp = static_cast<float>(std::min(data.target_health_percent, 100U)) / 100.0F;
        FillRoundedRectAa(s, tx - 14.0F, ty + kLockR + 9.0F, 28.0F, 4.0F, 0.8F,
            Rgba8{6U, 14U, 10U, 195U}, WithAlpha(green_core, 190U), 0.8F);
        if (thp > 0.01F)
        {
            FillRoundedRectAa(s, tx - 13.0F, ty + kLockR + 10.0F, 26.0F * thp, 2.0F, 0.5F,
                ps2_danger_red);
        }
        return;
    }

    const float tx = static_cast<float>(
        std::clamp<std::uint32_t>(data.target_lock_x, 24U, width > 24U ? width - 24U : width));
    const float ty = static_cast<float>(
        std::clamp<std::uint32_t>(data.target_lock_y, 24U, height > 24U ? height - 24U : height));
    constexpr float kHalf = 16.0F;
    constexpr float kLeg = 6.5F;
    const Rgba8 lock_col =
        data.high_contrast ? Rgba8{255U, 255U, 0U, 255U} : Rgba8{255U, 96U, 64U, 255U};
    const Rgba8 lock_glow = WithAlpha(lock_col, 140U);

    // 4-corner Syphon Filter target-lock brackets.
    DrawLineAa(s, tx - kHalf, ty - kHalf, tx - kHalf + kLeg, ty - kHalf, 1.8F, lock_col, lock_glow, 2.0F);
    DrawLineAa(s, tx - kHalf, ty - kHalf, tx - kHalf, ty - kHalf + kLeg, 1.8F, lock_col, lock_glow, 2.0F);
    DrawLineAa(s, tx + kHalf, ty - kHalf, tx + kHalf - kLeg, ty - kHalf, 1.8F, lock_col, lock_glow, 2.0F);
    DrawLineAa(s, tx + kHalf, ty - kHalf, tx + kHalf, ty - kHalf + kLeg, 1.8F, lock_col, lock_glow, 2.0F);
    DrawLineAa(s, tx - kHalf, ty + kHalf, tx - kHalf + kLeg, ty + kHalf, 1.8F, lock_col, lock_glow, 2.0F);
    DrawLineAa(s, tx - kHalf, ty + kHalf, tx - kHalf, ty + kHalf - kLeg, 1.8F, lock_col, lock_glow, 2.0F);
    DrawLineAa(s, tx + kHalf, ty + kHalf, tx + kHalf - kLeg, ty + kHalf, 1.8F, lock_col, lock_glow, 2.0F);
    DrawLineAa(s, tx + kHalf, ty + kHalf, tx + kHalf, ty + kHalf - kLeg, 1.8F, lock_col, lock_glow, 2.0F);

    // Inner lock diamond.
    DrawLineAa(s, tx, ty - 6.0F, tx + 6.0F, ty, 1.2F, p.gold);
    DrawLineAa(s, tx + 6.0F, ty, tx, ty + 6.0F, 1.2F, p.gold);
    DrawLineAa(s, tx, ty + 6.0F, tx - 6.0F, ty, 1.2F, p.gold);
    DrawLineAa(s, tx - 6.0F, ty, tx, ty - 6.0F, 1.2F, p.gold);

    // Target HP strip underneath.
    const float thp = static_cast<float>(std::min(data.target_health_percent, 100U)) / 100.0F;
    DrawAngledParallelogramBarAa(s, tx - 16.0F, ty + kHalf + 4.0F, 32.0F, 4.5F, 2.0F, thp,
        p.health_crimson, Rgba8{12U, 18U, 26U, 200U}, WithAlpha(lock_col, 200U));
}
} // namespace enhanced_tactical_hud_detail

// [game/main/render thread; pure, allocation-free] Rasterizes the authentic transparent-exterior
// tactical HUD (circular bottom-left radar, glowing bottom-right C-arc weapon/armor/health/
// flashlight cluster, optional objective callout, and context-sensitive reticle/target
// lock) into a caller-provided RGBA8 buffer (640x448). Trailing bytes are never modified.
template <typename GlyphFn>
inline void RasterizeEnhancedHudPanelRgba8(std::span<std::uint8_t> rgba8_out,
    const std::uint32_t width, const std::uint32_t height,
    const EnhancedTacticalHudData& data, GlyphFn&& glyph_fn) noexcept
{
    (void)glyph_fn;
    using namespace ipca_ui;
    const Rgba8Surface s = MakeSurface(rgba8_out, width, height);
    if (!s.valid())
        return;

    // 100% transparent exterior so the 3D scene stays completely unobscured.
    ClearSurface(s, Rgba8{0U, 0U, 0U, 0U});

    const bool vanilla_mode = data.vanilla_style && !data.high_contrast;
    if (vanilla_mode && width > 0U && height > 0U &&
        data.disc_composed_rgba8.size() ==
            static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U)
    {
        std::copy(data.disc_composed_rgba8.begin(), data.disc_composed_rgba8.end(), rgba8_out.begin());
        const IpcaPalette p_disc = IpcaPalette::Make(false);
        enhanced_tactical_hud_detail::DrawEnhancedHudReticle(s, width, height, data, p_disc);
        enhanced_tactical_hud_detail::DrawEnhancedHudTargetLock(
            s, width, height, data, p_disc, true);
        enhanced_tactical_hud_detail::DrawEnhancedHudHitMarker(s, width, height, data, p_disc);
        enhanced_tactical_hud_detail::DrawEnhancedHudStanceAndReload(
            s, width, height, data, p_disc, true);
        if (data.squad_mate_count > 0U)
        {
            enhanced_tactical_hud_detail::DrawEnhancedHudSquadStrip(s, data, true);
        }
        return;
    }

    const IpcaPalette p = IpcaPalette::Make(data.high_contrast);
    const Rgba8 ps2_ring_core{66U, 158U, 238U, 240U};
    const Rgba8 ps2_ring_glow{32U, 108U, 208U, 135U};
    const Rgba8 ps2_danger_red{214U, 28U, 28U, 242U};
    const Rgba8 ps2_danger_glow{236U, 34U, 34U, 148U};
    const Rgba8 ps2_gold{255U, 217U, 51U, 255U};
    const Rgba8 ps2_white{244U, 248U, 255U, 255U};
    const float danger = std::isfinite(data.danger_level)
        ? std::clamp(data.danger_level, 0.0F, 1.0F)
        : 0.0F;

    // 1. Bottom-Left Circular Tactical Radar — ZERO rectangular box.
    {
        const float kCx = vanilla_mode ? 68.0F : 74.0F;
        const float kCy = vanilla_mode ? 376.0F : 374.0F;
        const float kRadius = vanilla_mode ? 50.0F : 52.0F;
        constexpr float kRadarRangeMeters = 45.0F;

        const Rgba8 radar_fill = data.high_contrast
            ? Rgba8{0U, 0U, 0U, 212U}
            : (vanilla_mode ? Rgba8{4U, 11U, 22U, 198U} : Rgba8{7U, 15U, 28U, 168U});
        DrawFilledCircleAa(s, kCx, kCy, kRadius, radar_fill);

        if (vanilla_mode)
        {
            // Authentic 2004 PS2 Radar: clean dark disc with ONLY ONE faint inner circle (r=25).
            DrawGlowingCircleRingAa(s, kCx, kCy, 25.0F, 1.0F,
                Rgba8{66U, 158U, 238U, 72U}, {0U, 0U, 0U, 0U}, 0.0F);
        }
        else
        {
            // Inner tactical range ring & subtle cardinal ticks.
            const Rgba8 inner_ring = WithAlpha(p.electric_blue, data.high_contrast ? 160U : 96U);
            DrawGlowingCircleRingAa(s, kCx, kCy, 22.0F, 1.0F, inner_ring, {0U, 0U, 0U, 0U}, 0.0F);
            DrawLineAa(s, kCx, kCy - kRadius + 2.0F, kCx, kCy - kRadius + 8.0F, 1.2F, inner_ring);
            DrawLineAa(s, kCx, kCy + kRadius - 8.0F, kCx, kCy + kRadius - 2.0F, 1.2F, inner_ring);
            DrawLineAa(s, kCx - kRadius + 2.0F, kCy, kCx - kRadius + 8.0F, kCy, 1.2F, inner_ring);
            DrawLineAa(s, kCx + kRadius - 8.0F, kCy, kCx + kRadius - 2.0F, kCy, 1.2F, inner_ring);
        }

        // Outer ring: pure glowing sky/ice-blue in Vanilla Disc (ZERO magenta/red lerp),
        // electric blue (red-tinted on alert) in Custom IPCA.
        if (vanilla_mode)
        {
            DrawGlowingCircleRingAa(s, kCx, kCy, kRadius, 2.3F, ps2_ring_core, ps2_ring_glow, 4.4F);

            // Dedicated PS2 Danger Meter crescent hugging the RIGHT outer edge of the Radar.
            constexpr float kDangerTopAng = -0.24F * kPi;
            constexpr float kDangerBotAng = 0.26F * kPi;
            constexpr float kDangerSpan = kDangerBotAng - kDangerTopAng;
            const float danger_r = kRadius + 6.5F;
            DrawGlowingArcAa(s, kCx, kCy, danger_r, kDangerTopAng, kDangerBotAng, 4.4F,
                Rgba8{10U, 15U, 26U, 170U}, {0U, 0U, 0U, 0U}, 0.0F);
            DrawGlowingArcAa(s, kCx, kCy, danger_r + 2.6F, kDangerTopAng, kDangerBotAng, 0.9F,
                Rgba8{124U, 168U, 206U, 128U}, {0U, 0U, 0U, 0U}, 0.0F);

            const float danger_fill =
                (data.awareness_level >= 1U && danger < 0.12F) ? 0.12F : danger;
            if (danger_fill > 0.01F)
            {
                const float fill_start = kDangerBotAng - danger_fill * kDangerSpan;
                DrawGlowingArcAa(s, kCx, kCy, danger_r, fill_start, kDangerBotAng, 3.8F,
                    ps2_danger_red, ps2_danger_glow, 3.2F);
            }
        }
        else
        {
            const Rgba8 ring_core = data.awareness_level >= 2U
                ? LerpColor(p.electric_blue, p.danger_red, 0.35F + 0.45F * danger)
                : p.electric_blue;
            const Rgba8 ring_glow = WithAlpha(ring_core, 130U);
            DrawGlowingCircleRingAa(s, kCx, kCy, kRadius, 2.3F, ring_core, ring_glow, 4.5F);
        }

        // Rotating relative radar blips (capped at 16).
        // Pass 1 renders NPC/pickup blips; Pass 2 renders allied co-op teammates (kind==4) on top.
        const std::size_t blip_count = std::min(data.radar_blip_count, data.radar_blips.size());
        const float max_blip_radius = vanilla_mode ? 43.0F : 45.0F;
        const float meters_to_pixels = max_blip_radius / kRadarRangeMeters;
        struct Marker
        {
            float x = 0.0F;
            float y = 0.0F;
            std::uint8_t kind = 0U;
            std::uint32_t count = 1U;
            bool distant_enemy = false;
        };
        std::array<Marker, std::tuple_size_v<decltype(data.radar_blips)>> markers{};
        std::size_t marker_count = 0U;
        for (std::size_t i = 0U; i < blip_count; ++i)
        {
            const auto& blip = data.radar_blips[i];
            const float dist = std::hypot(blip.right_meters, blip.forward_meters);
            if (!std::isfinite(dist))
                continue;
            const bool distant = dist > kRadarRangeMeters;
            const float scale = distant ? max_blip_radius / dist : meters_to_pixels;
            const float x = kCx + blip.right_meters * scale;
            const float y = kCy - blip.forward_meters * scale;
            const bool distant_enemy = !vanilla_mode && distant && blip.kind <= 2U;
            if (distant_enemy)
            {
                // Group only contacts clamped to the rim. Keep the first bearing
                // and the highest alert state. Leave room for a two-digit badge.
                constexpr float kSpacing = 14.0F;
                auto placed = std::span{markers}.first(marker_count);
                const auto match = std::find_if(placed.begin(), placed.end(), [&](const Marker& m) {
                    const float dx = m.x - x;
                    const float dy = m.y - y;
                    return m.distant_enemy && dx * dx + dy * dy < kSpacing * kSpacing;
                });
                if (match != placed.end())
                {
                    ++match->count;
                    match->kind = std::max(match->kind, blip.kind);
                    continue;
                }
            }
            markers[marker_count++] = Marker{x, y, blip.kind, 1U, distant_enemy};
        }

        const auto active = std::span{markers}.first(marker_count);
        // Finish clustering before insetting badges. Text and the objective
        // clearance check must use the same centres.
        const auto badge_radius = [](const Marker& m) { return m.count < 10U ? 5.6F : 7.2F; };
        for (auto& m : active)
        {
            if (m.count < 2U)
                continue;
            const float inset = (kRadius - badge_radius(m) - 3.0F) / max_blip_radius;
            m.x = kCx + (m.x - kCx) * inset;
            m.y = kCy + (m.y - kCy) * inset;
        }
        for (const auto& blip : active)
        {
            if (blip.kind == 4U)
                continue;
            const float bx = blip.x;
            const float by = blip.y;
            if (blip.kind == 3U)
            {
                // Pickup dot (emerald green).
                DrawFilledCircleAa(s, bx, by, 2.6F, p.green_ok);
            }
            else
            {
                // Enemy triangle (0=patrol yellow, 1=search amber, 2=alert red).
                const Rgba8 blip_col = blip.kind >= 2U
                    ? p.danger_red
                    : (blip.kind == 1U ? p.amber_warn : p.gold);
                const std::uint32_t count = blip.count;
                if (count == 1U)
                {
                    DrawFilledTriangleAa(s, bx, by - 3.6F, bx - 3.2F, by + 2.8F, bx + 3.2F, by + 2.8F,
                        blip_col);
                    continue;
                }
                StackText label;
                label.AppendU32(count);
                constexpr float kHeight = 6.8F;
                const float w = MeasureIpcaTextWidth(label.View(), kHeight, 0.0F);
                DrawFilledCircleAa(s, bx, by, badge_radius(blip), blip_col);
                DrawIpcaTextRgba8(s, label.View(), bx - w * 0.5F, by - kHeight * 0.5F,
                    kHeight, Rgba8{3U, 9U, 18U, 255U}, 0.0F, false);
            }
        }

        const Rgba8 ally_core =
            data.high_contrast ? Rgba8{0U, 244U, 255U, 255U} : Rgba8{64U, 236U, 255U, 255U};
        const Rgba8 ally_ring =
            data.high_contrast ? Rgba8{0U, 244U, 255U, 255U} : Rgba8{56U, 212U, 255U, 215U};
        const Rgba8 ally_glow =
            data.high_contrast ? Rgba8{0U, 220U, 255U, 125U} : Rgba8{36U, 186U, 255U, 130U};
        const Rgba8 ally_center =
            data.high_contrast ? Rgba8{255U, 255U, 255U, 255U} : Rgba8{224U, 252U, 255U, 255U};
        for (const auto& blip : active)
        {
            if (blip.kind != 4U)
                continue;
            const float bx = blip.x;
            const float by = blip.y;
            // Allied Co-Op Teammate: glowing cyan halo ring + filled diamond + bright center gleam.
            DrawGlowingCircleRingAa(s, bx, by, 4.8F, data.high_contrast ? 1.2F : 1.0F,
                ally_ring, ally_glow, 1.8F);
            DrawFilledTriangleAa(s, bx, by - 3.6F, bx - 3.2F, by, bx + 3.2F, by, ally_core);
            DrawFilledTriangleAa(s, bx, by + 3.6F, bx - 3.2F, by, bx + 3.2F, by, ally_core);
            DrawFilledCircleAa(s, bx, by, 1.1F, ally_center);
        }

        // Center hollow player triangle (compact PS2 hollow triangle in Vanilla Disc).
        if (vanilla_mode)
        {
            const Rgba8 tri_col{206U, 236U, 255U, 255U};
            DrawLineAa(s, kCx, kCy - 6.0F, kCx - 4.5F, kCy + 4.4F, 1.35F, tri_col, ps2_ring_glow, 1.4F);
            DrawLineAa(s, kCx, kCy - 6.0F, kCx + 4.5F, kCy + 4.4F, 1.35F, tri_col, ps2_ring_glow, 1.4F);
            DrawLineAa(s, kCx - 4.5F, kCy + 4.4F, kCx + 4.5F, kCy + 4.4F, 1.25F, tri_col);
        }
        else
        {
            const Rgba8 chevron_glow = WithAlpha(p.electric_blue, 140U);
            DrawLineAa(s, kCx, kCy - 7.5F, kCx - 5.5F, kCy + 5.5F, 1.5F, p.cyan_bright, chevron_glow, 1.8F);
            DrawLineAa(s, kCx, kCy - 7.5F, kCx + 5.5F, kCy + 5.5F, 1.5F, p.cyan_bright, chevron_glow, 1.8F);
            DrawLineAa(s, kCx - 5.5F, kCy + 5.5F, kCx, kCy + 2.0F, 1.3F, p.cyan_bright);
            DrawLineAa(s, kCx + 5.5F, kCy + 5.5F, kCx, kCy + 2.0F, 1.3F, p.cyan_bright);
        }

        // Directional compass / objective indicator.
        if (vanilla_mode)
        {
            // Bright white-cyan outward-pointing North/compass triangle sliding ON outer rim (r+1..r+7.5).
            const float bearing =
                (data.has_objective_target && std::isfinite(data.objective_bearing_radians))
                    ? data.objective_bearing_radians
                    : 0.0F;
            const float dir_x = std::sin(bearing);
            const float dir_y = -std::cos(bearing);
            const float perp_x = -dir_y;
            const float perp_y = dir_x;
            const float tip_x = kCx + dir_x * (kRadius + 7.5F);
            const float tip_y = kCy + dir_y * (kRadius + 7.5F);
            const float base_x = kCx + dir_x * (kRadius + 1.0F);
            const float base_y = kCy + dir_y * (kRadius + 1.0F);
            DrawFilledTriangleAa(s, tip_x, tip_y,
                base_x + perp_x * 4.2F, base_y + perp_y * 4.2F,
                base_x - perp_x * 4.2F, base_y - perp_y * 4.2F,
                Rgba8{216U, 244U, 255U, 255U});

            if (data.has_objective_target && std::isfinite(data.objective_bearing_radians))
            {
                // Small objective square nested on inner rim.
                const float sq_x = kCx + dir_x * (kRadius - 6.8F);
                const float sq_y = kCy + dir_y * (kRadius - 6.8F);
                FillRoundedRectAa(s, sq_x - 2.6F, sq_y - 2.6F, 5.2F, 5.2F, 0.5F,
                    Rgba8{255U, 214U, 72U, 255U}, Rgba8{255U, 244U, 196U, 240U}, 0.7F);
            }
        }
        else if (data.has_objective_target && std::isfinite(data.objective_bearing_radians))
        {
            const float b = data.objective_bearing_radians;
            const float dir_x = std::sin(b);
            const float dir_y = -std::cos(b);
            const float perp_x = -dir_y;
            const float perp_y = dir_x;

            // Directional rim wedge.
            const float tip_x = kCx + dir_x * (kRadius + 4.5F);
            const float tip_y = kCy + dir_y * (kRadius + 4.5F);
            const float base_x = kCx + dir_x * (kRadius - 4.5F);
            const float base_y = kCy + dir_y * (kRadius - 4.5F);
            DrawFilledTriangleAa(s, tip_x, tip_y,
                base_x + perp_x * 4.5F, base_y + perp_y * 4.5F,
                base_x - perp_x * 4.5F, base_y - perp_y * 4.5F,
                p.cyan_bright);

            // Keep the wedge fixed. Slide the diamond inward on its true
            // bearing when the usual rim position would hide a contact.
            float distance = kRadius - 8.5F;
            for (const float candidate : {kRadius - 8.5F, 29.0F, 18.0F})
            {
                const float x = kCx + dir_x * candidate;
                const float y = kCy + dir_y * candidate;
                const bool busy = std::any_of(active.begin(), active.end(), [&](const Marker& m) {
                    const float radius = m.count > 1U ? badge_radius(m) :
                        (m.kind == 4U ? 5.5F : 3.8F);
                    const float gap = radius + 4.8F;
                    const float u = m.x - x, v = m.y - y;
                    return u * u + v * v < gap * gap;
                });
                if (!busy)
                {
                    distance = candidate;
                    break;
                }
            }
            const float dx = kCx + dir_x * distance;
            const float dy = kCy + dir_y * distance;
            const Rgba8 diamond_col =
                data.high_contrast ? Rgba8{255U, 255U, 0U, 255U} : Rgba8{255U, 152U, 36U, 255U};
            DrawFilledTriangleAa(s, dx, dy - 3.8F, dx - 3.4F, dy, dx + 3.4F, dy, diamond_col);
            DrawFilledTriangleAa(s, dx, dy + 3.8F, dx - 3.4F, dy, dx + 3.4F, dy, diamond_col);
        }

        // Subtle CVR pill on upper-right radar rim ONLY when in_cover is true.
        if (data.in_cover)
        {
            if (vanilla_mode)
            {
                const float cvr_x = kCx + 26.0F;
                const float cvr_y = kCy - 60.0F;
                FillRoundedRectAa(s, cvr_x, cvr_y, 30.0F, 13.0F, 2.0F,
                    Rgba8{4U, 13U, 24U, 224U}, ps2_ring_core, 1.0F);
                const float cw = MeasureVanillaBitmapTextWidth(data.vanilla_font, "CVR", 8.0F, 0.8F);
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "CVR",
                    cvr_x + std::max(2.0F, (30.0F - cw) * 0.5F), cvr_y + 2.5F, 8.0F,
                    ps2_white, false, {0U, 0U, 0U, 0U}, 26.0F);
            }
            else
            {
                FillRoundedRectAa(s, kCx + 34.0F, kCy - 49.0F, 30.0F, 13.0F, 3.0F,
                    data.high_contrast ? Rgba8{0U, 0U, 0U, 240U} : Rgba8{12U, 36U, 62U, 224U},
                    p.cyan_bright, 1.1F);
                DrawIpcaTextRgba8(s, "CVR", kCx + 39.0F, kCy - 46.2F, 7.5F,
                    p.cyan_bright, 0.12F, false);
            }
        }
    }

    // 2. Bottom-Right Glowing Blue Crescent Cluster.
    if (vanilla_mode)
    {
        // Authentic 2004 PS2 Weapon/Bars/Gadget Cluster (manual_n18.jpg / psxdc_11_ss4.jpg):
        // Mirrored glowing sky-blue crescent curving along the LEFT side (0.60*pi..1.40*pi, shaped '(').
        constexpr float kAcx = 584.0F;
        constexpr float kAcy = 382.0F;
        constexpr float kArcRadius = 52.0F;

        DrawFilledCircleAa(s, kAcx, kAcy, kArcRadius - 1.0F, Rgba8{4U, 11U, 22U, 194U});
        DrawGlowingArcAa(s, kAcx, kAcy, kArcRadius, 0.60F * kPi, 1.40F * kPi,
            3.0F, ps2_ring_core, ps2_ring_glow, 4.6F);
        DrawGlowingArcAa(s, kAcx, kAcy, kArcRadius - 4.2F, 0.66F * kPi, 1.34F * kPi,
            0.9F, Rgba8{148U, 214U, 255U, 118U}, {0U, 0U, 0U, 0U}, 0.0F);

        // Shaded gunmetal-silver weapon silhouette in upper crescent.
        const EnhancedHudWeaponSilhouette resolved_silhouette =
            enhanced_tactical_hud_detail::ResolveWeaponSilhouette(
                data.weapon_silhouette, data.weapon_slot);
        enhanced_tactical_hud_detail::DrawWeaponSilhouette(
            s, 546.0F, 343.0F, resolved_silhouette,
            Rgba8{184U, 198U, 214U, 248U}, Rgba8{88U, 108U, 132U, 255U});

        // Right-aligned .FNT mag/reserve numerals (x <= 620, y = 367).
        StackText ammo_text;
        ammo_text.AppendU32(data.ammo_in_mag);
        ammo_text.AppendChar('/');
        ammo_text.AppendU32(data.ammo_reserve);
        const Rgba8 ammo_col = data.ammo_in_mag == 0U
            ? ps2_danger_red
            : (data.ammo_in_mag <= 3U ? ps2_gold : ps2_white);
        const float ammo_w =
            MeasureVanillaBitmapTextWidth(data.vanilla_font, ammo_text.View(), 11.8F, 1.0F);
        const float ax = std::max(538.0F, 620.0F - ammo_w);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, ammo_text.View(), ax, 367.0F, 11.8F,
            ammo_col, true, Rgba8{48U, 138U, 224U, 72U}, 620.0F - ax);

        // Two sleek thin horizontal bars stacked flush inside ONE shared metallic silver-slate
        // beveled frame (x=508..622, y=383.5..398.0: ice-blue Armor on top, ruby-red Life below).
        const float armor_frac =
            static_cast<float>(std::min(data.armor_percent, 100U)) / 100.0F;
        const float health_frac =
            static_cast<float>(std::min(data.health_percent, 100U)) / 100.0F;
        constexpr float kBarX = 508.0F;
        constexpr float kBarY = 383.5F;
        constexpr float kBarW = 114.0F;
        constexpr float kBarH = 14.5F;
        FillRoundedRectAa(s, kBarX, kBarY, kBarW, kBarH, 1.5F,
            Rgba8{6U, 12U, 22U, 228U}, Rgba8{166U, 184U, 202U, 242U}, 1.2F);
        // Subtle metallic bevel highlight on top inner lip.
        DrawLineAa(s, kBarX + 1.5F, kBarY + 0.8F, kBarX + kBarW - 1.5F, kBarY + 0.8F, 0.7F,
            Rgba8{216U, 230U, 244U, 155U});

        constexpr float kInnerX = kBarX + 2.0F;
        constexpr float kInnerW = kBarW - 4.0F;
        // Upper bar: Ice-Blue Armor.
        if (armor_frac > 0.005F)
        {
            const float aw = kInnerW * armor_frac;
            FillRoundedRectAa(s, kInnerX, kBarY + 1.6F, aw, 5.1F, 0.5F,
                Rgba8{54U, 154U, 238U, 255U});
            DrawLineAa(s, kInnerX + 0.5F, kBarY + 2.4F, kInnerX + aw - 0.5F, kBarY + 2.4F, 1.0F,
                Rgba8{138U, 212U, 255U, 175U});
        }
        // Flush metallic center divider between Armor and Life.
        DrawLineAa(s, kInnerX, kBarY + 7.25F, kInnerX + kInnerW, kBarY + 7.25F, 0.85F,
            Rgba8{112U, 132U, 154U, 210U});
        // Lower bar: Ruby-Red Life.
        if (health_frac > 0.005F)
        {
            const float hw = kInnerW * health_frac;
            FillRoundedRectAa(s, kInnerX, kBarY + 7.8F, hw, 5.1F, 0.5F,
                Rgba8{206U, 26U, 34U, 255U});
            DrawLineAa(s, kInnerX + 0.5F, kBarY + 8.6F, kInnerX + hw - 0.5F, kBarY + 8.6F, 1.0F,
                Rgba8{246U, 86U, 92U, 165U});
        }

        // Chunky glowing blue Flashlight icon below the stacked bars.
        enhanced_tactical_hud_detail::DrawFlashlightIcon(
            s, 556.0F, 405.0F, data.flashlight_on, false, true);
    }
    else
    {
        constexpr float kAcx = 576.0F;
        constexpr float kAcy = 380.0F;
        constexpr float kArcRadius = 54.0F;

        // Translucent circular/crescent backdrop strictly inside the arc silhouette.
        const Rgba8 arc_fill =
            data.high_contrast ? Rgba8{0U, 0U, 0U, 212U} : Rgba8{7U, 15U, 28U, 168U};
        DrawFilledCircleAa(s, kAcx, kAcy, kArcRadius - 1.0F, arc_fill);

        // Left-opening glowing C-arc shifting smoothly from electric blue -> danger crimson-orange.
        const Rgba8 arc_core = LerpColor(p.electric_blue, p.danger_red, danger);
        const Rgba8 arc_glow = WithAlpha(arc_core, static_cast<std::uint8_t>(135U + danger * 75.0F));
        const float arc_glow_r = 4.6F + danger * 3.0F;
        DrawGlowingArcAa(s, kAcx, kAcy, kArcRadius, -0.62F * kPi, 0.62F * kPi,
            2.8F, arc_core, arc_glow, arc_glow_r);
        DrawGlowingArcAa(s, kAcx, kAcy, kArcRadius - 5.0F, -0.56F * kPi, 0.56F * kPi, 1.0F,
            WithAlpha(arc_core, 120U), {0U, 0U, 0U, 0U}, 0.0F);

        // Anti-aliased weapon silhouette in upper crescent.
        const Rgba8 wpn_fill =
            data.high_contrast ? Rgba8{255U, 255U, 255U, 255U} : Rgba8{186U, 224U, 248U, 242U};
        const EnhancedHudWeaponSilhouette resolved_silhouette =
            enhanced_tactical_hud_detail::ResolveWeaponSilhouette(
                data.weapon_silhouette, data.weapon_slot);
        enhanced_tactical_hud_detail::DrawWeaponSilhouette(
            s, 545.0F, 340.0F, resolved_silhouette, wpn_fill, p.cyan_bright);

        // Crisp ammo numerals ("30/220").
        StackText ammo_text;
        ammo_text.AppendU32(data.ammo_in_mag);
        ammo_text.AppendChar('/');
        ammo_text.AppendU32(data.ammo_reserve);
        const Rgba8 ammo_col = data.ammo_in_mag == 0U
            ? p.danger_red
            : (data.ammo_in_mag <= 3U ? p.amber_warn : p.ink);
        const float ammo_w = MeasureIpcaTextWidth(ammo_text.View(), 12.5F, 0.12F);
        DrawIpcaTextRgba8(s, ammo_text.View(), std::max(536.0F, 616.0F - ammo_w), 364.0F, 12.5F,
            ammo_col, 0.12F, true, WithAlpha(p.electric_blue, 70U));

        // Stacked 45-degree beveled parallelogram gauges:
        // Upper Blue Armor Bar + Lower Crimson Health Bar.
        const float armor_frac =
            static_cast<float>(std::min(data.armor_percent, 100U)) / 100.0F;
        const float health_frac =
            static_cast<float>(std::min(data.health_percent, 100U)) / 100.0F;
        const Rgba8 track_col =
            data.high_contrast ? Rgba8{18U, 18U, 18U, 225U} : Rgba8{10U, 19U, 33U, 200U};
        const Rgba8 bar_border = WithAlpha(arc_core, 210U);
        DrawAngledParallelogramBarAa(s, 466.0F, 384.0F, 106.0F, 11.0F, 11.0F, armor_frac,
            p.armor_blue, track_col, bar_border);
        DrawAngledParallelogramBarAa(s, 456.0F, 399.0F, 116.0F, 11.0F, 11.0F, health_frac,
            p.health_crimson, track_col, bar_border);

        // Bottom glowing blue Flashlight outline icon.
        enhanced_tactical_hud_detail::DrawFlashlightIcon(
            s, 560.0F, 415.0F, data.flashlight_on, data.high_contrast, false);
    }

    // 3. Objective Callout ONLY when objective_banner_active == true.
    // Top of screen (y < 60) remains 100% CLEAR (alpha == 0) in Vanilla Disc ALWAYS
    // and in Custom IPCA during normal gameplay!
    if (data.objective_banner_active)
    {
        const bool has_stage = !data.objective_stage_label.empty();
        const bool has_bonus = data.bonus_total > 0U;

        StackText banner;
        if (has_stage)
        {
            banner.Append("STAGE ");
            if (data.objectives_total > 0U)
            {
                const std::uint32_t active_stage = data.objectives_completed < data.objectives_total
                    ? (data.objectives_completed + 1U)
                    : data.objectives_total;
                banner.AppendU32(active_stage);
                banner.AppendChar('/');
                banner.AppendU32(data.objectives_total);
                banner.Append(": ");
            }
            banner.Append(data.objective_stage_label);
        }
        else
        {
            banner.Append("OBJ ");
            banner.AppendU32(data.objectives_completed);
            banner.AppendChar('/');
            banner.AppendU32(data.objectives_total);
            if (!data.level_code.empty())
            {
                banner.Append("  //  ");
                banner.Append(data.level_code);
            }
        }
        if (data.has_objective_target)
        {
            banner.Append("  ");
            banner.AppendU32(data.objective_distance_meters);
            banner.AppendChar('M');
        }

        if (vanilla_mode)
        {
            // Authentic 2004 PS2 objective subtitle: plain centered white .FNT text with
            // crisp drop shadow at bottom-center (cx=320, y=398); top viewport y<60 stays 100% clear.
            if (has_bonus)
            {
                banner.Append("  [BONUS ");
                banner.AppendU32(data.bonus_completed);
                banner.AppendChar('/');
                banner.AppendU32(data.bonus_total);
                banner.AppendChar(']');
            }
            constexpr float kMaxObjW = 336.0F;
            constexpr float kObjH = 10.5F;
            const float raw_w =
                MeasureVanillaBitmapTextWidth(data.vanilla_font, banner.View(), kObjH, 1.0F);
            const float draw_w = std::min(raw_w, kMaxObjW);
            const float cx = static_cast<float>(width) * 0.5F;
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, banner.View(),
                cx - draw_w * 0.5F, 398.0F, kObjH, ps2_white, true, {0U, 0U, 0U, 0U}, kMaxObjW);
        }
        else
        {
            constexpr float kBx = 18.0F;
            constexpr float kBy = 14.0F;
            constexpr float kBh = 28.0F;
            const float kBw = has_bonus ? 386.0F : (has_stage ? 332.0F : 286.0F);

            FillRoundedRectAa(s, kBx, kBy, kBw, kBh, 3.0F,
                data.high_contrast ? Rgba8{0U, 0U, 0U, 236U} : Rgba8{8U, 18U, 34U, 204U},
                WithAlpha(p.electric_blue, 210U), 1.1F);
            DrawLineAa(s, kBx + 2.0F, kBy + 3.0F, kBx + 2.0F, kBy + kBh - 3.0F, 2.4F,
                p.cyan_bright, p.electric_glow, 2.2F);

            const float text_max_w = has_bonus ? (kBw - 108.0F) : (kBw - 20.0F);
            DrawIpcaTextRgba8(s, banner.View(), kBx + 12.0F, kBy + 8.5F, 10.0F, p.gold, 0.13F, true,
                WithAlpha(p.electric_blue, 70U), text_max_w);

            if (has_bonus)
            {
                const bool bonus_done = data.bonus_completed >= data.bonus_total;
                const Rgba8 bonus_col = bonus_done ? p.green_ok : p.cyan_bright;
                const Rgba8 bonus_bg = data.high_contrast
                    ? Rgba8{20U, 20U, 0U, 244U}
                    : (bonus_done ? Rgba8{16U, 54U, 42U, 224U} : Rgba8{14U, 34U, 58U, 220U});
                constexpr float kPillW = 82.0F;
                constexpr float kPillH = 18.0F;
                const float px = kBx + kBw - kPillW - 6.0F;
                const float py = kBy + 5.0F;
                FillRoundedRectAa(s, px, py, kPillW, kPillH, 2.5F, bonus_bg,
                    WithAlpha(bonus_col, 215U), 1.0F);
                StackText bonus_txt;
                bonus_txt.Append("BONUS ");
                bonus_txt.AppendU32(data.bonus_completed);
                bonus_txt.AppendChar('/');
                bonus_txt.AppendU32(data.bonus_total);
                const float bw = MeasureIpcaTextWidth(bonus_txt.View(), 7.8F, 0.10F);
                DrawIpcaTextRgba8(s, bonus_txt.View(), px + (kPillW - bw) * 0.5F, py + 5.0F, 7.8F,
                    bonus_done ? p.gold : bonus_col, 0.10F, false, {0U, 0U, 0U, 0U}, kPillW - 6.0F);
            }
        }
    }

    // 4. Context-Sensitive Reticle & Target-Lock Overlay:
    // ZERO center '+' clutter while walking idle!
    enhanced_tactical_hud_detail::DrawEnhancedHudReticle(s, width, height, data, p);
    enhanced_tactical_hud_detail::DrawEnhancedHudTargetLock(
        s, width, height, data, p, vanilla_mode);

    enhanced_tactical_hud_detail::DrawEnhancedHudHitMarker(s, width, height, data, p);
    enhanced_tactical_hud_detail::DrawEnhancedHudStanceAndReload(
        s, width, height, data, p, vanilla_mode);

    // 5. Projected 3D / Edge-Clamped IPCA Objective Waypoint Diamond + Distance Pill.
    // Custom IPCA / HC only; Vanilla Disc keeps the 3D viewport clean without floating pills.
    if (!vanilla_mode && data.has_projected_objective &&
        std::isfinite(data.projected_objective_x) &&
        std::isfinite(data.projected_objective_y))
    {
        const float ox = std::clamp(data.projected_objective_x, 36.0F, 604.0F);
        const float oy = std::clamp(data.projected_objective_y, 58.0F, 304.0F);
        const Rgba8 amber_core =
            data.high_contrast ? Rgba8{255U, 255U, 0U, 255U} : Rgba8{255U, 174U, 42U, 255U};
        const Rgba8 amber_glow = WithAlpha(amber_core, 150U);
        const Rgba8 halo_fill =
            data.high_contrast ? Rgba8{0U, 0U, 0U, 216U} : Rgba8{7U, 16U, 30U, 152U};

        const float edge_y = data.objective_edge_y && std::isfinite(*data.objective_edge_y)
            ? std::clamp(*data.objective_edge_y, 58.0F, 304.0F) : oy;
        // Preserve the projected bearing at the lower edge. Place the label
        // above the diamond there to clear the radar, cover badge and weapon arc.
        StackText dist_txt;
        dist_txt.AppendU32(data.objective_distance_meters);
        dist_txt.AppendChar('M');
        const float dw = MeasureIpcaTextWidth(dist_txt.View(), 7.5F, 0.11F);
        const float arrow_w = data.objective_elevation == ObjectiveElevation::Level ? 0.0F : 10.0F;
        const float pill_w = std::max(28.0F, dw + 10.0F + arrow_w);
        const float pill_h = 12.5F;
        const float pill_x = std::clamp(ox - pill_w * 0.5F, 8.0F,
            std::max(8.0F, static_cast<float>(width) - pill_w - 8.0F));
        const auto draw_marker = [&](float marker_y, std::uint8_t opacity) {
            if (opacity == 0U)
                return;
            const auto fade = [opacity](Rgba8 color) {
                return WithAlpha(color, static_cast<std::uint8_t>(
                    (static_cast<unsigned>(color[3]) * opacity + 127U) / 255U));
            };
            const auto cyan = fade(p.cyan_bright);
            const auto glow = fade(p.electric_glow);
            const auto amber = fade(amber_core);
            // Recessed translucent circular halo so the waypoint remains legible over bright sky.
            DrawFilledCircleAa(s, ox, marker_y, 9.5F, fade(halo_fill));

            // Glowing outer diamond frame.
            constexpr float kOuterR = 8.5F;
            DrawLineAa(s, ox, marker_y - kOuterR, ox + kOuterR, marker_y, 1.5F, cyan, glow, 2.0F);
            DrawLineAa(s, ox + kOuterR, marker_y, ox, marker_y + kOuterR, 1.5F, cyan, glow, 2.0F);
            DrawLineAa(s, ox, marker_y + kOuterR, ox - kOuterR, marker_y, 1.5F, cyan, glow, 2.0F);
            DrawLineAa(s, ox - kOuterR, marker_y, ox, marker_y - kOuterR, 1.5F, cyan, glow, 2.0F);

            // Inner glowing amber/gold objective diamond.
            constexpr float kInnerR = 4.4F;
            DrawFilledTriangleAa(s, ox, marker_y - kInnerR, ox - kInnerR, marker_y, ox + kInnerR, marker_y, amber);
            DrawFilledTriangleAa(s, ox, marker_y + kInnerR, ox - kInnerR, marker_y, ox + kInnerR, marker_y, amber);

            const float pill_y = marker_y >= 288.0F ? marker_y - 11.5F - pill_h : marker_y + 11.5F;
            FillRoundedRectAa(s, pill_x, pill_y, pill_w, pill_h, 2.5F,
                fade(data.high_contrast ? Rgba8{0U, 0U, 0U, 236U} : Rgba8{8U, 18U, 34U, 200U}),
                fade(WithAlpha(amber_core, 210U)), 1.0F);
            const float content_x = pill_x + (pill_w - dw - arrow_w) * 0.5F;
            if (arrow_w > 0.0F)
            {
                // The separate edge chevron still points toward the target.
                const float dir = data.objective_elevation == ObjectiveElevation::Above ? -1.0F : 1.0F;
                const float x = content_x + 3.0F;
                const float mid = pill_y + pill_h * 0.5F;
                const float tip = mid + dir * 3.6F;
                DrawLineAa(s, x, mid - dir * 3.2F, x, tip, 1.5F, cyan);
                DrawLineAa(s, x - 3.0F, mid, x, tip, 1.5F, cyan);
                DrawLineAa(s, x + 3.0F, mid, x, tip, 1.5F, cyan);
            }
            DrawIpcaTextRgba8(s, dist_txt.View(), content_x + arrow_w, pill_y + 2.5F,
                7.5F, fade(data.high_contrast ? p.ink : p.gold), 0.11F, false);
        };

        // Fade through the solid chevron. Never draw two copies of the
        // distance or move the label through the player's sight line.
        const auto blend = data.projected_objective_clamped ? data.objective_edge_blend : 0U;
        if (edge_y == oy)
            draw_marker(oy, 255U);
        else if (blend < 128U)
            draw_marker(oy, static_cast<std::uint8_t>(255U - 2U * blend));
        else
            draw_marker(edge_y, static_cast<std::uint8_t>(2U * blend - 255U));

        // Directional edge-clamp chevron when the objective projects outside the viewport.
        if (data.projected_objective_clamped)
        {
            float dx = ox - static_cast<float>(width) * 0.5F;
            float dy = edge_y - static_cast<float>(height) * 0.5F;
            const float len = std::hypot(dx, dy);
            if (len > 1.0e-3F)
            {
                dx /= len;
                dy /= len;
            }
            else
            {
                dx = 0.0F;
                dy = -1.0F;
            }
            const float px = -dy;
            const float py = dx;
            const float tip_x = ox + dx * 15.0F;
            const float tip_y = edge_y + dy * 15.0F;
            const float base_x = ox + dx * 10.2F;
            const float base_y = edge_y + dy * 10.2F;
            DrawFilledTriangleAa(s, tip_x, tip_y,
                base_x + px * 4.0F, base_y + py * 4.0F,
                base_x - px * 4.0F, base_y - py * 4.0F, amber_core);
            DrawLineAa(s, tip_x, tip_y, base_x + px * 4.0F, base_y + py * 4.0F, 1.0F,
                p.cyan_bright, amber_glow, 1.4F);
            DrawLineAa(s, tip_x, tip_y, base_x - px * 4.0F, base_y - py * 4.0F, 1.0F,
                p.cyan_bright, amber_glow, 1.4F);
        }
    }

    if (data.squad_mate_count > 0U)
    {
        enhanced_tactical_hud_detail::DrawEnhancedHudSquadStrip(s, data, vanilla_mode);
    }
}
} // namespace omega::app
