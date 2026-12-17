#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace omega::app
{
// [any thread; reentrant] Borrows immutable alpha bytes for this call only;
// no ownership transfer, allocation or I/O. The caller keeps them alive and
// unmodified. Four texel reads implement base-plane linear filtering with
// REPEAT addressing; row zero is the top (v = 0).
[[nodiscard]] inline bool CameraAlphaCovers(
    const std::span<const std::uint8_t> alpha,
    const std::uint32_t width, const std::uint32_t height,
    const double u, const double v) noexcept
{
    if (width == 0U || height == 0U || width > 512U || height > 512U ||
        !std::isfinite(u) || !std::isfinite(v))
        return false;
    const std::size_t stride = width;
    if (alpha.size() != stride * height)
        return false;

    // Reduce before scaling so even the largest finite coordinates cannot
    // overflow. Adding one may round a tiny negative remainder to one;
    // the seam still wraps the second texel back to zero below.
    double wrapped_u = std::fmod(u, 1.0);
    double wrapped_v = std::fmod(v, 1.0);
    if (wrapped_u < 0.0)
        wrapped_u += 1.0;
    if (wrapped_v < 0.0)
        wrapped_v += 1.0;
    const double x = wrapped_u * static_cast<double>(width) - 0.5;
    const double y = wrapped_v * static_cast<double>(height) - 0.5;
    const double floor_x = std::floor(x);
    const double floor_y = std::floor(y);
    const double tx = x - floor_x;
    const double ty = y - floor_y;

    // Floors are bounded to [-1, dimension - 1]. Convert only nonnegative
    // values, and wrap each neighboring texel independently.
    const std::size_t x0 = floor_x < 0.0 ? stride - 1U :
        static_cast<std::size_t>(floor_x);
    const std::size_t y0 = floor_y < 0.0 ? height - 1U :
        static_cast<std::size_t>(floor_y);
    const std::size_t x1 = x0 + 1U == stride ? 0U : x0 + 1U;
    const std::size_t y1 = y0 + 1U == height ? 0U : y0 + 1U;
    const double a00 = static_cast<double>(alpha[y0 * stride + x0]);
    const double a10 = static_cast<double>(alpha[y0 * stride + x1]);
    const double a01 = static_cast<double>(alpha[y1 * stride + x0]);
    const double a11 = static_cast<double>(alpha[y1 * stride + x1]);
    const double top = a00 + (a10 - a00) * tx;
    const double bottom = a01 + (a11 - a01) * tx;
    return top + (bottom - top) * ty >= 0.25 * 255.0;
}
} // namespace omega::app
