#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace omega::app::ipca_ui
{
using Rgba8 = std::array<std::uint8_t, 4U>;

inline constexpr float kPi = 3.14159265358979323846F;

struct Rgba8Surface
{
    std::uint8_t* data = nullptr;
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;

    [[nodiscard]] bool valid() const noexcept
    {
        return data != nullptr && width > 0U && height > 0U;
    }
};

[[nodiscard]] inline Rgba8Surface MakeSurface(
    const std::span<std::uint8_t> pixels, const std::uint32_t width,
    const std::uint32_t height) noexcept
{
    if (width == 0U || height == 0U)
        return {};
    const std::uint64_t required =
        static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * 4ULL;
    if (pixels.size() < required)
        return {};
    return Rgba8Surface{pixels.data(), width, height};
}

[[nodiscard]] inline Rgba8Surface MakeSurface(
    const std::span<std::byte> pixels, const std::uint32_t width,
    const std::uint32_t height) noexcept
{
    if (width == 0U || height == 0U)
        return {};
    const std::uint64_t required =
        static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * 4ULL;
    if (pixels.size() < required)
        return {};
    return Rgba8Surface{reinterpret_cast<std::uint8_t*>(pixels.data()), width, height};
}

struct IpcaPalette
{
    Rgba8 backdrop_opaque{7U, 14U, 25U, 255U};
    Rgba8 backdrop_glass{8U, 16U, 29U, 216U};
    Rgba8 panel_glass{11U, 23U, 41U, 224U};
    Rgba8 card_bg{12U, 24U, 42U, 235U};
    Rgba8 row_bg{14U, 27U, 46U, 210U};
    Rgba8 row_hover{22U, 48U, 78U, 228U};
    Rgba8 row_selected{24U, 62U, 108U, 232U};
    Rgba8 electric_blue{46U, 148U, 236U, 255U};
    Rgba8 electric_glow{38U, 134U, 232U, 140U};
    Rgba8 cyan_bright{126U, 224U, 255U, 255U};
    Rgba8 gold{255U, 224U, 72U, 255U};
    Rgba8 ink{234U, 244U, 252U, 255U};
    Rgba8 muted{138U, 168U, 194U, 255U};
    Rgba8 dimmed{84U, 106U, 128U, 255U};
    Rgba8 border{44U, 118U, 178U, 255U};
    Rgba8 armor_blue{46U, 127U, 181U, 255U};
    Rgba8 health_crimson{189U, 43U, 38U, 255U};
    Rgba8 danger_red{255U, 59U, 32U, 255U};
    Rgba8 green_ok{92U, 218U, 148U, 255U};
    Rgba8 amber_warn{255U, 198U, 76U, 255U};
    Rgba8 shadow{2U, 6U, 14U, 180U};
    Rgba8 dark_ink{6U, 12U, 20U, 255U};

    [[nodiscard]] static constexpr IpcaPalette Make(const bool high_contrast) noexcept
    {
        if (!high_contrast)
            return IpcaPalette{};
        return IpcaPalette{
            .backdrop_opaque = {0U, 0U, 0U, 255U},
            .backdrop_glass = {0U, 0U, 0U, 240U},
            .panel_glass = {0U, 0U, 0U, 245U},
            .card_bg = {0U, 0U, 0U, 255U},
            .row_bg = {10U, 10U, 10U, 245U},
            .row_hover = {32U, 32U, 32U, 255U},
            .row_selected = {36U, 36U, 0U, 255U},
            .electric_blue = {255U, 255U, 0U, 255U},
            .electric_glow = {255U, 255U, 0U, 150U},
            .cyan_bright = {255U, 255U, 0U, 255U},
            .gold = {255U, 255U, 0U, 255U},
            .ink = {255U, 255U, 255U, 255U},
            .muted = {224U, 224U, 224U, 255U},
            .dimmed = {160U, 160U, 160U, 255U},
            .border = {255U, 255U, 0U, 255U},
            .armor_blue = {0U, 220U, 255U, 255U},
            .health_crimson = {255U, 48U, 48U, 255U},
            .danger_red = {255U, 48U, 48U, 255U},
            .green_ok = {0U, 255U, 128U, 255U},
            .amber_warn = {255U, 255U, 0U, 255U},
            .shadow = {0U, 0U, 0U, 220U},
            .dark_ink = {0U, 0U, 0U, 255U},
        };
    }
};

struct StackText final
{
    std::array<char, 128U> buf{};
    std::size_t len = 0U;

    void Clear() noexcept { len = 0U; }

    void Append(const std::string_view sv) noexcept
    {
        const std::size_t avail = buf.size() - len;
        const std::size_t count = std::min(avail, sv.size());
        for (std::size_t i = 0U; i < count; ++i)
            buf[len + i] = sv[i];
        len += count;
    }

    void AppendChar(const char ch) noexcept
    {
        if (len < buf.size())
            buf[len++] = ch;
    }

    void AppendU32(const std::uint32_t value) noexcept
    {
        std::array<char, 16U> tmp{};
        const auto [ptr, ec] = std::to_chars(tmp.data(), tmp.data() + tmp.size(), value);
        if (ec == std::errc{})
            Append(std::string_view(tmp.data(), static_cast<std::size_t>(ptr - tmp.data())));
    }

    void AppendTwoDigits(const std::uint32_t value) noexcept
    {
        const std::uint32_t clamped = std::min(value, 99U);
        AppendChar(static_cast<char>('0' + (clamped / 10U)));
        AppendChar(static_cast<char>('0' + (clamped % 10U)));
    }

    [[nodiscard]] std::string_view View() const noexcept
    {
        return std::string_view(buf.data(), len);
    }
};

[[nodiscard]] inline std::uint8_t ClampByte(const float value) noexcept
{
    if (value <= 0.0F)
        return 0U;
    if (value >= 255.0F)
        return 255U;
    return static_cast<std::uint8_t>(value + 0.5F);
}

[[nodiscard]] inline Rgba8 LerpColor(const Rgba8 a, const Rgba8 b, const float t) noexcept
{
    const float u = std::clamp(t, 0.0F, 1.0F);
    return {
        ClampByte(static_cast<float>(a[0U]) + (static_cast<float>(b[0U]) - static_cast<float>(a[0U])) * u),
        ClampByte(static_cast<float>(a[1U]) + (static_cast<float>(b[1U]) - static_cast<float>(a[1U])) * u),
        ClampByte(static_cast<float>(a[2U]) + (static_cast<float>(b[2U]) - static_cast<float>(a[2U])) * u),
        ClampByte(static_cast<float>(a[3U]) + (static_cast<float>(b[3U]) - static_cast<float>(a[3U])) * u),
    };
}

[[nodiscard]] inline Rgba8 WithAlpha(const Rgba8 c, const std::uint8_t alpha) noexcept
{
    return {c[0U], c[1U], c[2U], alpha};
}

inline void ClearSurface(const Rgba8Surface s, const Rgba8 color) noexcept
{
    if (!s.valid())
        return;
    const std::size_t total = static_cast<std::size_t>(s.width) * s.height;
    for (std::size_t i = 0U; i < total; ++i)
    {
        const std::size_t off = i * 4U;
        s.data[off + 0U] = color[0U];
        s.data[off + 1U] = color[1U];
        s.data[off + 2U] = color[2U];
        s.data[off + 3U] = color[3U];
    }
}

inline void BlendPixelRgba8(const Rgba8Surface s, const int x, const int y,
    const Rgba8 src, const float coverage = 1.0F) noexcept
{
    if (!s.valid() || x < 0 || y < 0 ||
        static_cast<std::uint32_t>(x) >= s.width ||
        static_cast<std::uint32_t>(y) >= s.height)
    {
        return;
    }
    const float cov = std::clamp(coverage, 0.0F, 1.0F);
    const float sa = (static_cast<float>(src[3U]) / 255.0F) * cov;
    if (sa <= 1.0e-4F)
        return;

    const std::size_t off =
        (static_cast<std::size_t>(static_cast<std::uint32_t>(y)) * s.width +
         static_cast<std::size_t>(static_cast<std::uint32_t>(x))) * 4U;
    const std::uint8_t da_byte = s.data[off + 3U];
    if (da_byte == 0U)
    {
        s.data[off + 0U] = src[0U];
        s.data[off + 1U] = src[1U];
        s.data[off + 2U] = src[2U];
        s.data[off + 3U] = ClampByte(sa * 255.0F);
        return;
    }
    if (sa >= 0.999F)
    {
        s.data[off + 0U] = src[0U];
        s.data[off + 1U] = src[1U];
        s.data[off + 2U] = src[2U];
        s.data[off + 3U] = 255U;
        return;
    }
    if (da_byte == 255U)
    {
        const float inv = 1.0F - sa;
        s.data[off + 0U] = ClampByte(static_cast<float>(src[0U]) * sa +
                                     static_cast<float>(s.data[off + 0U]) * inv);
        s.data[off + 1U] = ClampByte(static_cast<float>(src[1U]) * sa +
                                     static_cast<float>(s.data[off + 1U]) * inv);
        s.data[off + 2U] = ClampByte(static_cast<float>(src[2U]) * sa +
                                     static_cast<float>(s.data[off + 2U]) * inv);
        s.data[off + 3U] = 255U;
        return;
    }

    const float da = static_cast<float>(da_byte) / 255.0F;
    const float inv_sa = 1.0F - sa;
    const float out_a = sa + da * inv_sa;
    if (out_a <= 1.0e-5F)
        return;
    const float inv_out_a = 1.0F / out_a;
    s.data[off + 0U] = ClampByte((static_cast<float>(src[0U]) * sa +
                                  static_cast<float>(s.data[off + 0U]) * da * inv_sa) * inv_out_a);
    s.data[off + 1U] = ClampByte((static_cast<float>(src[1U]) * sa +
                                  static_cast<float>(s.data[off + 1U]) * da * inv_sa) * inv_out_a);
    s.data[off + 2U] = ClampByte((static_cast<float>(src[2U]) * sa +
                                  static_cast<float>(s.data[off + 2U]) * da * inv_sa) * inv_out_a);
    s.data[off + 3U] = ClampByte(out_a * 255.0F);
}

inline void FillRectBlend(const Rgba8Surface s, const int x, const int y,
    const int width, const int height, const Rgba8 color) noexcept
{
    if (!s.valid() || width <= 0 || height <= 0)
        return;
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(static_cast<int>(s.width), x + width);
    const int y1 = std::min(static_cast<int>(s.height), y + height);
    for (int py = y0; py < y1; ++py)
    {
        for (int px = x0; px < x1; ++px)
            BlendPixelRgba8(s, px, py, color, 1.0F);
    }
}

inline void FillRoundedRectAa(const Rgba8Surface s, const float x, const float y,
    const float width, const float height, const float radius,
    const Rgba8 fill_color, const Rgba8 border_color = {0U, 0U, 0U, 0U},
    const float border_width = 0.0F) noexcept
{
    if (!s.valid() || width <= 0.0F || height <= 0.0F)
        return;
    const float hw = width * 0.5F;
    const float hh = height * 0.5F;
    const float r = std::clamp(radius, 0.0F, std::min(hw, hh));
    const float cx = x + hw;
    const float cy = y + hh;
    const float qx_base = hw - r;
    const float qy_base = hh - r;

    const int min_x = std::max(0, static_cast<int>(std::floor(x - 1.5F)));
    const int min_y = std::max(0, static_cast<int>(std::floor(y - 1.5F)));
    const int max_x = std::min(static_cast<int>(s.width) - 1,
        static_cast<int>(std::ceil(x + width + 1.5F)));
    const int max_y = std::min(static_cast<int>(s.height) - 1,
        static_cast<int>(std::ceil(y + height + 1.5F)));

    for (int py = min_y; py <= max_y; ++py)
    {
        const float dy = std::fabs((static_cast<float>(py) + 0.5F) - cy) - qy_base;
        for (int px = min_x; px <= max_x; ++px)
        {
            const float dx = std::fabs((static_cast<float>(px) + 0.5F) - cx) - qx_base;
            const float out_dx = std::max(dx, 0.0F);
            const float out_dy = std::max(dy, 0.0F);
            const float dist = std::sqrt(out_dx * out_dx + out_dy * out_dy) +
                               std::min(std::max(dx, dy), 0.0F) - r;
            const float outer_cov = std::clamp(0.5F - dist, 0.0F, 1.0F);
            if (outer_cov <= 0.0F)
                continue;
            if (fill_color[3U] > 0U)
                BlendPixelRgba8(s, px, py, fill_color, outer_cov);
            if (border_width > 0.0F && border_color[3U] > 0U)
            {
                const float inner_cov = std::clamp(0.5F - (dist + border_width), 0.0F, 1.0F);
                const float ring_cov = std::max(0.0F, outer_cov - inner_cov);
                if (ring_cov > 0.0F)
                    BlendPixelRgba8(s, px, py, border_color, ring_cov);
            }
        }
    }
}

inline void DrawFilledCircleAa(const Rgba8Surface s, const float cx, const float cy,
    const float radius, const Rgba8 fill_color) noexcept
{
    if (!s.valid() || radius <= 0.0F || fill_color[3U] == 0U)
        return;
    const int min_x = std::max(0, static_cast<int>(std::floor(cx - radius - 1.5F)));
    const int min_y = std::max(0, static_cast<int>(std::floor(cy - radius - 1.5F)));
    const int max_x = std::min(static_cast<int>(s.width) - 1,
        static_cast<int>(std::ceil(cx + radius + 1.5F)));
    const int max_y = std::min(static_cast<int>(s.height) - 1,
        static_cast<int>(std::ceil(cy + radius + 1.5F)));
    for (int py = min_y; py <= max_y; ++py)
    {
        const float dy = (static_cast<float>(py) + 0.5F) - cy;
        for (int px = min_x; px <= max_x; ++px)
        {
            const float dx = (static_cast<float>(px) + 0.5F) - cx;
            const float dist = std::sqrt(dx * dx + dy * dy) - radius;
            const float cov = std::clamp(0.5F - dist, 0.0F, 1.0F);
            if (cov > 0.0F)
                BlendPixelRgba8(s, px, py, fill_color, cov);
        }
    }
}

inline void DrawGlowingCircleRingAa(const Rgba8Surface s, const float cx, const float cy,
    const float radius, const float stroke_width, const Rgba8 core_color,
    const Rgba8 glow_color, const float glow_radius) noexcept
{
    if (!s.valid() || radius <= 0.0F)
        return;
    const float half_stroke = std::max(0.4F, stroke_width * 0.5F);
    const float extent = radius + half_stroke + std::max(0.0F, glow_radius) + 1.5F;
    const int min_x = std::max(0, static_cast<int>(std::floor(cx - extent)));
    const int min_y = std::max(0, static_cast<int>(std::floor(cy - extent)));
    const int max_x = std::min(static_cast<int>(s.width) - 1, static_cast<int>(std::ceil(cx + extent)));
    const int max_y = std::min(static_cast<int>(s.height) - 1, static_cast<int>(std::ceil(cy + extent)));

    for (int py = min_y; py <= max_y; ++py)
    {
        const float dy = (static_cast<float>(py) + 0.5F) - cy;
        for (int px = min_x; px <= max_x; ++px)
        {
            const float dx = (static_cast<float>(px) + 0.5F) - cx;
            const float ring_dist = std::fabs(std::sqrt(dx * dx + dy * dy) - radius);
            if (glow_radius > 0.0F && glow_color[3U] > 0U &&
                ring_dist < half_stroke + glow_radius)
            {
                const float g = 1.0F - std::clamp((ring_dist - half_stroke) / glow_radius, 0.0F, 1.0F);
                BlendPixelRgba8(s, px, py, glow_color, g * g);
            }
            const float core_cov = std::clamp(half_stroke + 0.55F - ring_dist, 0.0F, 1.0F);
            if (core_cov > 0.0F)
                BlendPixelRgba8(s, px, py, core_color, core_cov);
        }
    }
}

[[nodiscard]] inline float NormalizeAngleRad(float angle) noexcept
{
    while (angle > kPi)
        angle -= 2.0F * kPi;
    while (angle < -kPi)
        angle += 2.0F * kPi;
    return angle;
}

inline void DrawGlowingArcAa(const Rgba8Surface s, const float cx, const float cy,
    const float radius, const float start_rad, const float end_rad,
    const float stroke_width, const Rgba8 core_color, const Rgba8 glow_color,
    const float glow_radius) noexcept
{
    if (!s.valid() || radius <= 0.0F)
        return;
    const float half_stroke = std::max(0.4F, stroke_width * 0.5F);
    const float extent = radius + half_stroke + std::max(0.0F, glow_radius) + 1.5F;
    const int min_x = std::max(0, static_cast<int>(std::floor(cx - extent)));
    const int min_y = std::max(0, static_cast<int>(std::floor(cy - extent)));
    const int max_x = std::min(static_cast<int>(s.width) - 1, static_cast<int>(std::ceil(cx + extent)));
    const int max_y = std::min(static_cast<int>(s.height) - 1, static_cast<int>(std::ceil(cy + extent)));

    const float mid = (start_rad + end_rad) * 0.5F;
    const float half_span = std::fabs(end_rad - start_rad) * 0.5F;
    const float sx = cx + std::cos(start_rad) * radius;
    const float sy = cy + std::sin(start_rad) * radius;
    const float ex = cx + std::cos(end_rad) * radius;
    const float ey = cy + std::sin(end_rad) * radius;

    for (int py = min_y; py <= max_y; ++py)
    {
        const float fy = static_cast<float>(py) + 0.5F;
        const float dy = fy - cy;
        for (int px = min_x; px <= max_x; ++px)
        {
            const float fx = static_cast<float>(px) + 0.5F;
            const float dx = fx - cx;
            const float ang = std::atan2(dy, dx);
            const float delta = std::fabs(NormalizeAngleRad(ang - mid));
            float d = 0.0F;
            if (delta <= half_span)
            {
                d = std::fabs(std::sqrt(dx * dx + dy * dy) - radius);
            }
            else
            {
                const float dsx = fx - sx;
                const float dsy = fy - sy;
                const float dex = fx - ex;
                const float dey = fy - ey;
                d = std::sqrt(std::min(dsx * dsx + dsy * dsy, dex * dex + dey * dey));
            }
            if (glow_radius > 0.0F && glow_color[3U] > 0U && d < half_stroke + glow_radius)
            {
                const float g = 1.0F - std::clamp((d - half_stroke) / glow_radius, 0.0F, 1.0F);
                BlendPixelRgba8(s, px, py, glow_color, g * g);
            }
            const float cov = std::clamp(half_stroke + 0.55F - d, 0.0F, 1.0F);
            if (cov > 0.0F)
                BlendPixelRgba8(s, px, py, core_color, cov);
        }
    }
}

[[nodiscard]] inline float DistanceToSegment(const float px, const float py,
    const float ax, const float ay, const float bx, const float by) noexcept
{
    const float abx = bx - ax;
    const float aby = by - ay;
    const float len_sq = abx * abx + aby * aby;
    float t = 0.0F;
    if (len_sq > 1.0e-6F)
        t = std::clamp(((px - ax) * abx + (py - ay) * aby) / len_sq, 0.0F, 1.0F);
    const float dx = px - (ax + abx * t);
    const float dy = py - (ay + aby * t);
    return std::sqrt(dx * dx + dy * dy);
}

inline void DrawLineAa(const Rgba8Surface s, const float x0, const float y0,
    const float x1, const float y1, const float thickness, const Rgba8 color,
    const Rgba8 glow_color = {0U, 0U, 0U, 0U}, const float glow_radius = 0.0F) noexcept
{
    if (!s.valid() || thickness <= 0.0F)
        return;
    const float half_w = thickness * 0.5F;
    const float pad = half_w + std::max(0.0F, glow_radius) + 1.5F;
    const int min_x = std::max(0, static_cast<int>(std::floor(std::min(x0, x1) - pad)));
    const int min_y = std::max(0, static_cast<int>(std::floor(std::min(y0, y1) - pad)));
    const int max_x = std::min(static_cast<int>(s.width) - 1,
        static_cast<int>(std::ceil(std::max(x0, x1) + pad)));
    const int max_y = std::min(static_cast<int>(s.height) - 1,
        static_cast<int>(std::ceil(std::max(y0, y1) + pad)));

    for (int py = min_y; py <= max_y; ++py)
    {
        const float fy = static_cast<float>(py) + 0.5F;
        for (int px = min_x; px <= max_x; ++px)
        {
            const float fx = static_cast<float>(px) + 0.5F;
            const float d = DistanceToSegment(fx, fy, x0, y0, x1, y1);
            if (glow_radius > 0.0F && glow_color[3U] > 0U && d < half_w + glow_radius)
            {
                const float g = 1.0F - std::clamp((d - half_w) / glow_radius, 0.0F, 1.0F);
                BlendPixelRgba8(s, px, py, glow_color, g * g);
            }
            const float cov = std::clamp(half_w + 0.55F - d, 0.0F, 1.0F);
            if (cov > 0.0F)
                BlendPixelRgba8(s, px, py, color, cov);
        }
    }
}

inline void DrawFilledTriangleAa(const Rgba8Surface s,
    const float x0, const float y0, const float x1, const float y1,
    const float x2, const float y2, const Rgba8 color) noexcept
{
    if (!s.valid() || color[3U] == 0U)
        return;
    const int min_x = std::max(0, static_cast<int>(std::floor(std::min({x0, x1, x2}) - 1.5F)));
    const int min_y = std::max(0, static_cast<int>(std::floor(std::min({y0, y1, y2}) - 1.5F)));
    const int max_x = std::min(static_cast<int>(s.width) - 1,
        static_cast<int>(std::ceil(std::max({x0, x1, x2}) + 1.5F)));
    const int max_y = std::min(static_cast<int>(s.height) - 1,
        static_cast<int>(std::ceil(std::max({y0, y1, y2}) + 1.5F)));

    const auto edge = [](const float ax, const float ay, const float bx, const float by,
                         const float px, const float py) noexcept {
        return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
    };
    const float area = edge(x0, y0, x1, y1, x2, y2);
    if (std::fabs(area) < 1.0e-5F)
        return;
    const float sign = area > 0.0F ? 1.0F : -1.0F;
    const float len01 = std::max(1.0e-4F, std::hypot(x1 - x0, y1 - y0));
    const float len12 = std::max(1.0e-4F, std::hypot(x2 - x1, y2 - y1));
    const float len20 = std::max(1.0e-4F, std::hypot(x0 - x2, y0 - y2));

    for (int py = min_y; py <= max_y; ++py)
    {
        const float fy = static_cast<float>(py) + 0.5F;
        for (int px = min_x; px <= max_x; ++px)
        {
            const float fx = static_cast<float>(px) + 0.5F;
            const float d0 = (edge(x0, y0, x1, y1, fx, fy) * sign) / len01;
            const float d1 = (edge(x1, y1, x2, y2, fx, fy) * sign) / len12;
            const float d2 = (edge(x2, y2, x0, y0, fx, fy) * sign) / len20;
            const float min_d = std::min({d0, d1, d2});
            const float cov = std::clamp(min_d + 0.5F, 0.0F, 1.0F);
            if (cov > 0.0F)
                BlendPixelRgba8(s, px, py, color, cov);
        }
    }
}

// 45-degree beveled parallelogram gauge (used for Syphon Filter Armor & Health bars).
// `skew_px > 0` slants the left edge right-to-left going downward (top shifted right by skew_px).
inline void DrawAngledParallelogramBarAa(const Rgba8Surface s,
    const float x, const float y, const float width, const float height,
    const float skew_px, const float fill_fraction, const Rgba8 fill_color,
    const Rgba8 track_color, const Rgba8 border_color) noexcept
{
    if (!s.valid() || width <= 0.0F || height <= 0.0F)
        return;
    const float clamped_fill = std::clamp(fill_fraction, 0.0F, 1.0F);
    const float min_x_f = std::min(x, x + skew_px);
    const float max_x_f = std::max(x + width, x + width + skew_px);
    const int min_x = std::max(0, static_cast<int>(std::floor(min_x_f - 1.5F)));
    const int min_y = std::max(0, static_cast<int>(std::floor(y - 1.5F)));
    const int max_x = std::min(static_cast<int>(s.width) - 1, static_cast<int>(std::ceil(max_x_f + 1.5F)));
    const int max_y = std::min(static_cast<int>(s.height) - 1, static_cast<int>(std::ceil(y + height + 1.5F)));
    const float slant_norm = std::hypot(height, skew_px);
    const float inv_slant = slant_norm > 1.0e-4F ? (height / slant_norm) : 1.0F;

    for (int py = min_y; py <= max_y; ++py)
    {
        const float fy = static_cast<float>(py) + 0.5F;
        const float v = std::clamp((fy - y) / height, 0.0F, 1.0F);
        const float row_left = x + skew_px * (1.0F - v);
        const float row_right = row_left + width;
        const float dy_in = std::min(fy - y, (y + height) - fy);
        for (int px = min_x; px <= max_x; ++px)
        {
            const float fx = static_cast<float>(px) + 0.5F;
            const float dx_in = std::min(fx - row_left, row_right - fx) * inv_slant;
            const float signed_in = std::min(dx_in, dy_in);
            const float outer_cov = std::clamp(signed_in + 0.5F, 0.0F, 1.0F);
            if (outer_cov <= 0.0F)
                continue;

            const float fill_x = row_left + width * clamped_fill;
            const float fill_cov =
                clamped_fill <= 0.0F ? 0.0F : std::clamp((fill_x - fx) * inv_slant + 0.5F, 0.0F, 1.0F);
            if (track_color[3U] > 0U)
                BlendPixelRgba8(s, px, py, track_color, outer_cov);
            if (fill_cov > 0.0F && fill_color[3U] > 0U)
            {
                // Subtle top-half specular sheen on the active gauge fill.
                const Rgba8 shaded = v < 0.42F
                    ? LerpColor(fill_color, Rgba8{255U, 255U, 255U, fill_color[3U]}, 0.18F)
                    : fill_color;
                BlendPixelRgba8(s, px, py, shaded, outer_cov * fill_cov);
            }
            if (border_color[3U] > 0U)
            {
                const float inner_cov = std::clamp(signed_in - 0.65F, 0.0F, 1.0F);
                const float border_cov = std::max(0.0F, outer_cov - inner_cov);
                if (border_cov > 0.0F)
                    BlendPixelRgba8(s, px, py, border_color, border_cov);
            }
        }
    }
}

// ============================================================================
// High-Res Anti-Aliased Vector/SDF Sans-Serif Font (ASCII 0x20..0x7E)
// Geometric Agency/Eurostile proportions on a 6x10 normalized grid.
// Each stroke is packed into 16 bits: (x0<<12)|(y0<<8)|(x1<<4)|y1 with x in [0..6], y in [0..10].
// ============================================================================
namespace font_detail
{
inline constexpr std::uint16_t Seg(
    const unsigned x0, const unsigned y0, const unsigned x1, const unsigned y1) noexcept
{
    return static_cast<std::uint16_t>(((x0 & 0xFU) << 12U) | ((y0 & 0xFU) << 8U) |
                                      ((x1 & 0xFU) << 4U) | (y1 & 0xFU));
}

inline constexpr std::size_t kMaxGlyphSegments = 12U;

struct VectorGlyph
{
    std::array<std::uint16_t, kMaxGlyphSegments> segs{};
    std::uint8_t count = 0U;
    std::uint8_t advance = 7U; // in grid units (glyph body ~6u wide, height 10u)
};

[[nodiscard]] constexpr VectorGlyph LookupGlyph(char ch) noexcept
{
    if (ch >= 'a' && ch <= 'z')
        ch = static_cast<char>(ch - ('a' - 'A'));

    switch (ch)
    {
    case ' ': return {{}, 0U, 5U};
    case 'A': return {{{Seg(0,10,3,0), Seg(3,0,6,10), Seg(1,7,5,7)}}, 3U, 8U};
    case 'B': return {{{Seg(0,0,0,10), Seg(0,0,4,0), Seg(4,0,6,2), Seg(6,2,6,3),
                        Seg(6,3,4,5), Seg(0,5,4,5), Seg(4,5,6,7), Seg(6,7,6,8),
                        Seg(6,8,4,10), Seg(4,10,0,10)}}, 10U, 8U};
    case 'C': return {{{Seg(6,2,4,0), Seg(4,0,2,0), Seg(2,0,0,2), Seg(0,2,0,8),
                        Seg(0,8,2,10), Seg(2,10,4,10), Seg(4,10,6,8)}}, 7U, 8U};
    case 'D': return {{{Seg(0,0,0,10), Seg(0,0,4,0), Seg(4,0,6,2), Seg(6,2,6,8),
                        Seg(6,8,4,10), Seg(4,10,0,10)}}, 6U, 8U};
    case 'E': return {{{Seg(0,0,0,10), Seg(0,0,6,0), Seg(0,5,5,5), Seg(0,10,6,10)}}, 4U, 8U};
    case 'F': return {{{Seg(0,0,0,10), Seg(0,0,6,0), Seg(0,5,5,5)}}, 3U, 8U};
    case 'G': return {{{Seg(6,2,4,0), Seg(4,0,2,0), Seg(2,0,0,2), Seg(0,2,0,8),
                        Seg(0,8,2,10), Seg(2,10,5,10), Seg(5,10,6,8), Seg(6,8,6,5),
                        Seg(6,5,3,5)}}, 9U, 8U};
    case 'H': return {{{Seg(0,0,0,10), Seg(6,0,6,10), Seg(0,5,6,5)}}, 3U, 8U};
    case 'I': return {{{Seg(2,0,2,10), Seg(0,0,4,0), Seg(0,10,4,10)}}, 3U, 6U};
    case 'J': return {{{Seg(5,0,5,8), Seg(5,8,3,10), Seg(3,10,1,10), Seg(1,10,0,8)}}, 4U, 7U};
    case 'K': return {{{Seg(0,0,0,10), Seg(6,0,0,5), Seg(1,4,6,10)}}, 3U, 8U};
    case 'L': return {{{Seg(0,0,0,10), Seg(0,10,6,10)}}, 2U, 7U};
    case 'M': return {{{Seg(0,10,0,0), Seg(0,0,3,6), Seg(3,6,6,0), Seg(6,0,6,10)}}, 4U, 8U};
    case 'N': return {{{Seg(0,10,0,0), Seg(0,0,6,10), Seg(6,10,6,0)}}, 3U, 8U};
    case 'O': return {{{Seg(2,0,4,0), Seg(4,0,6,2), Seg(6,2,6,8), Seg(6,8,4,10),
                        Seg(4,10,2,10), Seg(2,10,0,8), Seg(0,8,0,2), Seg(0,2,2,0)}}, 8U, 8U};
    case 'P': return {{{Seg(0,0,0,10), Seg(0,0,4,0), Seg(4,0,6,2), Seg(6,2,6,4),
                        Seg(6,4,4,6), Seg(4,6,0,6)}}, 6U, 8U};
    case 'Q': return {{{Seg(2,0,4,0), Seg(4,0,6,2), Seg(6,2,6,8), Seg(6,8,4,10),
                        Seg(4,10,2,10), Seg(2,10,0,8), Seg(0,8,0,2), Seg(0,2,2,0),
                        Seg(3,7,6,10)}}, 9U, 8U};
    case 'R': return {{{Seg(0,0,0,10), Seg(0,0,4,0), Seg(4,0,6,2), Seg(6,2,6,4),
                        Seg(6,4,4,5), Seg(4,5,0,5), Seg(3,5,6,10)}}, 7U, 8U};
    case 'S': return {{{Seg(6,2,4,0), Seg(4,0,2,0), Seg(2,0,0,2), Seg(0,2,0,3),
                        Seg(0,3,2,5), Seg(2,5,4,5), Seg(4,5,6,7), Seg(6,7,6,8),
                        Seg(6,8,4,10), Seg(4,10,0,9)}}, 10U, 8U};
    case 'T': return {{{Seg(0,0,6,0), Seg(3,0,3,10)}}, 2U, 8U};
    case 'U': return {{{Seg(0,0,0,8), Seg(0,8,2,10), Seg(2,10,4,10), Seg(4,10,6,8),
                        Seg(6,8,6,0)}}, 5U, 8U};
    case 'V': return {{{Seg(0,0,3,10), Seg(3,10,6,0)}}, 2U, 8U};
    case 'W': return {{{Seg(0,0,1,10), Seg(1,10,3,4), Seg(3,4,5,10), Seg(5,10,6,0)}}, 4U, 8U};
    case 'X': return {{{Seg(0,0,6,10), Seg(6,0,0,10)}}, 2U, 8U};
    case 'Y': return {{{Seg(0,0,3,5), Seg(6,0,3,5), Seg(3,5,3,10)}}, 3U, 8U};
    case 'Z': return {{{Seg(0,0,6,0), Seg(6,0,0,10), Seg(0,10,6,10)}}, 3U, 8U};

    case '0': return {{{Seg(2,0,4,0), Seg(4,0,6,2), Seg(6,2,6,8), Seg(6,8,4,10),
                        Seg(4,10,2,10), Seg(2,10,0,8), Seg(0,8,0,2), Seg(0,2,2,0),
                        Seg(1,8,5,2)}}, 9U, 8U};
    case '1': return {{{Seg(1,2,3,0), Seg(3,0,3,10), Seg(1,10,5,10)}}, 3U, 7U};
    case '2': return {{{Seg(0,2,2,0), Seg(2,0,4,0), Seg(4,0,6,2), Seg(6,2,6,4),
                        Seg(6,4,0,10), Seg(0,10,6,10)}}, 6U, 8U};
    case '3': return {{{Seg(0,1,2,0), Seg(2,0,4,0), Seg(4,0,6,2), Seg(6,2,4,5),
                        Seg(2,5,4,5), Seg(4,5,6,8), Seg(6,8,4,10), Seg(4,10,2,10),
                        Seg(2,10,0,9)}}, 9U, 8U};
    case '4': return {{{Seg(5,10,5,0), Seg(5,0,0,6), Seg(0,6,6,6)}}, 3U, 8U};
    case '5': return {{{Seg(6,0,0,0), Seg(0,0,0,5), Seg(0,5,4,5), Seg(4,5,6,7),
                        Seg(6,7,6,8), Seg(6,8,4,10), Seg(4,10,1,10), Seg(1,10,0,9)}}, 8U, 8U};
    case '6': return {{{Seg(5,0,2,0), Seg(2,0,0,2), Seg(0,2,0,8), Seg(0,8,2,10),
                        Seg(2,10,4,10), Seg(4,10,6,8), Seg(6,8,6,6), Seg(6,6,4,5),
                        Seg(4,5,0,5)}}, 9U, 8U};
    case '7': return {{{Seg(0,0,6,0), Seg(6,0,2,10)}}, 2U, 8U};
    case '8': return {{{Seg(2,0,4,0), Seg(4,0,6,2), Seg(6,2,4,5), Seg(4,5,2,5),
                        Seg(2,5,0,2), Seg(0,2,2,0), Seg(4,5,6,8), Seg(6,8,4,10),
                        Seg(4,10,2,10), Seg(2,10,0,8), Seg(0,8,2,5)}}, 11U, 8U};
    case '9': return {{{Seg(6,5,2,5), Seg(2,5,0,4), Seg(0,4,0,2), Seg(0,2,2,0),
                        Seg(2,0,4,0), Seg(4,0,6,2), Seg(6,2,6,8), Seg(6,8,4,10),
                        Seg(4,10,1,10)}}, 9U, 8U};

    case '.': return {{{Seg(2,9,2,10)}}, 1U, 5U};
    case ',': return {{{Seg(2,8,1,10)}}, 1U, 5U};
    case ':': return {{{Seg(2,3,2,4), Seg(2,8,2,9)}}, 2U, 5U};
    case ';': return {{{Seg(2,3,2,4), Seg(2,8,1,10)}}, 2U, 5U};
    case '-': return {{{Seg(1,5,5,5)}}, 1U, 7U};
    case '_': return {{{Seg(0,10,6,10)}}, 1U, 7U};
    case '+': return {{{Seg(3,2,3,8), Seg(0,5,6,5)}}, 2U, 8U};
    case '=': return {{{Seg(0,3,6,3), Seg(0,7,6,7)}}, 2U, 8U};
    case '/': return {{{Seg(0,10,6,0)}}, 1U, 7U};
    case '\\': return {{{Seg(0,0,6,10)}}, 1U, 7U};
    case '|': return {{{Seg(2,0,2,10)}}, 1U, 5U};
    case '!': return {{{Seg(2,0,2,6), Seg(2,9,2,10)}}, 2U, 5U};
    case '?': return {{{Seg(0,2,2,0), Seg(2,0,4,0), Seg(4,0,6,2), Seg(6,2,3,6),
                        Seg(3,9,3,10)}}, 5U, 8U};
    case '(': return {{{Seg(4,0,2,3), Seg(2,3,2,7), Seg(2,7,4,10)}}, 3U, 6U};
    case ')': return {{{Seg(1,0,3,3), Seg(3,3,3,7), Seg(3,7,1,10)}}, 3U, 6U};
    case '[': return {{{Seg(4,0,1,0), Seg(1,0,1,10), Seg(1,10,4,10)}}, 3U, 6U};
    case ']': return {{{Seg(1,0,4,0), Seg(4,0,4,10), Seg(4,10,1,10)}}, 3U, 6U};
    case '<': return {{{Seg(5,1,1,5), Seg(1,5,5,9)}}, 2U, 7U};
    case '>': return {{{Seg(1,1,5,5), Seg(5,5,1,9)}}, 2U, 7U};
    case '^': return {{{Seg(1,5,3,1), Seg(3,1,5,5)}}, 2U, 7U};
    case '%': return {{{Seg(0,10,6,0), Seg(0,1,1,1), Seg(1,1,1,2), Seg(5,8,6,8),
                        Seg(6,8,6,9)}}, 5U, 8U};
    case '#': return {{{Seg(2,0,1,10), Seg(5,0,4,10), Seg(0,3,6,3), Seg(0,7,6,7)}}, 4U, 8U};
    case '&': return {{{Seg(6,10,1,4), Seg(1,4,1,2), Seg(1,2,3,0), Seg(3,0,5,2),
                        Seg(5,2,1,7), Seg(1,7,2,10), Seg(2,10,4,10), Seg(4,10,6,7)}}, 8U, 8U};
    case '*': return {{{Seg(3,2,3,8), Seg(0,3,6,7), Seg(6,3,0,7)}}, 3U, 8U};
    case '\'': return {{{Seg(2,0,2,3)}}, 1U, 4U};
    case '"': return {{{Seg(1,0,1,3), Seg(4,0,4,3)}}, 2U, 6U};
    case '~': return {{{Seg(0,5,2,3), Seg(2,3,4,7), Seg(4,7,6,5)}}, 3U, 8U};
    case '@': return {{{Seg(5,7,2,7), Seg(2,7,2,3), Seg(2,3,4,3), Seg(4,3,4,7),
                        Seg(6,7,6,2), Seg(6,2,4,0), Seg(4,0,1,0), Seg(1,0,0,2),
                        Seg(0,2,0,8), Seg(0,8,2,10)}}, 10U, 8U};
    default:  return {{{Seg(1,1,5,1), Seg(5,1,5,9), Seg(5,9,1,9), Seg(1,9,1,1)}}, 4U, 7U};
    }
}
} // namespace font_detail

[[nodiscard]] inline float MeasureIpcaTextWidth(const std::string_view text,
    const float pixel_height, const float tracking = 0.14F) noexcept
{
    if (text.empty() || pixel_height <= 0.0F)
        return 0.0F;
    const float scale = pixel_height / 10.0F;
    const float track_px = pixel_height * tracking;
    float total = 0.0F;
    for (std::size_t i = 0U; i < text.size(); ++i)
    {
        const auto g = font_detail::LookupGlyph(text[i]);
        total += static_cast<float>(g.advance) * scale;
        if (i + 1U < text.size())
            total += track_px;
    }
    return total;
}

inline void DrawIpcaTextRgba8(const Rgba8Surface s, const std::string_view text,
    const float x, const float y, const float pixel_height, const Rgba8 color,
    const float tracking = 0.14F, const bool drop_shadow = true,
    const Rgba8 glow_color = {0U, 0U, 0U, 0U}, const float max_width = 1.0e6F) noexcept
{
    if (!s.valid() || text.empty() || pixel_height <= 0.0F)
        return;
    const float scale = pixel_height / 10.0F;
    const float track_px = pixel_height * tracking;
    const float half_stroke = std::max(0.55F, pixel_height * 0.078F);
    const float glow_rad = glow_color[3U] > 0U ? std::max(1.4F, pixel_height * 0.14F) : 0.0F;
    const float pad = half_stroke + std::max(glow_rad, drop_shadow ? 1.5F : 0.0F) + 1.0F;
    const Rgba8 shadow_col{2U, 6U, 14U, static_cast<std::uint8_t>((color[3U] * 170U) / 255U)};

    float cursor = x;
    for (const char ch : text)
    {
        const auto g = font_detail::LookupGlyph(ch);
        const float adv = static_cast<float>(g.advance) * scale;
        if (cursor - x + adv > max_width + 0.5F)
            break;

        if (g.count > 0U)
        {
            const int min_x = std::max(0, static_cast<int>(std::floor(cursor - pad)));
            const int min_y = std::max(0, static_cast<int>(std::floor(y - pad)));
            const int max_x = std::min(static_cast<int>(s.width) - 1,
                static_cast<int>(std::ceil(cursor + 6.0F * scale + pad)));
            const int max_y = std::min(static_cast<int>(s.height) - 1,
                static_cast<int>(std::ceil(y + 10.0F * scale + pad)));

            // Pre-transform segments for this glyph once.
            std::array<std::array<float, 4U>, font_detail::kMaxGlyphSegments> segs{};
            const std::uint8_t seg_count = std::min<std::uint8_t>(
                g.count, static_cast<std::uint8_t>(font_detail::kMaxGlyphSegments));
            for (std::uint8_t si = 0U; si < seg_count; ++si)
            {
                const std::uint16_t packed = g.segs[si];
                segs[si] = {
                    cursor + static_cast<float>((packed >> 12U) & 0xFU) * scale,
                    y + static_cast<float>((packed >> 8U) & 0xFU) * scale,
                    cursor + static_cast<float>((packed >> 4U) & 0xFU) * scale,
                    y + static_cast<float>(packed & 0xFU) * scale,
                };
            }

            for (int py = min_y; py <= max_y; ++py)
            {
                const float fy = static_cast<float>(py) + 0.5F;
                for (int px = min_x; px <= max_x; ++px)
                {
                    const float fx = static_cast<float>(px) + 0.5F;
                    float min_d = 1.0e6F;
                    float shadow_d = 1.0e6F;
                    for (std::uint8_t si = 0U; si < seg_count; ++si)
                    {
                        const auto& seg = segs[si];
                        const float d = DistanceToSegment(fx, fy, seg[0U], seg[1U], seg[2U], seg[3U]);
                        if (d < min_d)
                            min_d = d;
                        if (drop_shadow)
                        {
                            const float sd = DistanceToSegment(
                                fx - 1.0F, fy - 1.0F, seg[0U], seg[1U], seg[2U], seg[3U]);
                            if (sd < shadow_d)
                                shadow_d = sd;
                        }
                    }
                    if (drop_shadow && shadow_d < half_stroke + 0.6F)
                    {
                        const float scov = std::clamp(half_stroke + 0.55F - shadow_d, 0.0F, 1.0F);
                        if (scov > 0.0F)
                            BlendPixelRgba8(s, px, py, shadow_col, scov);
                    }
                    if (glow_rad > 0.0F && min_d < half_stroke + glow_rad)
                    {
                        const float gfac =
                            1.0F - std::clamp((min_d - half_stroke) / glow_rad, 0.0F, 1.0F);
                        BlendPixelRgba8(s, px, py, glow_color, gfac * gfac);
                    }
                    const float cov = std::clamp(half_stroke + 0.58F - min_d, 0.0F, 1.0F);
                    if (cov > 0.0F)
                        BlendPixelRgba8(s, px, py, color, cov);
                }
            }
        }
        cursor += adv + track_px;
    }
}

// Convenience span overload for std::span<std::uint8_t> callers.
inline void DrawIpcaTextRgba8(const std::span<std::uint8_t> rgba8_out,
    const std::uint32_t width, const std::uint32_t height, const std::string_view text,
    const float x, const float y, const float pixel_height, const Rgba8 color,
    const float tracking = 0.14F, const bool drop_shadow = true,
    const Rgba8 glow_color = {0U, 0U, 0U, 0U}, const float max_width = 1.0e6F) noexcept
{
    DrawIpcaTextRgba8(MakeSurface(rgba8_out, width, height), text, x, y, pixel_height, color,
        tracking, drop_shadow, glow_color, max_width);
}

// Double glowing electric-blue Agency header banner.
inline void DrawIpcaHeaderBanner(const Rgba8Surface s, const float x, const float y,
    const float width, const float height, const std::string_view title,
    const std::string_view subtitle, const bool high_contrast) noexcept
{
    if (!s.valid() || width <= 0.0F || height <= 0.0F)
        return;
    const IpcaPalette p = IpcaPalette::Make(high_contrast);
    const int x0 = std::max(0, static_cast<int>(x));
    const int y0 = std::max(0, static_cast<int>(y));
    const int x1 = std::min(static_cast<int>(s.width), static_cast<int>(x + width));
    const int y1 = std::min(static_cast<int>(s.height), static_cast<int>(y + height));
    for (int py = y0; py < y1; ++py)
    {
        const float t = (static_cast<float>(py - y0)) / std::max(1.0F, height);
        const Rgba8 row_col = high_contrast
            ? Rgba8{0U, 0U, 0U, 255U}
            : LerpColor(Rgba8{16U, 42U, 76U, 232U}, Rgba8{9U, 20U, 36U, 224U}, t);
        for (int px = x0; px < x1; ++px)
            BlendPixelRgba8(s, px, py, row_col, 1.0F);
    }

    // Double glowing electric-blue top & bottom hairlines (pixel-center aligned).
    DrawLineAa(s, x, y + 1.5F, x + width, y + 1.5F, 1.4F, p.electric_blue, p.electric_glow, 2.0F);
    DrawLineAa(s, x, y + height - 1.5F, x + width, y + height - 1.5F, 1.6F,
        p.electric_blue, p.electric_glow, 2.4F);
    DrawLineAa(s, x + 8.0F, y + 8.0F, x + 8.0F, y + height - 8.0F, 3.0F,
        p.cyan_bright, p.electric_glow, 2.2F);

    if (!title.empty())
    {
        DrawIpcaTextRgba8(s, title, x + 20.0F, y + 9.0F, 16.0F, p.ink, 0.16F, true,
            WithAlpha(p.electric_blue, 95U), std::max(16.0F, width - 32.0F));
    }
    if (!subtitle.empty())
    {
        DrawIpcaTextRgba8(s, subtitle, x + 20.0F, y + 31.0F, 9.5F, p.cyan_bright, 0.18F, false,
            {0U, 0U, 0U, 0U}, std::max(16.0F, width - 32.0F));
    }
}

// Glowing blue [   ] selection brackets + horizontal flare behind Agency gold highlight.
inline void DrawIpcaSelectionBrackets(const Rgba8Surface s, const float x, const float y,
    const float width, const float height, const bool high_contrast) noexcept
{
    if (!s.valid() || width <= 8.0F || height <= 6.0F)
        return;
    const IpcaPalette p = IpcaPalette::Make(high_contrast);
    FillRoundedRectAa(s, x, y, width, height, 3.0F, p.row_selected,
        WithAlpha(p.electric_blue, 170U), 1.0F);

    // Subtle horizontal glowing flare across the vertical midline.
    const float mid_y = y + height * 0.5F;
    const int fx0 = std::max(0, static_cast<int>(x + 4.0F));
    const int fx1 = std::min(static_cast<int>(s.width), static_cast<int>(x + width - 4.0F));
    const float cx = x + width * 0.5F;
    const float inv_hw = 1.0F / std::max(1.0F, width * 0.5F);
    for (int px = fx0; px < fx1; ++px)
    {
        const float edge_fade = 1.0F - std::min(1.0F, std::fabs((static_cast<float>(px) + 0.5F) - cx) * inv_hw);
        const float strength = 0.25F + 0.45F * edge_fade;
        BlendPixelRgba8(s, px, static_cast<int>(mid_y), WithAlpha(p.electric_blue, 55U), strength);
    }

    // Left '[' and right ']' glowing electric-blue brackets.
    const float leg = std::min(10.0F, height * 0.34F);
    const float lx = x + 2.0F;
    const float rx = x + width - 2.0F;
    const float ty = y + 2.0F;
    const float by = y + height - 2.0F;
    DrawLineAa(s, lx, ty, lx, by, 2.0F, p.cyan_bright, p.electric_glow, 2.6F);
    DrawLineAa(s, lx, ty, lx + leg, ty, 1.8F, p.cyan_bright, p.electric_glow, 2.2F);
    DrawLineAa(s, lx, by, lx + leg, by, 1.8F, p.cyan_bright, p.electric_glow, 2.2F);

    DrawLineAa(s, rx, ty, rx, by, 2.0F, p.cyan_bright, p.electric_glow, 2.6F);
    DrawLineAa(s, rx, ty, rx - leg, ty, 1.8F, p.cyan_bright, p.electric_glow, 2.2F);
    DrawLineAa(s, rx, by, rx - leg, by, 1.8F, p.cyan_bright, p.electric_glow, 2.2F);
}

// Glowing blue key-badge pill `[KEY] ACTION` for menu footers; returns advanced X coordinate.
[[nodiscard]] inline float DrawIpcaKeyLegendPill(const Rgba8Surface s, const float x, const float y,
    const std::string_view key_text, const std::string_view action_text,
    const bool high_contrast) noexcept
{
    if (!s.valid())
        return x;
    const IpcaPalette p = IpcaPalette::Make(high_contrast);
    const float key_h = 8.5F;
    const float key_w = MeasureIpcaTextWidth(key_text, key_h, 0.14F);
    const float pill_w = key_w + 10.0F;
    const float pill_h = 15.0F;

    FillRoundedRectAa(s, x, y, pill_w, pill_h, 3.0F,
        high_contrast ? Rgba8{24U, 24U, 24U, 255U} : Rgba8{18U, 46U, 80U, 236U},
        p.electric_blue, 1.1F);
    DrawIpcaTextRgba8(s, key_text, x + 5.0F, y + 3.2F, key_h, p.gold, 0.14F, false);

    float next_x = x + pill_w + 5.0F;
    if (!action_text.empty())
    {
        const float act_w = MeasureIpcaTextWidth(action_text, key_h, 0.14F);
        DrawIpcaTextRgba8(s, action_text, next_x, y + 3.2F, key_h, p.ink, 0.14F, false);
        next_x += act_w + 12.0F;
    }
    return next_x;
}

// Four-corner glowing L-brackets framing IPCA dossier cards and panels.
inline void DrawIpcaCornerBrackets(const Rgba8Surface s, const float x, const float y,
    const float width, const float height, const float leg, const Rgba8 color,
    const Rgba8 glow_color = {0U, 0U, 0U, 0U}, const float stroke_width = 1.6F,
    const float glow_radius = 2.0F) noexcept
{
    if (!s.valid() || width <= 4.0F || height <= 4.0F || leg <= 0.0F)
        return;
    const float l = std::min({leg, width * 0.4F, height * 0.4F});
    const float x1 = x + width;
    const float y1 = y + height;
    // Top-left
    DrawLineAa(s, x, y, x + l, y, stroke_width, color, glow_color, glow_radius);
    DrawLineAa(s, x, y, x, y + l, stroke_width, color, glow_color, glow_radius);
    // Top-right
    DrawLineAa(s, x1, y, x1 - l, y, stroke_width, color, glow_color, glow_radius);
    DrawLineAa(s, x1, y, x1, y + l, stroke_width, color, glow_color, glow_radius);
    // Bottom-left
    DrawLineAa(s, x, y1, x + l, y1, stroke_width, color, glow_color, glow_radius);
    DrawLineAa(s, x, y1, x, y1 - l, stroke_width, color, glow_color, glow_radius);
    // Bottom-right
    DrawLineAa(s, x1, y1, x1 - l, y1, stroke_width, color, glow_color, glow_radius);
    DrawLineAa(s, x1, y1, x1, y1 - l, stroke_width, color, glow_color, glow_radius);
}

// Subtle horizontal tactical scanlines across a bounded region (no-op on high contrast).
inline void DrawIpcaScanlines(const Rgba8Surface s, const int x, const int y,
    const int width, const int height, const bool high_contrast,
    const int stride = 3, const std::uint8_t alpha = 16U) noexcept
{
    if (!s.valid() || high_contrast || width <= 0 || height <= 0 || stride <= 1 || alpha == 0U)
        return;
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(static_cast<int>(s.width), x + width);
    const int y1 = std::min(static_cast<int>(s.height), y + height);
    const Rgba8 line_col{2U, 6U, 14U, alpha};
    for (int py = y0; py < y1; py += stride)
    {
        for (int px = x0; px < x1; ++px)
            BlendPixelRgba8(s, px, py, line_col, 1.0F);
    }
}

// Invokes a caller-provided 5x7 glyph callback for ASCII trace parity without drawing bitmap blocks.
template <typename GlyphFn>
inline void TraceGlyphText(const std::string_view text, const std::size_t max_chars,
    GlyphFn& glyph_fn) noexcept
{
    const std::size_t count = std::min(text.size(), max_chars);
    for (std::size_t i = 0U; i < count; ++i)
    {
        char ch = text[i];
        if (ch >= 'a' && ch <= 'z')
            ch = static_cast<char>(ch - ('a' - 'A'));
        (void)glyph_fn(ch);
    }
}
} // namespace omega::app::ipca_ui

