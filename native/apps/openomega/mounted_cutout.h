#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace omega::app
{
// [mounted texture load, exclusive access] Give black, fully transparent
// texels one ring of color for the linear sampler. Only texels that pass
// the alpha test contribute. Alpha never changes, so a filled texel cannot
// become a donor later in the scan. Repeat addressing matches the GPU.
inline void PadMountedCutoutEdges(const std::uint32_t width, const std::uint32_t height,
    const std::span<std::uint8_t> rgba) noexcept
{
    if (width == 0U || height == 0U || width > 512U || height > 512U ||
        rgba.size() != static_cast<std::size_t>(width) * height * 4U)
        return;

    for (std::uint32_t y = 0U; y < height; ++y)
    {
        for (std::uint32_t x = 0U; x < width; ++x)
        {
            const auto target = (y * width + x) * 4U;
            if (rgba[target + 3U] || rgba[target] || rgba[target + 1U] || rgba[target + 2U])
                continue;
            // Collapse duplicate neighbors on one- and two-texel mip axes.
            const auto first_x = width > 2U ? (x == 0U ? width - 1U : x - 1U) : 0U;
            const auto first_y = height > 2U ? (y == 0U ? height - 1U : y - 1U) : 0U;
            std::uint32_t sum[3]{};
            std::uint32_t weight = 0U;
            for (std::uint32_t j = 0U; j < 3U && j < height; ++j)
            {
                const auto sy = first_y + j < height ? first_y + j : first_y + j - height;
                for (std::uint32_t i = 0U; i < 3U && i < width; ++i)
                {
                    const auto sx = first_x + i < width ? first_x + i : first_x + i - width;
                    const auto src = (sy * width + sx) * 4U;
                    const std::uint32_t alpha = rgba[src + 3U];
                    if (alpha < 64U)
                        continue;
                    weight += alpha;
                    for (std::size_t c = 0U; c < 3U; ++c)
                        sum[c] += alpha * rgba[src + c];
                }
            }
            if (weight > 0U)
                for (std::size_t c = 0U; c < 3U; ++c)
                    rgba[target + c] = static_cast<std::uint8_t>((sum[c] + weight / 2U) / weight);
        }
    }
}
} // namespace omega::app
