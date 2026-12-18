#pragma once

#include "level_audio_preview.h"
#include "pc_controls_view.h"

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
using pc_controls_detail::Color;

// Exact decimal uint32 output, right aligned. Ten stack bytes cover the full
// domain; division/remainder never multiply or overflow. Borrows pixels/glyph,
// retains neither, and requires the same exclusive UI-thread access as the panel.
template <class Glyph>
void Number(const std::span<std::byte> pixels, std::uint32_t value,
    const std::size_t right, const std::size_t y, const Color color,
    const std::size_t scale, Glyph& glyph) noexcept
{
    std::array<char, 10U> digits{};
    auto first = digits.size();
    do
    {
        digits[--first] = static_cast<char>('0' + value % 10U);
        value /= 10U;
    } while (value != 0U);
    const auto count = digits.size() - first;
    // Internal callers use scale 1 or 2 with room for all ten digits.
    const auto width = count * 6U * scale;
    pc_controls_detail::Text(pixels,
        std::string_view{digits.data() + first, count},
        right >= width ? right - width : 0U, y, color, scale, count, glyph);
}
} // namespace level_details_detail

// Exclusive UI-thread RGBA8 render; borrows writable pixels and const data only
// for this call. Glyph is copied/moved by value and must supply seven five-bit
// rows without throwing. No heap allocations, retained state, or asset access.
// Short buffers are untouched; only the first 640x448 pixels are written.
// Work is bounded by the fixed grid and capped text lengths. Sequential fills
// dominate memory traffic; glyph branches match the controls panel, with no SIMD
// or platform-specific code. Caller must keep borrowed level storage valid.
template <class Glyph>
void RasterizeLevelDetails(const std::span<std::byte> pixels,
    const LevelDetailsData& data, Glyph glyph) noexcept
{
    using namespace pc_controls_detail;
    using level_details_detail::Number;
    if (pixels.size() < kWidth * kHeight * 4U)
        return;

    const bool hc = data.high_contrast;
    const Color ink = hc ? Color{255U, 255U, 255U, 255U} : kInk;
    const Color muted = hc ? Color{255U, 255U, 255U, 255U} : kMuted;
    const Color ice = hc ? Color{255U, 255U, 0U, 255U} : kIce;
    const Color amber = hc ? Color{255U, 255U, 0U, 255U} : kAmber;
    const Color green = hc ? Color{255U, 255U, 0U, 255U} : Color{151U, 224U, 176U, 255U};
    const Color violet = hc ? Color{255U, 255U, 0U, 255U} : Color{194U, 184U, 244U, 255U};
    const Color card_bg = hc ? Color{0U, 0U, 0U, 255U} : Color{15U, 27U, 39U, 255U};
    const Color rule = hc ? Color{220U, 220U, 220U, 255U} : Color{44U, 68U, 87U, 255U};
    const Color bg = hc ? Color{0U, 0U, 0U, 255U} : Color{9U, 16U, 25U, 255U};
    const Color footer_bg = hc ? Color{20U, 20U, 20U, 255U} : Color{22U, 40U, 55U, 255U};
    Rectangle(pixels, 0U, 0U, kWidth, kHeight, bg);
    for (std::size_t y = 0U; y < 72U; ++y)
        Rectangle(pixels, 0U, y, kWidth, 1U,
            hc ? Color{0U, 0U, 0U, 255U}
               : Color{14U, 27U, static_cast<std::uint8_t>(39U - y / 8U), 255U});

    Rectangle(pixels, 24U, 22U, 3U, 34U, ice);
    Text(pixels, "OPENOMEGA / MOUNTED SCENE", 38U, 20U, ice, 1U, 40U, glyph);
    Text(pixels, "LEVEL DETAILS", 38U, 37U, ink, 2U, 24U, glyph);
    Text(pixels, "LEVEL", 338U, 20U, muted, 1U, 5U, glyph);
    const auto level = data.level.empty() ? std::string_view{"UNKNOWN"} : data.level;
    Text(pixels, level, 338U, 37U, ice, 2U, level.size() > 23U ? 20U : 23U, glyph);
    if (level.size() > 23U)
        Text(pixels, "...", 578U, 37U, ice, 2U, 3U, glyph);
    Text(pixels, "MOUNTED DATA / INSPECTION ONLY", 24U, 73U, muted, 1U, 60U, glyph);
    Text(pixels, "[ ] BROWSE LEVELS", 502U, 73U, ice, 1U, 19U, glyph);

    // Local helpers borrow this invocation's arguments; no retained ownership or
    // moves. Coordinates and text lengths are fixed to their respective cards.
    const auto card = [&](const std::size_t x, const std::size_t y,
                          const std::size_t height, const Color accent) noexcept
    {
        Rectangle(pixels, x, y, 284U, height, card_bg);
        Rectangle(pixels, x, y, 284U, 1U, rule);
        Rectangle(pixels, x, y, 3U, 20U, accent);
    };
    const auto row = [&](const std::size_t x, const std::size_t y,
                         const std::string_view label, const std::uint32_t count,
                         const Color row_ink) noexcept
    {
        Text(pixels, label, x + 14U, y + 4U, muted, 1U, 23U, glyph);
        Number(pixels, count, x + 272U, y, row_ink, 2U, glyph);
    };

    card(24U, 92U, 142U, ice);
    card(332U, 92U, 142U, green);
    Text(pixels, data.visual ? "VISUAL PUBLISHED" : "GEOMETRY PUBLISHED",
        38U, 103U, ice, 1U, 40U, glyph);
    Text(pixels, "TEXTURES AND MESHES", 346U, 103U, green, 1U, 40U, glyph);
    if (data.visual)
    {
        Text(pixels, "MIPS", 506U, 103U, muted, 1U, 4U, glyph);
        Number(pixels, data.mip_levels, 604U, 103U,
            data.omitted_mips != 0U ? amber : green, 1U, glyph);
    }
    row(24U, 123U, "DRAWN", data.drawn, ink);
    row(24U, 149U, "SPATIAL", data.spatial, ink);
    row(24U, 175U, "SHARED", data.shared, ink);
    row(24U, 201U, "COLLISION TRIS", data.triangles, ice);
    row(332U, 123U, "RESIDENT TEX", data.textures, green);
    row(332U, 149U, "REQUESTED TEX", data.requested_textures, ink);
    row(332U, 175U, "FALLBACK MESH", data.fallback_meshes,
        data.fallback_meshes != 0U ? amber : ink);
    row(332U, 201U, "TOTAL MESH", data.total_meshes, ink);

    card(24U, 246U, 128U, amber);
    card(332U, 246U, 128U, violet);
    Text(pixels, "SHORT AUDIO", 38U, 257U, amber, 1U, 18U, glyph);
    Text(pixels, data.common_models ? "SHARED MODEL DESCRIPTORS" : "LEVEL MODEL DESCRIPTORS",
        346U, 257U, violet, 1U, 40U, glyph);
    const auto audio_count = [&](const std::size_t x, const std::string_view label,
                                 const std::uint32_t count) {
        Text(pixels, label, x, 274U, muted, 1U, 12U, glyph);
        Number(pixels, count, x + 59U, 286U, ink, count < 10000U ? 2U : 1U, glyph);
    };
    audio_count(38U, "EXAMINED", data.audio_examined);
    audio_count(132U, "ELIGIBLE", data.audio_eligible);
    audio_count(226U, "BOUND", data.audio_bound);
    const bool previewable = data.preview_selected < data.preview_count &&
        data.preview_count <= LevelAudioPreview::kCapacity;
    if (previewable)
    {
        // Selection and count are right aligned for up to three digits each.
        Text(pixels, "CLIP", 112U, 257U, muted, 1U, 4U, glyph);
        Number(pixels, data.preview_selected + 1U, 160U, 257U, ice, 1U, glyph);
        Text(pixels, "/", 164U, 257U, muted, 1U, 1U, glyph);
        Number(pixels, data.preview_count, 190U, 257U, ice, 1U, glyph);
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
        Text(pixels, status, 238U, 257U, ok ? green : amber, 1U, 10U, glyph);
        for (const auto& button : kLevelAudioButtons)
        {
            const bool play = button.action == LevelAudioAction::Play;
            const bool enabled = play ? !silent : data.preview_count > 1U;
            Rectangle(pixels, button.x, kAudioButtonTop, button.width, kAudioButtonHeight,
                play && enabled ? ice : (hc ? Color{40U, 40U, 40U, 255U} : rule));
            const std::size_t scale = play ? 2U : 1U;
            const auto x = button.x + (button.width - button.label.size() * 6U * scale) / 2U;
            Text(pixels, button.label, x, kAudioButtonTop + (play ? 10U : 13U),
                enabled ? (play ? card_bg : ink) : muted, scale, 10U, glyph);
        }
    }
    else
        Text(pixels, "NO CLIPS", 38U, 317U, muted, 2U, 20U, glyph);
    // Independent status slots preserve both warnings when they occur together.
    Text(pixels, data.audio_truncated || data.audio_read_failed ? "SCAN LIMITED" : "SCAN COMPLETE",
        38U, 357U, data.audio_truncated || data.audio_read_failed ? amber : muted, 1U, 20U, glyph);
    Text(pixels, data.audio_read_failed ? "READ FAILED" : "READ OK",
        182U, 357U, data.audio_read_failed ? amber : muted, 1U, 18U, glyph);

    if (data.models_available)
    {
        const auto pair = [&](const std::string_view label, const std::uint32_t count,
                              const std::size_t x, const std::size_t y) {
            Text(pixels, label, x, y + 4U, muted, 1U, 4U, glyph);
            Number(pixels, count, x + 119U, y, ink, count <= 99999U ? 2U : 1U, glyph);
        };
        pair("SKM", data.skm, 346U, 277U);
        pair("SKA", data.ska, 486U, 277U);
        pair("SKAS", data.skas, 346U, 298U);
        pair("SKL", data.skl, 486U, 298U);
        Text(pixels, "MODEL ERRORS", 346U, 320U, muted, 1U, 20U, glyph);
        Number(pixels, data.model_failures, 604U, 320U,
            data.model_failures != 0U ? amber : ink, 1U, glyph);
        Text(pixels, "ARCHIVE ERRORS", 346U, 333U, muted, 1U, 20U, glyph);
        Number(pixels, data.archive_failures, 604U, 333U,
            data.archive_failures != 0U ? amber : ink, 1U, glyph);
        Text(pixels, "ARCHIVES SKIPPED", 346U, 346U, muted, 1U, 20U, glyph);
        Number(pixels, data.archive_skipped, 604U, 346U,
            data.archive_skipped != 0U ? amber : ink, 1U, glyph);
        Text(pixels, data.models_truncated ? "SCAN LIMITED" : "NO LIMIT HIT",
            346U, 359U, data.models_truncated ? amber : muted, 1U, 20U, glyph);
    }
    else
        Text(pixels, "INDEX UNAVAILABLE", 346U, 300U, amber, 2U, 21U, glyph);

    Rectangle(pixels, 24U, 386U, 592U, 24U, footer_bg);
    Text(pixels, data.manifest_objectives ? "MANIFEST OBJ" : "TEST OBJ",
        38U, 391U, data.manifest_objectives ? green : amber, 2U, 16U, glyph);
    const auto hint = !previewable ? "OBJECTIVE SOURCE / ASSET COUNTS ONLY" :
        data.gamepad ? "LEFT/RIGHT SELECT   F5 OR WEST PLAY" : "LEFT/RIGHT SELECT   F5 PLAY";
    Text(pixels, hint, 286U, 395U, muted, 1U, 53U, glyph);
    Rectangle(pixels, 24U, 418U, 592U, 1U, rule);
    Text(pixels, data.common_models ? "F1 BACK   F3 LOCAL    F8/F9 LEVEL   F11 CLEAN"
                                    : "F1 BACK   F3 SHARED   F8/F9 LEVEL   F11 CLEAN",
        24U, 429U, ink, 2U, 49U, glyph);
}
} // namespace omega::app