namespace omega::app
{
// [game/main/render thread; pure, allocation-free] Rasterizes the CreateAgent
// BODY / HEAD variant selector pill (264x20) into `rgba8_out`. Trailing bytes untouched.
// hover_half == -1 (default) is bit-exact with the unhovered pill; 0 highlights left BODY
// half [2, width/2) and 1 highlights right HEAD half [width/2, width-2).
inline void RasterizeCreateAgentVariantPillRgba8(
    std::span<std::uint8_t> rgba8_out, const std::uint32_t width,
    const std::uint32_t height, const std::string_view pill_label,
    const bool high_contrast, const int hover_half = -1) noexcept
{
    const ipca_ui::Rgba8Surface surf = ipca_ui::MakeSurface(rgba8_out, width, height);
    if (!surf.valid())
        return;
    const ipca_ui::IpcaPalette pal = ipca_ui::IpcaPalette::Make(high_contrast);
    ipca_ui::ClearSurface(surf, ipca_ui::Rgba8{0U, 0U, 0U, 0U});
    ipca_ui::FillRoundedRectAa(surf, 1.0F, 1.0F,
        static_cast<float>(width) - 2.0F,
        static_cast<float>(height) - 2.0F, 4.0F,
        high_contrast ? ipca_ui::Rgba8{0U, 0U, 0U, 242U}
                      : ipca_ui::Rgba8{8U, 20U, 38U, 212U},
        high_contrast ? pal.gold : ipca_ui::WithAlpha(pal.electric_blue, 215U), 1.1F);
    if ((hover_half == 0 || hover_half == 1) && width >= 16U && height >= 8U)
    {
        const float half_w = static_cast<float>(width) * 0.5F;
        const float hx = (hover_half == 0) ? 2.0F : half_w;
        const float hw = std::max(2.0F, half_w - 2.0F);
        ipca_ui::FillRoundedRectAa(surf, hx, 2.0F, hw,
            static_cast<float>(height) - 4.0F, 3.0F,
            pal.row_hover, high_contrast ? pal.gold : pal.cyan_bright, 1.2F);
    }
    ipca_ui::DrawLineAa(surf, 7.0F, 4.5F, 7.0F, 15.5F, 2.0F, pal.cyan_bright);

    const float text_w = ipca_ui::MeasureIpcaTextWidth(pill_label, 8.8F, 0.13F);
    const float text_x = std::max(14.0F,
        0.5F * (static_cast<float>(width) + 6.0F - text_w));
    ipca_ui::DrawIpcaTextRgba8(surf, pill_label, text_x, 5.6F, 8.8F,
        pal.ink, 0.13F, true, ipca_ui::WithAlpha(pal.electric_blue, 90U),
        static_cast<float>(width) - 18.0F);
}

// Overload formatting "BODY X/Y  //  HEAD Z/W" without heap allocation.
inline void RasterizeCreateAgentVariantPillRgba8(
    std::span<std::uint8_t> rgba8_out, const std::uint32_t width,
    const std::uint32_t height, const std::uint32_t body_1,
    const std::uint32_t body_max, const std::uint32_t head_1,
    const std::uint32_t head_max, const bool high_contrast,
    const int hover_half = -1) noexcept
{
    ipca_ui::StackText label;
    label.Append("BODY ");
    label.AppendU32(body_1);
    label.AppendChar('/');
    label.AppendU32(body_max);
    label.Append("  //  HEAD ");
    label.AppendU32(head_1);
    label.AppendChar('/');
    label.AppendU32(head_max);
    RasterizeCreateAgentVariantPillRgba8(
        rgba8_out, width, height, label.View(), high_contrast, hover_half);
}
} // namespace omega::app
