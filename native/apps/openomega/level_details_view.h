#pragma once

#include "ipca_ui_theme.h"
#include "level_audio_preview.h"
#include "pc_controls_view.h"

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
};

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
        const float bw = MeasureIpcaTextWidth("[ ] BROWSE LEVELS", 8.0F, 0.13F);
        DrawIpcaTextRgba8(s, "[ ] BROWSE LEVELS", 616.0F - bw, 74.5F, 8.0F, p.cyan_bright,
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
        DrawIpcaTextRgba8(s, clip_lbl.View(), 124.0F, 254.5F, 8.0F, p.cyan_bright, 0.11F, false);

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
            const Rgba8 btn_fill = play && enabled
                ? (hc ? p.gold : Rgba8{24U, 88U, 134U, 255U})
                : (hc ? Rgba8{18U, 18U, 18U, 255U} : Rgba8{16U, 34U, 54U, 240U});
            const Rgba8 btn_border = enabled
                ? (play ? p.cyan_bright : p.electric_blue)
                : WithAlpha(p.dimmed, 160U);
            FillRoundedRectAa(s, static_cast<float>(button.x),
                static_cast<float>(kAudioButtonTop), static_cast<float>(button.width),
                static_cast<float>(kAudioButtonHeight), 3.0F, btn_fill, btn_border,
                play && enabled ? 1.5F : 1.0F);
            const float bh = play ? 11.0F : 8.5F;
            const float lw = MeasureIpcaTextWidth(button.label, bh, 0.13F);
            const float lx = static_cast<float>(button.x) +
                (static_cast<float>(button.width) - lw) * 0.5F;
            const float ly = static_cast<float>(kAudioButtonTop) +
                (static_cast<float>(kAudioButtonHeight) - bh) * 0.5F;
            const Rgba8 text_col = enabled
                ? (play ? (hc ? p.dark_ink : p.gold) : p.ink)
                : p.dimmed;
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
        kx = DrawIpcaKeyLegendPill(s, kx, 417.0F, "F1", "BACK", hc);
        kx = DrawIpcaKeyLegendPill(s, kx, 417.0F, "F3", data.common_models ? "LOCAL" : "SHARED", hc);
        kx = DrawIpcaKeyLegendPill(s, kx, 417.0F, "F8/F9", "LEVEL", hc);
        (void)DrawIpcaKeyLegendPill(s, kx, 417.0F, "F11", "CLEAN", hc);
    }
}
} // namespace omega::app
