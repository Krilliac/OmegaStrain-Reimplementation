#pragma once

#include "ipca_ui_theme.h"
#include "level_audio_preview.h"
#include "pc_controls_view.h"
#include "vanilla_fnt_text_renderer.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace omega::app
{
// Caller-owned snapshot. Level borrows its text; keep that storage alive for the
// render call. Scalar fields and the view have ordinary value copy/move semantics.
// No synchronization is owned here: publish/read the snapshot on the UI thread.
struct LevelDetailsData
{
    std::string_view level{};
    bool visual{};
    std::uint32_t drawn{}, spatial{}, shared{}, triangles{}, textures{},
        requested_textures{}, mip_levels{}, omitted_mips{}, fallback_meshes{}, total_meshes{}, audio_examined{},
        audio_eligible{}, audio_bound{};
    std::uint32_t preview_count{}, preview_selected{};
    LevelAudioStatus preview_status{};
    bool gamepad{};
    bool audio_truncated{}, audio_read_failed{}, models_available{}, models_truncated{}, common_models{};
    std::uint32_t skm{}, ska{}, skas{}, skl{}, model_failures{}, archive_failures{}, archive_skipped{};
    bool manifest_objectives{};
    bool high_contrast{};
    bool vanilla_style = false;
    bool non_sandbox_mode = false;
    VanillaBitmapFontView vanilla_font{};
    LevelAudioAction hover_audio_action = LevelAudioAction::None;
};
using LevelDetailsViewData = LevelDetailsData;

namespace level_details_detail
{
inline void DrawRightAlignedU32(const ipca_ui::Rgba8Surface s, const std::uint32_t value,
    const float right_x, const float y, const float pixel_height, const ipca_ui::Rgba8 color,
    const bool drop_shadow = false) noexcept
{
    ipca_ui::StackText num;
    num.AppendU32(value);
    const float w = ipca_ui::MeasureIpcaTextWidth(num.View(), pixel_height, 0.12F);
    ipca_ui::DrawIpcaTextRgba8(s, num.View(), std::max(0.0F, right_x - w), y, pixel_height,
        color, 0.12F, drop_shadow);
}
} // namespace level_details_detail

// Exclusive UI-thread RGBA8 render; borrows writable pixels and const data only
// for this call. Glyph is accepted for signature parity without throwing. No heap
// allocations, retained state, or asset access. Short buffers are untouched; only
// the first 640x448 pixels are written with full opacity (alpha = 255).
template <class Glyph>
void RasterizeLevelDetails(const std::span<std::byte> pixels,
    const LevelDetailsData& data, Glyph glyph) noexcept
{
    (void)glyph;
    using namespace pc_controls_detail;
    using namespace ipca_ui;
    using level_details_detail::DrawRightAlignedU32;
    const Rgba8Surface s = MakeSurface(pixels,
        static_cast<std::uint32_t>(kWidth), static_cast<std::uint32_t>(kHeight));
    if (!s.valid())
        return;

    const bool hc = data.high_contrast;
    const bool van = data.vanilla_style && !hc;
    if (van)
    {
        vanilla_fnt_detail::DrawPs2PdaBackdropRgba8(
            s, 0, 0, static_cast<int>(kWidth), static_cast<int>(kHeight), 255U, false);
        vanilla_fnt_detail::DrawPs2MetallicRule(s, 10.0F, 630.0F, 9.5F);
        vanilla_fnt_detail::DrawPs2MetallicRule(s, 10.0F, 630.0F, 438.5F);
        vanilla_fnt_detail::DrawPs2MetallicVerticalRule(s, 10.5F, 10.0F, 438.0F);
        vanilla_fnt_detail::DrawPs2MetallicVerticalRule(s, 629.5F, 10.0F, 438.0F);
        vanilla_fnt_detail::DrawPs2MetallicRule(s, 14.0F, 626.0F, 67.5F);

        const Rgba8 ps2_white{238U, 246U, 255U, 255U};
        const Rgba8 ps2_ice{148U, 214U, 252U, 255U};
        const Rgba8 ps2_silver{186U, 212U, 232U, 244U};
        const Rgba8 ps2_muted{128U, 162U, 192U, 232U};
        const Rgba8 ps2_gold{248U, 214U, 96U, 255U};
        const Rgba8 ps2_green{92U, 218U, 148U, 255U};
        const Rgba8 ps2_glow{54U, 152U, 238U, 108U};
        const Rgba8 ps2_card_bg{6U, 15U, 28U, 224U};
        const Rgba8 ps2_card_bd{102U, 154U, 196U, 210U};
        const Rgba8 ps2_hairline{122U, 160U, 194U, 100U};

        const auto measure_v = [&](const std::string_view sv, const float h) noexcept {
            return MeasureVanillaBitmapTextWidth(data.vanilla_font, sv, h, 1.0F);
        };
        const auto draw_v_u32 = [&](const std::uint32_t value, const float right_x,
                                    const float y, const float h, const Rgba8 col) noexcept {
            StackText num;
            num.AppendU32(value);
            const float nw = std::min(120.0F, measure_v(num.View(), h));
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, num.View(),
                std::max(0.0F, right_x - nw), y, h, col, true, {0U, 0U, 0U, 0U}, 120.0F);
        };

        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "IPCA DIAGNOSTICS // MOUNTED SCENE",
            28.0F, 18.0F, 8.2F, ps2_ice, true, {0U, 0U, 0U, 0U}, 290.0F);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "LEVEL DETAILS",
            28.0F, 34.5F, 14.5F, ps2_white, true, ps2_glow, 290.0F);

        FillRoundedRectAa(s, 332.0F, 16.0F, 284.0F, 44.0F, 2.5F, ps2_card_bg, ps2_card_bd, 1.0F);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "ACTIVE SECTOR",
            344.0F, 21.0F, 7.6F, ps2_muted, true, {0U, 0U, 0U, 0U}, 260.0F);
        const std::string_view level =
            data.level.empty() ? std::string_view{"UNKNOWN"} : data.level;
        StackText level_buf;
        if (level.size() > 22U)
        {
            level_buf.Append(level.substr(0U, 19U));
            level_buf.Append("...");
        }
        else
        {
            level_buf.Append(level);
        }
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, level_buf.View(),
            344.0F, 35.0F, 12.0F, ps2_gold, true, ps2_glow, 260.0F);

        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "MOUNTED DATA // INSPECTION ONLY",
            24.0F, 74.0F, 8.0F, ps2_muted, true, {0U, 0U, 0U, 0U}, 300.0F);
        const std::string_view sub_cue =
            data.non_sandbox_mode ? "F1 / ESC: RETURN" : "[ ] BROWSE LEVELS";
        const float cue_w = std::min(240.0F, measure_v(sub_cue, 8.0F));
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, sub_cue,
            616.0F - cue_w, 74.0F, 8.0F, ps2_ice, true, {0U, 0U, 0U, 0U}, 240.0F);

        const auto draw_vcard = [&](const float x, const float y, const float h) noexcept {
            FillRoundedRectAa(s, x, y, 284.0F, h, 2.5F, ps2_card_bg, ps2_card_bd, 1.0F);
            FillRectBlend(s, static_cast<int>(x), static_cast<int>(y + 5.0F), 3, 18, ps2_ice);
        };
        const auto draw_vrow = [&](const float x, const float y, const std::string_view lbl,
                                   const std::uint32_t count, const Rgba8 val_col) noexcept {
            DrawLineAa(s, x + 10.0F, y + 20.5F, x + 274.0F, y + 20.5F, 0.75F, ps2_hairline);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, lbl, x + 12.0F, y + 5.0F, 8.2F,
                ps2_muted, true, {0U, 0U, 0U, 0U}, 150.0F);
            draw_v_u32(count, x + 272.0F, y + 2.5F, 11.2F, val_col);
        };

        draw_vcard(24.0F, 90.0F, 144.0F);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font,
            data.visual ? "VISUAL PUBLISHED" : "GEOMETRY PUBLISHED",
            36.0F, 99.0F, 8.8F, ps2_ice, true, {0U, 0U, 0U, 0U}, 260.0F);
        draw_vrow(24.0F, 121.0F, "DRAWN CELLS", data.drawn, ps2_white);
        draw_vrow(24.0F, 147.0F, "SPATIAL CELLS", data.spatial, ps2_white);
        draw_vrow(24.0F, 173.0F, "SHARED CELLS", data.shared, ps2_white);
        draw_vrow(24.0F, 199.0F, "COLLISION TRIS", data.triangles, ps2_ice);

        draw_vcard(332.0F, 90.0F, 144.0F);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "TEXTURES & MESHES",
            344.0F, 99.0F, 8.8F, ps2_green, true, {0U, 0U, 0U, 0U}, 180.0F);
        if (data.visual)
        {
            StackText mips;
            mips.Append("MIPS ");
            mips.AppendU32(data.mip_levels);
            const Rgba8 mip_col = data.omitted_mips != 0U ? ps2_gold : ps2_green;
            const float mw = std::min(96.0F, measure_v(mips.View(), 7.8F));
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, mips.View(),
                604.0F - mw, 99.5F, 7.8F, mip_col, true, {0U, 0U, 0U, 0U}, 96.0F);
        }
        draw_vrow(332.0F, 121.0F, "RESIDENT TEX", data.textures, ps2_green);
        draw_vrow(332.0F, 147.0F, "REQUESTED TEX", data.requested_textures, ps2_white);
        draw_vrow(332.0F, 173.0F, "FALLBACK MESH", data.fallback_meshes,
            data.fallback_meshes != 0U ? ps2_gold : ps2_white);
        draw_vrow(332.0F, 199.0F, "TOTAL MESHES", data.total_meshes, ps2_white);

        draw_vcard(24.0F, 244.0F, 130.0F);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "SHORT AUDIO",
            36.0F, 253.0F, 8.8F, ps2_gold, true, {0U, 0U, 0U, 0U}, 110.0F);
        const auto draw_vaudio = [&](const float x, const std::string_view lbl,
                                     const std::uint32_t count) noexcept {
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, lbl, x, 272.0F, 7.4F,
                ps2_muted, true, {0U, 0U, 0U, 0U}, 72.0F);
            draw_v_u32(count, x + 68.0F, 284.0F, count < 10000U ? 10.8F : 8.8F, ps2_white);
        };
        draw_vaudio(36.0F, "EXAMINED", data.audio_examined);
        draw_vaudio(128.0F, "ELIGIBLE", data.audio_eligible);
        draw_vaudio(220.0F, "BOUND", data.audio_bound);

        const bool previewable = data.preview_selected < data.preview_count &&
            data.preview_count <= LevelAudioPreview::kCapacity;
        if (previewable)
        {
            StackText clip_lbl;
            clip_lbl.Append("CLIP ");
            clip_lbl.AppendU32(data.preview_selected + 1U);
            clip_lbl.AppendChar('/');
            clip_lbl.AppendU32(data.preview_count);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, clip_lbl.View(),
                124.0F, 254.0F, 7.8F, ps2_ice, true, {0U, 0U, 0U, 0U}, 96.0F);

            const bool silent = data.preview_status == LevelAudioStatus::Unavailable;
            std::string_view status = "READY";
            switch (data.preview_status)
            {
            case LevelAudioStatus::Ready: break;
            case LevelAudioStatus::Queued: status = "SENT"; break;
            case LevelAudioStatus::Busy: status = "BUSY"; break;
            case LevelAudioStatus::Unavailable: status = "NO OUTPUT"; break;
            case LevelAudioStatus::TooLong: status = "TOO LONG"; break;
            case LevelAudioStatus::BadClip: status = "BAD CLIP"; break;
            case LevelAudioStatus::NoRoom: status = "NO ROOM"; break;
            }
            const bool ok = data.preview_status == LevelAudioStatus::Ready ||
                data.preview_status == LevelAudioStatus::Queued;
            const float sw = std::min(90.0F, measure_v(status, 7.8F));
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, status,
                298.0F - sw, 254.0F, 7.8F, ok ? ps2_green : ps2_gold, true,
                {0U, 0U, 0U, 0U}, 90.0F);

            // Preserve exact kLevelAudioButtons bounds for LevelAudioHit 1:1.
            for (const auto& button : kLevelAudioButtons)
            {
                const bool play = button.action == LevelAudioAction::Play;
                const bool enabled = play ? !silent : data.preview_count > 1U;
                const bool hovered = enabled && data.hover_audio_action == button.action;
                FillRoundedRectAa(s, static_cast<float>(button.x),
                    static_cast<float>(kAudioButtonTop), static_cast<float>(button.width),
                    static_cast<float>(kAudioButtonHeight), 2.0F,
                    hovered ? (play ? Rgba8{28U, 78U, 126U, 248U} : Rgba8{18U, 52U, 86U, 240U})
                            : (play && enabled ? Rgba8{18U, 52U, 86U, 238U}
                                               : Rgba8{7U, 20U, 34U, 224U}),
                    hovered ? (play ? ps2_gold : ps2_ice)
                            : (enabled ? (play ? ps2_ice : ps2_card_bd)
                                       : Rgba8{66U, 88U, 110U, 180U}),
                    hovered ? 1.6F : (play && enabled ? 1.4F : 1.0F));
                const float bh = play ? 9.6F : 8.4F;
                const float max_bw = static_cast<float>(button.width) - 8.0F;
                const float lw = std::min(max_bw, measure_v(button.label, bh));
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, button.label,
                    static_cast<float>(button.x) + (static_cast<float>(button.width) - lw) * 0.5F,
                    static_cast<float>(kAudioButtonTop) + (static_cast<float>(kAudioButtonHeight) - bh) * 0.5F,
                    bh, hovered ? (play ? ps2_gold : ps2_ice)
                                : (enabled ? (play ? ps2_gold : ps2_white) : ps2_muted),
                    true, {0U, 0U, 0U, 0U}, max_bw);
            }
        }
        else
        {
            FillRoundedRectAa(s, 36.0F, static_cast<float>(kAudioButtonTop), 260.0F,
                static_cast<float>(kAudioButtonHeight), 2.0F, Rgba8{7U, 20U, 34U, 210U},
                ps2_hairline, 1.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "NO PREVIEW CLIPS MOUNTED",
                64.0F, 319.0F, 8.4F, ps2_muted, true, {0U, 0U, 0U, 0U}, 220.0F);
        }

        DrawVanillaBitmapTextRgba8(s, data.vanilla_font,
            data.audio_truncated || data.audio_read_failed ? "SCAN LIMITED" : "SCAN COMPLETE",
            36.0F, 354.5F, 7.8F,
            data.audio_truncated || data.audio_read_failed ? ps2_gold : ps2_muted, true,
            {0U, 0U, 0U, 0U}, 150.0F);
        {
            const std::string_view read_txt = data.audio_read_failed ? "READ FAILED" : "READ OK";
            const float rw = std::min(100.0F, measure_v(read_txt, 7.8F));
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, read_txt,
                296.0F - rw, 354.5F, 7.8F,
                data.audio_read_failed ? ps2_gold : ps2_green, true, {0U, 0U, 0U, 0U}, 100.0F);
        }

        draw_vcard(332.0F, 244.0F, 130.0F);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font,
            data.common_models ? "SHARED MODEL DESCRIPTORS" : "LEVEL MODEL DESCRIPTORS",
            344.0F, 253.0F, 8.4F, ps2_ice, true, {0U, 0U, 0U, 0U}, 260.0F);
        if (data.models_available)
        {
            const auto draw_vpair = [&](const std::string_view lbl, const std::uint32_t count,
                                        const float x, const float y) noexcept {
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, lbl, x, y + 2.0F, 8.2F,
                    ps2_muted, true, {0U, 0U, 0U, 0U}, 56.0F);
                draw_v_u32(count, x + 122.0F, y, count <= 99999U ? 10.6F : 8.4F, ps2_white);
            };
            draw_vpair("SKM", data.skm, 344.0F, 273.0F);
            draw_vpair("SKA", data.ska, 482.0F, 273.0F);
            draw_vpair("SKAS", data.skas, 344.0F, 294.0F);
            draw_vpair("SKL", data.skl, 482.0F, 294.0F);
            DrawLineAa(s, 344.0F, 313.0F, 604.0F, 313.0F, 0.8F, ps2_hairline);
            const auto draw_vdiag = [&](const std::string_view lbl, const std::uint32_t count,
                                        const float y) noexcept {
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, lbl, 344.0F, y, 7.8F,
                    ps2_muted, true, {0U, 0U, 0U, 0U}, 160.0F);
                draw_v_u32(count, 604.0F, y, 8.2F, count != 0U ? ps2_gold : ps2_white);
            };
            draw_vdiag("MODEL ERRORS", data.model_failures, 318.0F);
            draw_vdiag("ARCHIVE ERRORS", data.archive_failures, 330.5F);
            draw_vdiag("ARCHIVES SKIPPED", data.archive_skipped, 343.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font,
                data.models_truncated ? "SCAN LIMITED" : "NO LIMIT HIT",
                344.0F, 356.0F, 7.8F, data.models_truncated ? ps2_gold : ps2_muted, true,
                {0U, 0U, 0U, 0U}, 160.0F);
        }
        else
        {
            FillRoundedRectAa(s, 344.0F, 296.0F, 260.0F, 36.0F, 2.0F, Rgba8{7U, 20U, 34U, 210U},
                ps2_gold, 1.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "INDEX UNAVAILABLE",
                392.0F, 309.0F, 9.6F, ps2_gold, true, {0U, 0U, 0U, 0U}, 200.0F);
        }

        FillRoundedRectAa(s, 24.0F, 382.0F, 592.0F, 24.0F, 2.0F, ps2_card_bg, ps2_card_bd, 1.0F);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font,
            data.manifest_objectives ? "MANIFEST OBJ" : "TEST OBJ",
            36.0F, 389.5F, 8.8F, data.manifest_objectives ? ps2_green : ps2_gold, true,
            {0U, 0U, 0U, 0U}, 136.0F);
        const std::string_view hint = !previewable
            ? "OBJECTIVE SOURCE // ASSET COUNTS ONLY"
            : (data.gamepad ? "LEFT/RIGHT SELECT  //  F5 OR WEST PLAY"
                            : "LEFT/RIGHT SELECT  //  F5 PLAY");
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, hint,
            190.0F, 389.5F, 8.4F, ps2_silver, true, {0U, 0U, 0U, 0U}, 416.0F);

        vanilla_fnt_detail::DrawPs2MetallicRule(s, 22.0F, 618.0F, 412.0F);
        const std::string_view footer = data.non_sandbox_mode
            ? (data.common_models
                   ? "[F1/ESC] RETURN   [F3] LOCAL   [L/R/F5] AUDIO PREVIEW"
                   : "[F1/ESC] RETURN   [F3] SHARED   [L/R/F5] AUDIO PREVIEW")
            : (data.common_models
                   ? "[F1] BACK   [F3] LOCAL   [F8/F9] LEVEL   [F11] CLEAN"
                   : "[F1] BACK   [F3] SHARED   [F8/F9] LEVEL   [F11] CLEAN");
        const float fw_txt = std::min(584.0F, measure_v(footer, 8.2F));
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, footer,
            320.0F - fw_txt * 0.5F, 419.5F, 8.2F, ps2_ice, true, {0U, 0U, 0U, 0U}, 584.0F);
        return;
    }

    const IpcaPalette p = IpcaPalette::Make(hc);
    const Rgba8 violet = hc ? p.gold : Rgba8{186U, 168U, 248U, 255U};

    // Opaque deep-navy IPCA backdrop (pixel (0,0) stays pure {0,0,0,255} in high contrast).
    ClearSurface(s, p.backdrop_opaque);
    DrawIpcaScanlines(s, 0, 74, static_cast<int>(kWidth), static_cast<int>(kHeight) - 74, hc, 4, 14U);

    // Outer tactical glass frame with corner brackets (inset cleanly from (0,0)).
    FillRoundedRectAa(s, 10.0F, 8.0F, 620.0F, 432.0F, 5.0F,
        hc ? Rgba8{0U, 0U, 0U, 255U} : Rgba8{10U, 20U, 36U, 210U},
        WithAlpha(p.electric_blue, hc ? 255U : 190U), 1.2F);
    DrawIpcaCornerBrackets(s, 10.0F, 8.0F, 620.0F, 432.0F, 12.0F,
        p.cyan_bright, p.electric_glow, 1.5F, 1.8F);

    // Glowing IPCA header band (y = 10..68).
    {
        for (int py = 10; py < 68; ++py)
        {
            const float v = static_cast<float>(py - 10) / 58.0F;
            const Rgba8 row_col = hc
                ? Rgba8{0U, 0U, 0U, 255U}
                : LerpColor(Rgba8{16U, 42U, 74U, 240U}, Rgba8{9U, 20U, 36U, 232U}, v);
            FillRectBlend(s, 12, py, 616, 1, row_col);
        }
        DrawLineAa(s, 12.0F, 11.5F, 628.0F, 11.5F, 1.4F, p.electric_blue, p.electric_glow, 2.0F);
        DrawLineAa(s, 12.0F, 67.5F, 628.0F, 67.5F, 1.5F, p.electric_blue, p.electric_glow, 2.2F);
        DrawLineAa(s, 25.0F, 19.0F, 25.0F, 59.0F, 3.0F, p.cyan_bright, p.electric_glow, 2.2F);

        DrawIpcaTextRgba8(s, "OPENOMEGA // MOUNTED SCENE", 36.0F, 18.0F, 8.5F, p.cyan_bright,
            0.14F, false, {0U, 0U, 0U, 0U}, 280.0F);
        DrawIpcaTextRgba8(s, "LEVEL DETAILS", 36.0F, 33.5F, 17.0F, p.ink, 0.16F, true,
            WithAlpha(p.electric_blue, 95U), 280.0F);

        // Right-side level identifier badge card.
        FillRoundedRectAa(s, 332.0F, 16.0F, 284.0F, 44.0F, 3.5F, p.card_bg,
            WithAlpha(p.electric_blue, 210U), 1.1F);
        FillRectBlend(s, 332, 20, 3, 36, p.cyan_bright);
        DrawIpcaTextRgba8(s, "ACTIVE SECTOR", 344.0F, 21.5F, 7.5F, p.muted, 0.14F, false);
        const std::string_view level =
            data.level.empty() ? std::string_view{"UNKNOWN"} : data.level;
        StackText level_buf;
        if (level.size() > 22U)
        {
            level_buf.Append(level.substr(0U, 19U));
            level_buf.Append("...");
        }
        else
        {
            level_buf.Append(level);
        }
        DrawIpcaTextRgba8(s, level_buf.View(), 344.0F, 34.5F, 13.5F, p.gold, 0.14F, true,
            WithAlpha(p.electric_blue, 70U), 260.0F);
    }

    // Sub-header inspection notice + browse cue.
    DrawIpcaTextRgba8(s, "MOUNTED DATA // INSPECTION ONLY", 24.0F, 74.5F, 8.0F, p.muted,
        0.14F, false);
    {
        const std::string_view sub_cue =
            data.non_sandbox_mode ? "F1 / ESC: RETURN" : "[ ] BROWSE LEVELS";
        const float bw = MeasureIpcaTextWidth(sub_cue, 8.0F, 0.13F);
        DrawIpcaTextRgba8(s, sub_cue, 616.0F - bw, 74.5F, 8.0F, p.cyan_bright,
            0.13F, false);
    }

    const auto draw_card = [&](const float x, const float y, const float h,
                               const Rgba8 accent) noexcept {
        FillRoundedRectAa(s, x, y, 284.0F, h, 4.0F, p.card_bg, WithAlpha(p.border, 195U), 1.0F);
        DrawLineAa(s, x + 4.0F, y + 1.0F, x + 280.0F, y + 1.0F, 1.2F, WithAlpha(accent, 215U));
        FillRectBlend(s, static_cast<int>(x), static_cast<int>(y + 5.0F), 3, 20, accent);
    };
    const auto draw_stat_row = [&](const float x, const float y, const std::string_view label,
                                   const std::uint32_t count, const Rgba8 value_col) noexcept {
        DrawLineAa(s, x + 10.0F, y + 20.5F, x + 274.0F, y + 20.5F, 0.8F,
            WithAlpha(p.border, hc ? 110U : 65U));
        DrawIpcaTextRgba8(s, label, x + 12.0F, y + 5.0F, 8.5F, p.muted, 0.13F, false,
            {0U, 0U, 0U, 0U}, 150.0F);
        DrawRightAlignedU32(s, count, x + 272.0F, y + 1.5F, 13.0F, value_col, true);
    };

    // Top-left card: Geometry / Scene metrics.
    draw_card(24.0F, 90.0F, 144.0F, p.cyan_bright);
    DrawIpcaTextRgba8(s, data.visual ? "VISUAL PUBLISHED" : "GEOMETRY PUBLISHED",
        36.0F, 100.0F, 9.0F, p.cyan_bright, 0.14F, false);
    draw_stat_row(24.0F, 121.0F, "DRAWN CELLS", data.drawn, p.ink);
    draw_stat_row(24.0F, 147.0F, "SPATIAL CELLS", data.spatial, p.ink);
    draw_stat_row(24.0F, 173.0F, "SHARED CELLS", data.shared, p.ink);
    draw_stat_row(24.0F, 199.0F, "COLLISION TRIS", data.triangles, p.cyan_bright);

    // Top-right card: Textures & Meshes.
    draw_card(332.0F, 90.0F, 144.0F, p.green_ok);
    DrawIpcaTextRgba8(s, "TEXTURES & MESHES", 344.0F, 100.0F, 9.0F, p.green_ok, 0.14F, false);
    if (data.visual)
    {
        StackText mips;
        mips.Append("MIPS ");
        mips.AppendU32(data.mip_levels);
        const Rgba8 mip_col = data.omitted_mips != 0U ? p.amber_warn : p.green_ok;
        const float mw = MeasureIpcaTextWidth(mips.View(), 8.0F, 0.12F);
        FillRoundedRectAa(s, 606.0F - mw - 10.0F, 97.0F, mw + 10.0F, 14.0F, 2.5F,
            p.row_bg, WithAlpha(mip_col, 195U), 0.9F);
        DrawIpcaTextRgba8(s, mips.View(), 606.0F - mw - 5.0F, 100.0F, 8.0F, mip_col, 0.12F, false);
    }
    draw_stat_row(332.0F, 121.0F, "RESIDENT TEX", data.textures, p.green_ok);
    draw_stat_row(332.0F, 147.0F, "REQUESTED TEX", data.requested_textures, p.ink);
    draw_stat_row(332.0F, 173.0F, "FALLBACK MESH", data.fallback_meshes,
        data.fallback_meshes != 0U ? p.amber_warn : p.ink);
    draw_stat_row(332.0F, 199.0F, "TOTAL MESHES", data.total_meshes, p.ink);

    // Bottom-left card: Short Audio & Preview Controls (preserves kLevelAudioButtons hitboxes).
    draw_card(24.0F, 244.0F, 130.0F, p.amber_warn);
    DrawIpcaTextRgba8(s, "SHORT AUDIO", 36.0F, 254.0F, 9.0F, p.amber_warn, 0.14F, false);

    const auto draw_audio_metric = [&](const float x, const std::string_view label,
                                       const std::uint32_t count) noexcept {
        DrawIpcaTextRgba8(s, label, x, 272.0F, 7.5F, p.muted, 0.12F, false);
        DrawRightAlignedU32(s, count, x + 68.0F, 284.0F, count < 10000U ? 12.5F : 9.5F, p.ink, true);
    };
    draw_audio_metric(36.0F, "EXAMINED", data.audio_examined);
    draw_audio_metric(128.0F, "ELIGIBLE", data.audio_eligible);
    draw_audio_metric(220.0F, "BOUND", data.audio_bound);

    const bool previewable = data.preview_selected < data.preview_count &&
        data.preview_count <= LevelAudioPreview::kCapacity;
    if (previewable)
    {
        StackText clip_lbl;
        clip_lbl.Append("CLIP ");
        clip_lbl.AppendU32(data.preview_selected + 1U);
        clip_lbl.AppendChar('/');
        clip_lbl.AppendU32(data.preview_count);
        DrawIpcaTextRgba8(s, clip_lbl.View(), 140.0F, 254.5F, 8.0F, p.cyan_bright, 0.11F, false);

        const bool silent = data.preview_status == LevelAudioStatus::Unavailable;
        std::string_view status = "READY";
        switch (data.preview_status)
        {
        case LevelAudioStatus::Ready: break;
        case LevelAudioStatus::Queued: status = "SENT"; break;
        case LevelAudioStatus::Busy: status = "BUSY"; break;
        case LevelAudioStatus::Unavailable: status = "NO OUTPUT"; break;
        case LevelAudioStatus::TooLong: status = "TOO LONG"; break;
        case LevelAudioStatus::BadClip: status = "BAD CLIP"; break;
        case LevelAudioStatus::NoRoom: status = "NO ROOM"; break;
        }
        const bool ok = data.preview_status == LevelAudioStatus::Ready ||
            data.preview_status == LevelAudioStatus::Queued;
        const float sw = MeasureIpcaTextWidth(status, 8.0F, 0.11F);
        DrawIpcaTextRgba8(s, status, 298.0F - sw, 254.5F, 8.0F, ok ? p.green_ok : p.amber_warn,
            0.11F, false);

        // Interactive audio preview buttons rendered at exact kLevelAudioButtons bounds.
        for (const auto& button : kLevelAudioButtons)
        {
            const bool play = button.action == LevelAudioAction::Play;
            const bool enabled = play ? !silent : data.preview_count > 1U;
            const bool hovered = enabled && data.hover_audio_action == button.action;
            const Rgba8 btn_fill = hovered
                ? (play ? (hc ? Rgba8{255U, 255U, 96U, 255U} : Rgba8{36U, 114U, 168U, 255U})
                        : p.row_hover)
                : (play && enabled
                          ? (hc ? p.gold : Rgba8{24U, 88U, 134U, 255U})
                          : (hc ? Rgba8{18U, 18U, 18U, 255U} : Rgba8{16U, 34U, 54U, 240U}));
            const Rgba8 btn_border = hovered
                ? (hc ? p.ink : (play ? p.gold : p.cyan_bright))
                : (enabled ? (play ? p.cyan_bright : p.electric_blue)
                           : WithAlpha(p.dimmed, 160U));
            FillRoundedRectAa(s, static_cast<float>(button.x),
                static_cast<float>(kAudioButtonTop), static_cast<float>(button.width),
                static_cast<float>(kAudioButtonHeight), 3.0F, btn_fill, btn_border,
                hovered ? 1.7F : (play && enabled ? 1.5F : 1.0F));
            const float bh = play ? 11.0F : 8.5F;
            const float lw = MeasureIpcaTextWidth(button.label, bh, 0.13F);
            const float lx = static_cast<float>(button.x) +
                (static_cast<float>(button.width) - lw) * 0.5F;
            const float ly = static_cast<float>(kAudioButtonTop) +
                (static_cast<float>(kAudioButtonHeight) - bh) * 0.5F;
            const Rgba8 text_col = hovered
                ? (play ? (hc ? p.dark_ink : p.gold) : (hc ? p.gold : p.cyan_bright))
                : (enabled ? (play ? (hc ? p.dark_ink : p.gold) : p.ink) : p.dimmed);
            DrawIpcaTextRgba8(s, button.label, lx, ly, bh, text_col, 0.13F, false);
        }
    }
    else
    {
        FillRoundedRectAa(s, 36.0F, static_cast<float>(kAudioButtonTop), 260.0F,
            static_cast<float>(kAudioButtonHeight), 3.0F, p.row_bg,
            WithAlpha(p.border, 140U), 1.0F);
        DrawIpcaTextRgba8(s, "NO PREVIEW CLIPS MOUNTED", 68.0F, 319.0F, 9.0F, p.muted, 0.13F, false);
    }

    DrawIpcaTextRgba8(s,
        data.audio_truncated || data.audio_read_failed ? "SCAN LIMITED" : "SCAN COMPLETE",
        36.0F, 355.0F, 8.0F,
        data.audio_truncated || data.audio_read_failed ? p.amber_warn : p.muted, 0.12F, false);
    {
        const std::string_view read_txt = data.audio_read_failed ? "READ FAILED" : "READ OK";
        const float rw = MeasureIpcaTextWidth(read_txt, 8.0F, 0.12F);
        DrawIpcaTextRgba8(s, read_txt, 296.0F - rw, 355.0F, 8.0F,
            data.audio_read_failed ? p.amber_warn : p.green_ok, 0.12F, false);
    }

    // Bottom-right card: Model Descriptors.
    draw_card(332.0F, 244.0F, 130.0F, violet);
    DrawIpcaTextRgba8(s,
        data.common_models ? "SHARED MODEL DESCRIPTORS" : "LEVEL MODEL DESCRIPTORS",
        344.0F, 254.0F, 8.5F, violet, 0.13F, false, {0U, 0U, 0U, 0U}, 264.0F);
    if (data.models_available)
    {
        const auto draw_pair = [&](const std::string_view label, const std::uint32_t count,
                                   const float x, const float y) noexcept {
            DrawIpcaTextRgba8(s, label, x, y + 2.5F, 8.5F, p.muted, 0.13F, false);
            DrawRightAlignedU32(s, count, x + 122.0F, y, count <= 99999U ? 12.0F : 9.0F, p.ink, true);
        };
        draw_pair("SKM", data.skm, 344.0F, 273.0F);
        draw_pair("SKA", data.ska, 482.0F, 273.0F);
        draw_pair("SKAS", data.skas, 344.0F, 294.0F);
        draw_pair("SKL", data.skl, 482.0F, 294.0F);

        DrawLineAa(s, 344.0F, 313.0F, 604.0F, 313.0F, 0.8F, WithAlpha(p.border, 120U));
        const auto draw_diag = [&](const std::string_view label, const std::uint32_t count,
                                   const float y) noexcept {
            DrawIpcaTextRgba8(s, label, 344.0F, y, 8.0F, p.muted, 0.12F, false);
            DrawRightAlignedU32(s, count, 604.0F, y, 8.5F, count != 0U ? p.amber_warn : p.ink, false);
        };
        draw_diag("MODEL ERRORS", data.model_failures, 318.0F);
        draw_diag("ARCHIVE ERRORS", data.archive_failures, 330.5F);
        draw_diag("ARCHIVES SKIPPED", data.archive_skipped, 343.0F);
        DrawIpcaTextRgba8(s, data.models_truncated ? "SCAN LIMITED" : "NO LIMIT HIT",
            344.0F, 356.5F, 8.0F, data.models_truncated ? p.amber_warn : p.muted, 0.12F, false);
    }
    else
    {
        FillRoundedRectAa(s, 344.0F, 296.0F, 260.0F, 36.0F, 3.0F, p.row_bg,
            WithAlpha(p.amber_warn, 195U), 1.0F);
        DrawIpcaTextRgba8(s, "INDEX UNAVAILABLE", 392.0F, 309.0F, 11.0F, p.amber_warn, 0.14F, false);
    }

    // Angled status strip (y = 382..408).
    {
        FillRoundedRectAa(s, 24.0F, 382.0F, 592.0F, 26.0F, 3.5F, p.row_bg,
            WithAlpha(p.electric_blue, 185U), 1.0F);
        const Rgba8 obj_col = data.manifest_objectives ? p.green_ok : p.amber_warn;
        const Rgba8 strip_fill = hc
            ? Rgba8{28U, 28U, 0U, 255U}
            : (data.manifest_objectives ? Rgba8{18U, 58U, 48U, 255U} : Rgba8{64U, 46U, 18U, 255U});
        DrawAngledParallelogramBarAa(s, 28.0F, 385.0F, 146.0F, 20.0F, 8.0F, 1.0F,
            strip_fill, strip_fill, obj_col);
        DrawIpcaTextRgba8(s, data.manifest_objectives ? "MANIFEST OBJ" : "TEST OBJ",
            42.0F, 390.5F, 9.5F, obj_col, 0.14F, false);

        const std::string_view hint = !previewable
            ? "OBJECTIVE SOURCE // ASSET COUNTS ONLY"
            : (data.gamepad ? "LEFT/RIGHT SELECT  //  F5 OR WEST PLAY"
                            : "LEFT/RIGHT SELECT  //  F5 PLAY");
        DrawIpcaTextRgba8(s, hint, 198.0F, 391.0F, 8.5F, p.ink, 0.12F, false,
            {0U, 0U, 0U, 0U}, 406.0F);
    }

    // Footer key-badge pills (y = 416..435).
    {
        float kx = 24.0F;
        if (data.non_sandbox_mode)
        {
            kx = DrawIpcaKeyLegendPill(s, kx, 417.0F, "F1/ESC", "RETURN", hc);
            kx = DrawIpcaKeyLegendPill(s, kx, 417.0F, "F3", data.common_models ? "LOCAL" : "SHARED", hc);
            (void)DrawIpcaKeyLegendPill(s, kx, 417.0F, "L/R/F5", "AUDIO PREVIEW", hc);
        }
        else
        {
            kx = DrawIpcaKeyLegendPill(s, kx, 417.0F, "F1", "BACK", hc);
            kx = DrawIpcaKeyLegendPill(s, kx, 417.0F, "F3", data.common_models ? "LOCAL" : "SHARED", hc);
            kx = DrawIpcaKeyLegendPill(s, kx, 417.0F, "F8/F9", "LEVEL", hc);
            (void)DrawIpcaKeyLegendPill(s, kx, 417.0F, "F11", "CLEAN", hc);
        }
    }
}
} // namespace omega::app
