#include "sdl_gpu_host.h"
#include "sdl_platform_service.h"

#include "omega/asset/scene_ir.h"
#include "omega/runtime/render_draw_list.h"
#include "omega/runtime/render_frame_packet.h"
#include "omega/runtime/render_mesh.h"
#include "omega/runtime/render_mesh_draw_list.h"
#include "omega/runtime/render_texture.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iostream>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace omega::app::detail
{
struct SdlGpuHostTestAccess final
{
    [[nodiscard]] static std::expected<
        std::array<runtime::RenderClearColorRgba8, 64U>, std::string>
        ReadbackMeshesForTesting(
            SdlGpuHost& host, const runtime::RenderFramePacket& packet)
    {
        return host.ReadbackMeshesForTesting(packet);
    }
};
} // namespace omega::app::detail

namespace
{
using Clock = std::chrono::steady_clock;

[[nodiscard]] int Fail(const std::string_view message)
{
    std::cerr << "omega_sdl_gpu_mesh_smoke: " << message << '\n';
    return 1;
}

[[nodiscard]] int Fail(const std::string_view message, const std::string& detail)
{
    std::cerr << "omega_sdl_gpu_mesh_smoke: " << message << ": " << detail << '\n';
    return 1;
}

[[nodiscard]] bool MeshPoolIsEmpty(
    const omega::runtime::RenderMeshPoolSnapshot& pool) noexcept
{
    return pool.slot_capacity == 1U && pool.free_slots == 1U &&
           pool.reserved_slots == 0U && pool.resident_slots == 0U &&
           pool.retired_slots == 0U && pool.reserved_positions == 0U &&
           pool.resident_positions == 0U &&
           pool.reserved_triangle_indices == 0U &&
           pool.resident_triangle_indices == 0U && pool.reserved_uvs == 0U &&
           pool.resident_uvs == 0U && pool.reserved_logical_bytes == 0U &&
           pool.resident_logical_bytes == 0U;
}

[[nodiscard]] bool TexturePoolIsEmpty(
    const omega::runtime::RenderTexturePoolSnapshot& pool) noexcept
{
    return pool.slot_capacity == 1U && pool.free_slots == 1U &&
           pool.reserved_slots == 0U && pool.resident_slots == 0U &&
           pool.retired_slots == 0U && pool.reserved_logical_bytes == 0U &&
           pool.resident_logical_bytes == 0U;
}

template <typename Predicate>
[[nodiscard]] bool RenderUntil(omega::app::SdlGpuHost& host,
    omega::runtime::RenderFramePacket& packet, Predicate&& reached,
    const std::string_view phase)
{
    constexpr std::uint32_t maximum_attempts = 240U;
    const auto deadline = Clock::now() + std::chrono::seconds(2);
    for (std::uint32_t attempt = 0U;
         attempt < maximum_attempts && Clock::now() < deadline; ++attempt)
    {
        SDL_PumpEvents();
        auto rendered = host.RenderFrame(packet);
        if (!rendered)
        {
            std::cerr << "omega_sdl_gpu_mesh_smoke: " << phase
                      << " render failed: " << rendered.error() << '\n';
            return false;
        }
        ++packet.rendered_frame_index;
        if (reached(host.Snapshot()))
            return true;
    }

    std::cerr << "omega_sdl_gpu_mesh_smoke: " << phase
              << " did not reach a usable swapchain within its bound\n";
    return false;
}

// Exercise alternating color uploads while earlier frames may still be in
// flight. There is deliberately no idle barrier inside this burst.
[[nodiscard]] bool RenderAlternatingMeshBurst(omega::app::SdlGpuHost& host,
    omega::runtime::RenderFramePacket& packet,
    const omega::runtime::RenderMeshDrawList& first,
    const omega::runtime::RenderMeshDrawList& second)
{
    constexpr std::uint64_t required_mesh_frames = 64U;
    constexpr std::uint32_t maximum_attempts = 512U;
    const auto deadline = Clock::now() + std::chrono::seconds(5);
    const omega::app::GpuHostSnapshot before = host.Snapshot();
    std::uint64_t observed_mesh_frames = 0U;

    for (std::uint32_t attempt = 0U;
         attempt < maximum_attempts && Clock::now() < deadline &&
         observed_mesh_frames < required_mesh_frames;
         ++attempt)
    {
        packet.mesh_draw_list =
            (observed_mesh_frames & 1U) == 0U ? first : second;
        SDL_PumpEvents();
        auto rendered = host.RenderFrame(packet);
        if (!rendered)
        {
            std::cerr
                << "omega_sdl_gpu_mesh_smoke: alternating in-flight mesh burst failed: "
                << rendered.error() << '\n';
            return false;
        }
        ++packet.rendered_frame_index;

        const omega::app::GpuHostSnapshot current = host.Snapshot();
        if (current.mesh_submissions < before.mesh_submissions ||
            current.mesh_submissions - before.mesh_submissions >
                required_mesh_frames)
        {
            std::cerr << "omega_sdl_gpu_mesh_smoke: alternating in-flight mesh "
                         "counters escaped their bound\n";
            return false;
        }
        observed_mesh_frames =
            current.mesh_submissions - before.mesh_submissions;
    }

    const omega::app::GpuHostSnapshot after = host.Snapshot();
    if (observed_mesh_frames != required_mesh_frames ||
        after.successful_mesh_draws !=
            before.successful_mesh_draws + required_mesh_frames)
    {
        std::cerr << "omega_sdl_gpu_mesh_smoke: alternating in-flight mesh "
                     "burst did not submit its exact draw count\n";
        return false;
    }
    return true;
}

// Which texel of the 2x2 checker (each quadrant a solid 4x4 block of an 8x8 texture) a readback
// pixel came from. The textured pixel shader multiplies the sampled albedo by a uniform key-light
// term, so channel structure identifies the texel that was read.
enum class CheckerSwatch
{
    Red,
    Green,
    Blue,
    White,
    Other,
};

[[nodiscard]] std::string_view CheckerSwatchName(const CheckerSwatch swatch) noexcept
{
    switch (swatch)
    {
    case CheckerSwatch::Red:
        return "red";
    case CheckerSwatch::Green:
        return "green";
    case CheckerSwatch::Blue:
        return "blue";
    case CheckerSwatch::White:
        return "white";
    case CheckerSwatch::Other:
        return "other";
    }
    return "other";
}

[[nodiscard]] CheckerSwatch ClassifyCheckerPixel(
    const omega::runtime::RenderClearColorRgba8 pixel) noexcept
{
    if (pixel.alpha != 255U)
        return CheckerSwatch::Other;
    const int red = static_cast<int>(pixel.red);
    const int green = static_cast<int>(pixel.green);
    const int blue = static_cast<int>(pixel.blue);
    const int highest = std::max({red, green, blue});
    const int lowest = std::min({red, green, blue});
    if (highest < 48)
        return CheckerSwatch::Other;
    if (highest - lowest <= 24)
        return CheckerSwatch::White;
    const int dominance = 64;
    if (red == highest && red - std::max(green, blue) >= dominance)
        return CheckerSwatch::Red;
    if (green == highest && green - std::max(red, blue) >= dominance)
        return CheckerSwatch::Green;
    if (blue == highest && blue - std::max(red, green) >= dominance)
        return CheckerSwatch::Blue;
    return CheckerSwatch::Other;
}

// Per-vertex UV and textured-pipeline readback proof.
//
// Draws a screen-filling quad carrying known per-vertex UVs (0,0)..(1,1) against an 8x8 texture
// whose four 4x4 quadrants are four distinguishable colors, then reads back 8x8. All four 4x4
// quadrants must appear as uniform distinct swatches (and not the magenta flat fallback color),
// proving both that the textured DXIL pipeline bound and that per-vertex UVs addressed the texture.
[[nodiscard]] int RunUvCheckerCase(const omega::app::SdlPlatformService& platform)
{
    constexpr std::uint32_t kCheckerExtent = 8U;
    constexpr std::size_t kCheckerBytes =
        static_cast<std::size_t>(kCheckerExtent) * kCheckerExtent * 4U;
    constexpr std::uint64_t kQuadPositions = 4U;
    constexpr std::uint64_t kQuadIndices = 6U;
    // positions*12 + indices*4 + uvs*8.
    constexpr std::uint64_t kQuadLogicalBytes = 4U * 12U + 6U * 4U + 4U * 8U;
    static_assert(kQuadLogicalBytes == 104U);

    auto created_host = omega::app::SdlGpuHost::Create(platform, false,
        omega::runtime::RenderTexturePoolConfig{
            .slot_capacity = 1U,
            .maximum_resident_logical_bytes = kCheckerBytes,
        },
        omega::runtime::RenderMeshPoolConfig{
            .slot_capacity = 1U,
            .maximum_resident_positions = kQuadPositions,
            .maximum_resident_triangle_indices = kQuadIndices,
            .maximum_resident_logical_bytes = kQuadLogicalBytes,
        });
    if (!created_host)
        return Fail("uv checker host creation failed", created_host.error());
    auto host = std::move(*created_host);
    const std::string driver(host.driver_name());
    if (driver != "direct3d12")
    {
        std::cout << "omega_sdl_gpu_mesh_smoke: UV CHECKER CASE SKIPPED (driver=" << driver
                  << " has no DXIL textured pipeline; the UV attribute is unverified here)\n";
        return 0;
    }

    std::array<std::byte, kCheckerBytes> checker_pixels{};
    for (std::uint32_t y = 0U; y < kCheckerExtent; ++y)
    {
        for (std::uint32_t x = 0U; x < kCheckerExtent; ++x)
        {
            const bool right = x >= kCheckerExtent / 2U;
            const bool lower = y >= kCheckerExtent / 2U;
            const std::uint8_t red = (!right && !lower) || (right && lower) ? 255U : 0U;
            const std::uint8_t green = (right && !lower) || (right && lower) ? 255U : 0U;
            const std::uint8_t blue = (!right && lower) || (right && lower) ? 255U : 0U;
            const std::size_t offset =
                (static_cast<std::size_t>(y) * kCheckerExtent + x) * 4U;
            checker_pixels[offset + 0U] = std::byte{red};
            checker_pixels[offset + 1U] = std::byte{green};
            checker_pixels[offset + 2U] = std::byte{blue};
            checker_pixels[offset + 3U] = std::byte{255U};
        }
    }
    auto checker_texture =
        host.UploadRgba8Texture(omega::runtime::Rgba8TextureUploadView{
            .width = kCheckerExtent,
            .height = kCheckerExtent,
            .pixels = checker_pixels,
        });
    if (!checker_texture)
        return Fail("uv checker texture upload failed", checker_texture.error());

    constexpr std::array<omega::asset::Float3IR, 4U> quad_positions{
        omega::asset::Float3IR{.x = -1.0F, .y = -1.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = 1.0F, .y = -1.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = -1.0F, .y = 1.0F, .z = 0.5F},
    };
    constexpr std::array<std::array<float, 2U>, 4U> quad_uvs{
        std::array<float, 2U>{{0.0F, 0.0F}},
        std::array<float, 2U>{{1.0F, 0.0F}},
        std::array<float, 2U>{{1.0F, 1.0F}},
        std::array<float, 2U>{{0.0F, 1.0F}},
    };
    constexpr std::array<std::uint32_t, 6U> quad_indices{0U, 1U, 2U, 0U, 2U, 3U};

    const std::array<std::array<float, 2U>, 2U> short_uvs{
        std::array<float, 2U>{{0.0F, 0.0F}},
        std::array<float, 2U>{{1.0F, 0.0F}},
    };
    auto mismatched = host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
        .positions = quad_positions,
        .triangle_indices = quad_indices,
        .uvs = short_uvs,
    });
    if (mismatched)
        return Fail("a uv count that does not match the position count was accepted");

    auto quad = host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
        .positions = quad_positions,
        .triangle_indices = quad_indices,
        .uvs = quad_uvs,
    });
    if (!quad)
        return Fail("uv quad upload failed", quad.error());
    const omega::app::GpuHostSnapshot after_quad = host.Snapshot();
    if (after_quad.meshes.resident_uvs != kQuadPositions ||
        after_quad.meshes.resident_logical_bytes != kQuadLogicalBytes ||
        after_quad.successful_mesh_upload_logical_bytes != kQuadLogicalBytes)
    {
        return Fail("uv quad residency did not charge the uv payload exactly");
    }

    const std::array quad_commands{
        omega::runtime::RenderMeshDrawCommand{
            .mesh = *quad,
            .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
            // Magenta flat fallback color (not one of the four checker swatches): if the textured
            // pipeline were bypassed, every pixel would classify as Other and fail.
            .color = {
                .red = 255U,
                .green = 0U,
                .blue = 255U,
                .alpha = 255U,
            },
            .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
            .texture = *checker_texture,
        },
    };
    auto packet_storage = std::make_unique<omega::runtime::RenderFramePacket>();
    omega::runtime::RenderFramePacket& packet = *packet_storage;
    packet.clear_color = omega::runtime::RenderClearColorRgba8{
        .red = 0U,
        .green = 0U,
        .blue = 0U,
        .alpha = 255U,
    };
    {
        auto quad_draw_list = omega::runtime::RenderMeshDrawList::Create(quad_commands);
        if (!quad_draw_list)
            return Fail("uv quad draw-list creation failed");
        packet.mesh_draw_list = *quad_draw_list;
    }
    auto readback =
        omega::app::detail::SdlGpuHostTestAccess::ReadbackMeshesForTesting(host, packet);
    if (!readback)
        return Fail("uv checker readback failed", readback.error());

    std::array<CheckerSwatch, 4U> quadrant{CheckerSwatch::Other, CheckerSwatch::Other,
        CheckerSwatch::Other, CheckerSwatch::Other};
    for (std::size_t index = 0U; index < readback->size(); ++index)
    {
        const std::size_t row = index / kCheckerExtent;
        const std::size_t column = index % kCheckerExtent;
        const std::size_t block =
            (row >= kCheckerExtent / 2U ? 2U : 0U) + (column >= kCheckerExtent / 2U ? 1U : 0U);
        const CheckerSwatch swatch = ClassifyCheckerPixel((*readback)[index]);
        if (swatch == CheckerSwatch::Other)
        {
            std::cerr << "omega_sdl_gpu_mesh_smoke: uv checker pixel (" << column << ',' << row
                      << ") is neither a checker color nor covered\n";
            return 1;
        }
        if (quadrant[block] == CheckerSwatch::Other)
            quadrant[block] = swatch;
        else if (quadrant[block] != swatch)
        {
            std::cerr << "omega_sdl_gpu_mesh_smoke: uv checker quadrant " << block
                      << " is not uniform (" << CheckerSwatchName(quadrant[block]) << " vs "
                      << CheckerSwatchName(swatch) << ")\n";
            return 1;
        }
    }
    for (std::size_t first = 0U; first < quadrant.size(); ++first)
    {
        for (std::size_t second = first + 1U; second < quadrant.size(); ++second)
        {
            if (quadrant[first] == quadrant[second])
            {
                std::cerr << "omega_sdl_gpu_mesh_smoke: uv checker quadrants " << first << " and "
                          << second << " both sampled " << CheckerSwatchName(quadrant[first])
                          << ": the per-vertex UVs did not address the texture\n";
                return 1;
            }
        }
    }

    auto released_quad = host.ReleaseRenderMesh(*quad);
    if (!released_quad)
        return Fail("uv quad release failed", released_quad.error());

    // Reuse the same mesh slot and texture. A constant nonzero UV must
    // deliberately sample one green swatch, never the red origin or flat tint.
    auto fixed_uvs = quad_uvs;
    fixed_uvs.fill({0.75F, 0.25F});
    auto fixed_quad = host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
        .positions = quad_positions,
        .triangle_indices = quad_indices,
        .uvs = fixed_uvs,
    });
    if (!fixed_quad)
        return Fail("constant UV upload failed", fixed_quad.error());
    auto fixed_commands = quad_commands;
    fixed_commands.front().mesh = *fixed_quad;
    auto fixed_draws = omega::runtime::RenderMeshDrawList::Create(fixed_commands);
    if (!fixed_draws)
        return Fail("constant UV draw-list creation failed");
    packet.mesh_draw_list = *fixed_draws;
    const auto fixed_pixels =
        omega::app::detail::SdlGpuHostTestAccess::ReadbackMeshesForTesting(host, packet);
    if (!fixed_pixels || !std::ranges::all_of(*fixed_pixels, [](const auto pixel) {
            return ClassifyCheckerPixel(pixel) == CheckerSwatch::Green;
        }))
        return Fail("constant UV did not sample the selected green swatch across the whole quad");
    if (!host.ReleaseRenderMesh(*fixed_quad))
        return Fail("constant UV quad release failed");
    auto released_checker = host.ReleaseTexture(*checker_texture);
    if (!released_checker)
        return Fail("uv checker texture release failed", released_checker.error());
    const omega::app::GpuHostSnapshot after_release = host.Snapshot();
    if (after_release.meshes.resident_uvs != 0U ||
        after_release.meshes.resident_logical_bytes != 0U ||
        after_release.meshes.resident_slots != 0U)
    {
        return Fail("uv quad release left residual mesh residency");
    }
    auto idle = host.WaitForIdle();
    if (!idle)
        return Fail("uv checker idle wait failed", idle.error());

    std::cout << "omega_sdl_gpu_mesh_smoke: uv checker passed driver=" << driver
              << " constant_uv=green quadrants=" << CheckerSwatchName(quadrant[0]) << ','
              << CheckerSwatchName(quadrant[1]) << ',' << CheckerSwatchName(quadrant[2]) << ','
              << CheckerSwatchName(quadrant[3]) << '\n';
    return 0;
}

// Synthetic explicit mip payloads, sampled through the existing textured DXIL pipeline.
// On the 8x8 readback target an 8x8 base with UV scales 1/2/4 requests LOD 0/1/2.
// Scale 16 requests LOD 4, beyond this deliberately partial chain's final LOD 2.
// Solid colors make addressing/filtering within a level irrelevant to the proof.
[[nodiscard]] int RunExplicitMipCase(const omega::app::SdlPlatformService& platform)
{
    constexpr std::size_t kBaseBytes = 8U * 8U * 4U;
    constexpr std::size_t kChainBytes = kBaseBytes + 4U * 4U * 4U + 2U * 2U * 4U;
    constexpr std::uint64_t kQuadBytes = 4U * 12U + 6U * 4U + 4U * 8U;
    auto created_host = omega::app::SdlGpuHost::Create(platform, false,
        omega::runtime::RenderTexturePoolConfig{
            .slot_capacity = 1U,
            .maximum_resident_logical_bytes = kChainBytes,
        },
        omega::runtime::RenderMeshPoolConfig{
            .slot_capacity = 1U,
            .maximum_resident_positions = 4U,
            .maximum_resident_triangle_indices = 6U,
            .maximum_resident_logical_bytes = kQuadBytes,
        });
    if (!created_host)
        return Fail("explicit mip host creation failed", created_host.error());
    auto host = std::move(*created_host);
    const std::string driver(host.driver_name());
    if (driver != "direct3d12")
    {
        std::cout << "omega_sdl_gpu_mesh_smoke: EXPLICIT MIP CASE SKIPPED (driver=" << driver
                  << " has no DXIL textured pipeline; mip sampling is unverified here)\n";
        return 0;
    }

    const auto solid_pixels = [](auto& pixels, const std::size_t channel) {
        for (std::size_t offset = 0U; offset < pixels.size(); offset += 4U)
        {
            pixels[offset + channel] = std::byte{255U};
            pixels[offset + 3U] = std::byte{255U};
        }
    };
    std::array<std::byte, kBaseBytes> red_pixels{};
    std::array<std::byte, kBaseBytes> green_base_pixels{};
    std::array<std::byte, 4U * 4U * 4U> green_pixels{};
    std::array<std::byte, 2U * 2U * 4U> blue_pixels{};
    solid_pixels(red_pixels, 0U);
    solid_pixels(green_base_pixels, 1U);
    solid_pixels(green_pixels, 1U);
    solid_pixels(blue_pixels, 2U);

    constexpr std::array<omega::asset::Float3IR, 4U> positions{
        omega::asset::Float3IR{.x = -1.0F, .y = -1.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = 1.0F, .y = -1.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = -1.0F, .y = 1.0F, .z = 0.5F},
    };
    constexpr std::array<std::uint32_t, 6U> indices{0U, 1U, 2U, 0U, 2U, 3U};
    auto packet_storage = std::make_unique<omega::runtime::RenderFramePacket>();
    auto& packet = *packet_storage;
    packet.clear_color = {.red = 0U, .green = 0U, .blue = 0U, .alpha = 255U};
    const auto check_sample = [&](const omega::runtime::RenderTextureHandle texture,
                                  const float scale, const CheckerSwatch expected) -> bool {
        const std::array uvs{
            std::array<float, 2U>{0.0F, 0.0F},
            std::array<float, 2U>{scale, 0.0F},
            std::array<float, 2U>{scale, scale},
            std::array<float, 2U>{0.0F, scale},
        };
        auto quad = host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
            .positions = positions,
            .triangle_indices = indices,
            .uvs = uvs,
        });
        if (!quad)
        {
            (void)Fail("explicit mip quad upload failed", quad.error());
            return false;
        }
        const std::array commands{
            omega::runtime::RenderMeshDrawCommand{
                .mesh = *quad,
                .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
                .color = {.red = 255U, .green = 0U, .blue = 255U, .alpha = 255U},
                .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
                .texture = texture,
            },
        };
        auto list = omega::runtime::RenderMeshDrawList::Create(commands);
        if (!list)
        {
            (void)Fail("explicit mip draw-list creation failed");
            return false;
        }
        packet.mesh_draw_list = *list;
        auto readback =
            omega::app::detail::SdlGpuHostTestAccess::ReadbackMeshesForTesting(host, packet);
        if (!readback)
        {
            (void)Fail("explicit mip readback failed", readback.error());
            return false;
        }
        for (std::size_t index = 0U; index < readback->size(); ++index)
        {
            const auto actual = ClassifyCheckerPixel((*readback)[index]);
            if (actual != expected)
            {
                std::cerr << "omega_sdl_gpu_mesh_smoke: explicit mip UV scale=" << scale
                          << " pixel=" << index << " expected=" << CheckerSwatchName(expected)
                          << " actual=" << CheckerSwatchName(actual) << '\n';
                return false;
            }
        }
        if (auto released = host.ReleaseRenderMesh(*quad); !released)
        {
            (void)Fail("explicit mip quad release failed", released.error());
            return false;
        }
        packet.mesh_draw_list = {};
        return true;
    };

    // Empty lower_levels keeps the original base-only upload/update behavior, including
    // minification beyond its sole level. Reuse the same slot for the multi-level resource.
    auto base = host.UploadRgba8Texture(omega::runtime::Rgba8TextureUploadView{
        .width = 8U, .height = 8U, .pixels = red_pixels,
    });
    if (!base)
        return Fail("base-only control upload failed", base.error());
    if (!check_sample(*base, 1.0F, CheckerSwatch::Red) ||
        !check_sample(*base, 16.0F, CheckerSwatch::Red))
        return 1;
    const omega::runtime::Rgba8TextureUploadView green_update{
        .width = 8U, .height = 8U, .pixels = green_base_pixels,
    };
    if (auto updated = host.UpdateRgba8Texture(*base, green_update); !updated)
        return Fail("base-only control update failed", updated.error());
    if (!check_sample(*base, 16.0F, CheckerSwatch::Green))
        return 1;
    if (auto released = host.ReleaseTexture(*base); !released)
        return Fail("base-only control release failed", released.error());

    const std::array lower_levels{
        omega::runtime::Rgba8TextureMipView{
            .width = 4U, .height = 4U, .pixels = green_pixels,
        },
        omega::runtime::Rgba8TextureMipView{
            .width = 2U, .height = 2U, .pixels = blue_pixels,
        },
    };
    auto mip_texture = host.UploadRgba8Texture(omega::runtime::Rgba8TextureUploadView{
        .width = 8U, .height = 8U, .pixels = red_pixels, .lower_levels = lower_levels,
    });
    if (!mip_texture)
        return Fail("explicit mip upload failed", mip_texture.error());
    const auto uploaded = host.Snapshot();
    if (uploaded.textures.resident_slots != 1U ||
        uploaded.textures.resident_logical_bytes != kChainBytes ||
        uploaded.successful_uploads != 2U ||
        uploaded.successful_upload_logical_bytes != kBaseBytes + kChainBytes ||
        uploaded.successful_updates != 1U)
        return Fail("explicit mip upload did not charge all levels exactly");

    // Even a valid base-sized replacement must reject a multi-level destination; otherwise
    // lower levels become stale. Check snapshot and subsequent pixels for non-mutation.
    if (host.UpdateRgba8Texture(*mip_texture, green_update))
        return Fail("a base-only update of a multi-level texture was accepted");
    if (host.Snapshot() != uploaded)
        return Fail("rejected multi-level texture update mutated GPU host state");
    if (!check_sample(*mip_texture, 1.0F, CheckerSwatch::Red) ||
        !check_sample(*mip_texture, 2.0F, CheckerSwatch::Green) ||
        !check_sample(*mip_texture, 4.0F, CheckerSwatch::Blue) ||
        !check_sample(*mip_texture, 16.0F, CheckerSwatch::Blue))
        return 1;

    if (auto released = host.ReleaseTexture(*mip_texture); !released)
        return Fail("explicit mip texture release failed", released.error());
    if (auto idle = host.WaitForIdle(); !idle)
        return Fail("explicit mip idle wait failed", idle.error());
    const auto final = host.Snapshot();
    if (!TexturePoolIsEmpty(final.textures) || !MeshPoolIsEmpty(final.meshes))
        return Fail("explicit mip proof left residual texture or mesh residency");
    std::cout << "omega_sdl_gpu_mesh_smoke: explicit mips passed driver=" << driver
              << " lod0=red lod1=green lod2=blue lod4=blue base_only=passed update=passed\n";
    return 0;
}

// Per-vertex RGB lighting/tint color (slot 3) readback proof.
//
// Uploads a white-default textured quad (empty vertex_colors) alongside a dim textured quad
// ({0.25, 0.25, 0.25} per vertex) against a solid white texture, verifies mismatched/non-finite
// vertex_colors rejection, confirms modulated luminance is ~1/4 of the white-default quad both
// individually and when both quads share one pass, and proves zero-leak release.
[[nodiscard]] int RunVertexColorModulationCase(const omega::app::SdlPlatformService& platform)
{
    constexpr std::uint32_t kTextureExtent = 8U;
    constexpr std::size_t kTextureBytes =
        static_cast<std::size_t>(kTextureExtent) * kTextureExtent * 4U;
    constexpr std::uint64_t kQuadPositions = 4U;
    constexpr std::uint64_t kQuadIndices = 6U;
    // Empty vertex_colors: positions*12 + indices*4 + uvs*8 = 104B.
    constexpr std::uint64_t kWhiteQuadLogicalBytes = 4U * 12U + 6U * 4U + 4U * 8U;
    // Explicit vertex_colors: + vertex_colors*12 = 152B.
    constexpr std::uint64_t kDimQuadLogicalBytes = kWhiteQuadLogicalBytes + 4U * 12U;
    static_assert(kWhiteQuadLogicalBytes == 104U);
    static_assert(kDimQuadLogicalBytes == 152U);

    auto created_host = omega::app::SdlGpuHost::Create(platform, false,
        omega::runtime::RenderTexturePoolConfig{
            .slot_capacity = 1U,
            .maximum_resident_logical_bytes = kTextureBytes,
        },
        omega::runtime::RenderMeshPoolConfig{
            .slot_capacity = 2U,
            .maximum_resident_positions = 2U * kQuadPositions,
            .maximum_resident_triangle_indices = 2U * kQuadIndices,
            .maximum_resident_logical_bytes = kWhiteQuadLogicalBytes + kDimQuadLogicalBytes,
        });
    if (!created_host)
        return Fail("vertex color host creation failed", created_host.error());
    auto host = std::move(*created_host);
    const std::string driver(host.driver_name());
    if (driver != "direct3d12")
    {
        std::cout << "omega_sdl_gpu_mesh_smoke: VERTEX COLOR CASE SKIPPED (driver=" << driver
                  << " has no DXIL textured pipeline; slot-3 vertex color is unverified here)\n";
        return 0;
    }

    std::array<std::byte, kTextureBytes> white_pixels{};
    white_pixels.fill(std::byte{255U});
    auto white_texture =
        host.UploadRgba8Texture(omega::runtime::Rgba8TextureUploadView{
            .width = kTextureExtent,
            .height = kTextureExtent,
            .pixels = white_pixels,
        });
    if (!white_texture)
        return Fail("vertex color white texture upload failed", white_texture.error());

    constexpr std::array<omega::asset::Float3IR, 4U> quad_positions{
        omega::asset::Float3IR{.x = -1.0F, .y = -1.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = 1.0F, .y = -1.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = -1.0F, .y = 1.0F, .z = 0.5F},
    };
    constexpr std::array<std::array<float, 2U>, 4U> quad_uvs{
        std::array<float, 2U>{{0.0F, 0.0F}},
        std::array<float, 2U>{{1.0F, 0.0F}},
        std::array<float, 2U>{{1.0F, 1.0F}},
        std::array<float, 2U>{{0.0F, 1.0F}},
    };
    constexpr std::array<std::uint32_t, 6U> quad_indices{0U, 1U, 2U, 0U, 2U, 3U};
    constexpr std::array<omega::asset::Float3IR, 4U> dim_colors{
        omega::asset::Float3IR{.x = 0.25F, .y = 0.25F, .z = 0.25F},
        omega::asset::Float3IR{.x = 0.25F, .y = 0.25F, .z = 0.25F},
        omega::asset::Float3IR{.x = 0.25F, .y = 0.25F, .z = 0.25F},
        omega::asset::Float3IR{.x = 0.25F, .y = 0.25F, .z = 0.25F},
    };

    // Reject mismatched vertex_colors count and non-finite components without mutating residency.
    const omega::app::GpuHostSnapshot before_rejections = host.Snapshot();
    if (host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
            .positions = quad_positions,
            .triangle_indices = quad_indices,
            .uvs = quad_uvs,
        }, omega::app::TexturedMeshLighting::VertexOnly))
        return Fail("vertex-only mesh without a color stream was accepted");
    constexpr std::array<omega::asset::Float3IR, 2U> short_colors{
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 1.0F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 1.0F},
    };
    if (host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
            .positions = quad_positions,
            .triangle_indices = quad_indices,
            .uvs = quad_uvs,
            .vertex_colors = short_colors,
        }))
    {
        return Fail("mismatched vertex_colors length was accepted");
    }
    auto nan_colors = dim_colors;
    nan_colors[1].y = std::numeric_limits<float>::quiet_NaN();
    if (host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
            .positions = quad_positions,
            .triangle_indices = quad_indices,
            .uvs = quad_uvs,
            .vertex_colors = nan_colors,
        }))
    {
        return Fail("NaN vertex_colors component was accepted");
    }
    auto inf_colors = dim_colors;
    inf_colors[3].z = std::numeric_limits<float>::infinity();
    if (host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
            .positions = quad_positions,
            .triangle_indices = quad_indices,
            .uvs = quad_uvs,
            .vertex_colors = inf_colors,
        }))
    {
        return Fail("infinite vertex_colors component was accepted");
    }
    if (host.Snapshot() != before_rejections)
        return Fail("rejected vertex_colors uploads mutated GPU host residency");

    auto white_quad = host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
        .positions = quad_positions,
        .triangle_indices = quad_indices,
        .uvs = quad_uvs,
    });
    if (!white_quad)
        return Fail("white-default textured quad upload failed", white_quad.error());
    auto dim_quad = host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
        .positions = quad_positions,
        .triangle_indices = quad_indices,
        .uvs = quad_uvs,
        .vertex_colors = dim_colors,
    });
    if (!dim_quad)
        return Fail("dim vertex-color textured quad upload failed", dim_quad.error());

    const omega::app::GpuHostSnapshot after_uploads = host.Snapshot();
    if (after_uploads.meshes.resident_slots != 2U ||
        after_uploads.meshes.resident_logical_bytes !=
            kWhiteQuadLogicalBytes + kDimQuadLogicalBytes ||
        after_uploads.successful_mesh_upload_logical_bytes !=
            kWhiteQuadLogicalBytes + kDimQuadLogicalBytes)
    {
        return Fail("vertex-color quad residency did not account exact logical bytes");
    }

    auto packet_storage = std::make_unique<omega::runtime::RenderFramePacket>();
    omega::runtime::RenderFramePacket& packet = *packet_storage;
    packet.clear_color = omega::runtime::RenderClearColorRgba8{
        .red = 0U,
        .green = 0U,
        .blue = 0U,
        .alpha = 255U,
    };

    const auto assign_mesh_list = [](omega::runtime::RenderMeshDrawList& target,
                                      const std::span<const omega::runtime::RenderMeshDrawCommand> cmds) {
        auto list = omega::runtime::RenderMeshDrawList::Create(cmds);
        if (!list)
            return false;
        target = *list;
        return true;
    };

    const auto readback_single = [&](const omega::runtime::RenderMeshHandle mesh)
    {
        const std::array cmds{
            omega::runtime::RenderMeshDrawCommand{
                .mesh = mesh,
                .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
                .color = {.red = 255U, .green = 0U, .blue = 255U, .alpha = 255U},
                .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
                .texture = *white_texture,
            },
        };
        if (!assign_mesh_list(packet.mesh_draw_list, cmds))
        {
            return std::expected<std::array<omega::runtime::RenderClearColorRgba8, 64U>,
                std::string>(std::unexpected(std::string("vertex-color draw-list creation failed")));
        }
        return omega::app::detail::SdlGpuHostTestAccess::ReadbackMeshesForTesting(host, packet);
    };

    auto white_readback = readback_single(*white_quad);
    if (!white_readback)
        return Fail("white-default textured quad readback failed", white_readback.error());
    auto dim_readback = readback_single(*dim_quad);
    if (!dim_readback)
        return Fail("dim vertex-color textured quad readback failed", dim_readback.error());

    for (std::size_t index = 0U; index < white_readback->size(); ++index)
    {
        const auto wp = (*white_readback)[index];
        const auto dp = (*dim_readback)[index];
        if (wp.alpha != 255U || dp.alpha != 255U)
            return Fail("vertex-color textured readback produced non-opaque alpha");
        const int w_lum = static_cast<int>(wp.red) + static_cast<int>(wp.green) +
                          static_cast<int>(wp.blue);
        const int d_lum = static_cast<int>(dp.red) + static_cast<int>(dp.green) +
                          static_cast<int>(dp.blue);
        if (wp.red < 120U || wp.green < 120U || wp.blue < 120U ||
            dp.red < 20U || dp.green < 20U || dp.blue < 20U ||
            d_lum * 3 > w_lum || d_lum * 5 < w_lum)
        {
            return Fail("dim vertex_colors quad did not modulate luminance to ~25% of white");
        }
    }

    // Draw both quads in one pass (left half white-default, right half dim vertex_colors) to prove
    // per-draw slot-3 vertex buffer binding switches cleanly within one render pass.
    constexpr omega::asset::Matrix4x4IR kLeftHalf{
        .row_major = {
            0.5F, 0.0F, 0.0F, -0.5F,
            0.0F, 1.0F, 0.0F, 0.0F,
            0.0F, 0.0F, 1.0F, 0.0F,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
    constexpr omega::asset::Matrix4x4IR kRightHalf{
        .row_major = {
            0.5F, 0.0F, 0.0F, 0.5F,
            0.0F, 1.0F, 0.0F, 0.0F,
            0.0F, 0.0F, 1.0F, 0.0F,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
    const std::array split_cmds{
        omega::runtime::RenderMeshDrawCommand{
            .mesh = *white_quad,
            .object_to_clip = kLeftHalf,
            .color = {.red = 255U, .green = 0U, .blue = 255U, .alpha = 255U},
            .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
            .texture = *white_texture,
        },
        omega::runtime::RenderMeshDrawCommand{
            .mesh = *dim_quad,
            .object_to_clip = kRightHalf,
            .color = {.red = 255U, .green = 0U, .blue = 255U, .alpha = 255U},
            .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
            .texture = *white_texture,
        },
    };
    if (!assign_mesh_list(packet.mesh_draw_list, split_cmds))
        return Fail("split vertex-color draw-list creation failed");
    auto split_readback =
        omega::app::detail::SdlGpuHostTestAccess::ReadbackMeshesForTesting(host, packet);
    if (!split_readback)
        return Fail("split vertex-color readback failed", split_readback.error());
    for (std::size_t row = 0U; row < kTextureExtent; ++row)
    {
        const auto left_px = (*split_readback)[row * kTextureExtent + 1U];
        const auto right_px = (*split_readback)[row * kTextureExtent + 6U];
        const int left_lum = static_cast<int>(left_px.red) + static_cast<int>(left_px.green) +
                             static_cast<int>(left_px.blue);
        const int right_lum = static_cast<int>(right_px.red) + static_cast<int>(right_px.green) +
                              static_cast<int>(right_px.blue);
        if (right_lum < 60 || right_lum * 3 > left_lum || right_lum * 5 < left_lum)
            return Fail("simultaneous white/dim textured quads did not switch slot-3 colors");
    }

    if (auto released = host.ReleaseRenderMesh(*white_quad); !released)
        return Fail("white-default quad release failed", released.error());
    if (auto released = host.ReleaseRenderMesh(*dim_quad); !released)
        return Fail("dim vertex-color quad release failed", released.error());

    // Reuse the slots. Vertex-only lighting must retain the exact RGB
    // modulation, then switch back to the directional light in the same pass.
    std::array<omega::asset::Float3IR, 4U> baked_colors{};
    // Use exact byte targets. A green value of 0.5 sits on the 127/128
    // quantization boundary and can round either way after interpolation.
    baked_colors.fill({64.0F / 255.0F, 128.0F / 255.0F, 191.0F / 255.0F});
    const omega::runtime::RenderMeshUploadView shaded_view{
        .positions = quad_positions, .triangle_indices = quad_indices,
        .uvs = quad_uvs, .vertex_colors = baked_colors,
    };
    const auto prelit = host.UploadRenderMesh(shaded_view, omega::app::TexturedMeshLighting::VertexOnly);
    const auto ordinary = host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
        .positions = quad_positions, .triangle_indices = quad_indices, .uvs = quad_uvs,
    });
    if (!prelit || !ordinary)
        return Fail("mixed vertex lighting upload failed");
    auto mixed = split_cmds;
    mixed[0].mesh = *prelit;
    mixed[1].mesh = *ordinary;
    if (!assign_mesh_list(packet.mesh_draw_list, mixed))
        return Fail("mixed vertex lighting draw-list creation failed");
    auto shaded = omega::app::detail::SdlGpuHostTestAccess::ReadbackMeshesForTesting(host, packet);
    if (!shaded)
        return Fail("mixed vertex lighting readback failed", shaded.error());
    for (std::size_t i = 0U; i < shaded->size(); ++i)
    {
        const auto px = (*shaded)[i];
        if (i % kTextureExtent < kTextureExtent / 2U)
        {
            if (px.red != 64U || px.green != 128U || px.blue != 191U || px.alpha != 255U)
            {
                std::cerr << "prelit readback pixel " << i << " rgba "
                          << static_cast<unsigned>(px.red) << ' ' << static_cast<unsigned>(px.green)
                          << ' ' << static_cast<unsigned>(px.blue) << ' '
                          << static_cast<unsigned>(px.alpha) << '\n';
                return Fail("prelit mesh received a second light or lost its RGB tint");
            }
        }
        else if (px != (*white_readback)[i])
            return Fail("prelit mesh changed a later diagnostic draw");
    }
    if (!host.ReleaseRenderMesh(*prelit) || !host.ReleaseRenderMesh(*ordinary))
        return Fail("mixed vertex lighting release failed");
    const auto reused = host.UploadRenderMesh(shaded_view);
    if (!reused)
        return Fail("reused lighting slot upload failed");
    auto relit = readback_single(*reused);
    if (!relit || (*relit)[0].red != (*dim_readback)[0].red)
        return Fail("vertex-only lighting leaked across mesh generations");
    if (!host.ReleaseRenderMesh(*reused))
        return Fail("reused lighting slot release failed");
    if (auto released = host.ReleaseTexture(*white_texture); !released)
        return Fail("vertex-color white texture release failed", released.error());

    const omega::app::GpuHostSnapshot after_release = host.Snapshot();
    if (after_release.meshes.free_slots != 2U || after_release.meshes.resident_slots != 0U ||
        after_release.meshes.reserved_slots != 0U || after_release.meshes.resident_positions != 0U ||
        after_release.meshes.resident_triangle_indices != 0U ||
        after_release.meshes.resident_uvs != 0U ||
        after_release.meshes.resident_logical_bytes != 0U ||
        after_release.successful_mesh_releases != 5U ||
        !TexturePoolIsEmpty(after_release.textures))
    {
        return Fail("vertex-color teardown left residual GPU residency");
    }
    if (auto idle = host.WaitForIdle(); !idle)
        return Fail("vertex-color idle wait failed", idle.error());

    std::cout << "omega_sdl_gpu_mesh_smoke: vertex color modulation passed driver=" << driver
              << " white_r=" << static_cast<unsigned>((*white_readback)[0].red)
              << " dim_r=" << static_cast<unsigned>((*dim_readback)[0].red) << '\n';
    return 0;
}

// Alpha-cutout discard (clip(albedo.a - 0.25f)) and depth-write suppression readback proof.
//
// Submits two full-screen quads in NEAR-FIRST order (near cutout textured quad at z = 0.2F, then
// far opaque flat green quad at z = 0.7F). Left-half texels below the 0.25 alpha threshold must
// discard both color and depth writes so the far green quad shows through, while right-half texels
// above 0.25 must write depth and occlude the far green quad with shaded red.
[[nodiscard]] int RunAlphaCutoutRevealCase(const omega::app::SdlPlatformService& platform)
{
    constexpr std::uint32_t kTextureExtent = 8U;
    constexpr std::size_t kTextureBytes =
        static_cast<std::size_t>(kTextureExtent) * kTextureExtent * 4U;
    constexpr std::uint64_t kQuadPositions = 4U;
    constexpr std::uint64_t kQuadIndices = 6U;
    // Near textured quad: positions*12 + indices*4 + uvs*8 = 104B.
    constexpr std::uint64_t kNearQuadLogicalBytes = 4U * 12U + 6U * 4U + 4U * 8U;
    // Far flat green quad: positions*12 + indices*4 = 72B.
    constexpr std::uint64_t kFarQuadLogicalBytes = 4U * 12U + 6U * 4U;
    static_assert(kNearQuadLogicalBytes == 104U);
    static_assert(kFarQuadLogicalBytes == 72U);

    auto created_host = omega::app::SdlGpuHost::Create(platform, false,
        omega::runtime::RenderTexturePoolConfig{
            .slot_capacity = 2U,
            .maximum_resident_logical_bytes = 2U * kTextureBytes,
        },
        omega::runtime::RenderMeshPoolConfig{
            .slot_capacity = 2U,
            .maximum_resident_positions = 2U * kQuadPositions,
            .maximum_resident_triangle_indices = 2U * kQuadIndices,
            .maximum_resident_logical_bytes = kNearQuadLogicalBytes + kFarQuadLogicalBytes,
        });
    if (!created_host)
        return Fail("alpha cutout host creation failed", created_host.error());
    auto host = std::move(*created_host);
    const std::string driver(host.driver_name());
    if (driver != "direct3d12")
    {
        std::cout << "omega_sdl_gpu_mesh_smoke: ALPHA CUTOUT CASE SKIPPED (driver=" << driver
                  << " has no DXIL textured pipeline; alpha cutout is unverified here)\n";
        return 0;
    }

    const auto make_split_pixels = [](const std::uint8_t left_red, const std::uint8_t left_green,
                                       const std::uint8_t left_blue, const std::uint8_t left_alpha,
                                       const std::uint8_t right_red, const std::uint8_t right_green,
                                       const std::uint8_t right_blue,
                                       const std::uint8_t right_alpha)
    {
        std::array<std::byte, kTextureBytes> pixels{};
        for (std::uint32_t y = 0U; y < kTextureExtent; ++y)
        {
            for (std::uint32_t x = 0U; x < kTextureExtent; ++x)
            {
                const bool right_half = x >= kTextureExtent / 2U;
                const std::size_t offset =
                    (static_cast<std::size_t>(y) * kTextureExtent + x) * 4U;
                pixels[offset + 0U] = std::byte{right_half ? right_red : left_red};
                pixels[offset + 1U] = std::byte{right_half ? right_green : left_green};
                pixels[offset + 2U] = std::byte{right_half ? right_blue : left_blue};
                pixels[offset + 3U] = std::byte{right_half ? right_alpha : left_alpha};
            }
        }
        return pixels;
    };

    // Binary cutout texture: left (0,0,0,0) discards, right (255,0,0,255) renders red.
    const auto cutout_pixels = make_split_pixels(0U, 0U, 0U, 0U, 255U, 0U, 0U, 255U);
    auto cutout_texture = host.UploadRgba8Texture(omega::runtime::Rgba8TextureUploadView{
        .width = kTextureExtent,
        .height = kTextureExtent,
        .pixels = cutout_pixels,
    });
    if (!cutout_texture)
        return Fail("alpha cutout texture upload failed", cutout_texture.error());

    // Threshold-boundary texture: left alpha=60 (60/255 ~= 0.235 < 0.25) must discard even with
    // full red RGB; right alpha=72 (72/255 ~= 0.282 > 0.25) must pass clip and occlude in red.
    const auto threshold_pixels = make_split_pixels(255U, 0U, 0U, 60U, 255U, 0U, 0U, 72U);
    auto threshold_texture = host.UploadRgba8Texture(omega::runtime::Rgba8TextureUploadView{
        .width = kTextureExtent,
        .height = kTextureExtent,
        .pixels = threshold_pixels,
    });
    if (!threshold_texture)
        return Fail("alpha threshold texture upload failed", threshold_texture.error());

    constexpr std::array<omega::asset::Float3IR, 4U> near_positions{
        omega::asset::Float3IR{.x = -1.0F, .y = -1.0F, .z = 0.2F},
        omega::asset::Float3IR{.x = 1.0F, .y = -1.0F, .z = 0.2F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 0.2F},
        omega::asset::Float3IR{.x = -1.0F, .y = 1.0F, .z = 0.2F},
    };
    constexpr std::array<omega::asset::Float3IR, 4U> far_positions{
        omega::asset::Float3IR{.x = -1.0F, .y = -1.0F, .z = 0.7F},
        omega::asset::Float3IR{.x = 1.0F, .y = -1.0F, .z = 0.7F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 0.7F},
        omega::asset::Float3IR{.x = -1.0F, .y = 1.0F, .z = 0.7F},
    };
    constexpr std::array<std::array<float, 2U>, 4U> quad_uvs{
        std::array<float, 2U>{{0.0F, 0.0F}},
        std::array<float, 2U>{{1.0F, 0.0F}},
        std::array<float, 2U>{{1.0F, 1.0F}},
        std::array<float, 2U>{{0.0F, 1.0F}},
    };
    constexpr std::array<std::uint32_t, 6U> quad_indices{0U, 1U, 2U, 0U, 2U, 3U};

    auto near_quad = host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
        .positions = near_positions,
        .triangle_indices = quad_indices,
        .uvs = quad_uvs,
    });
    if (!near_quad)
        return Fail("alpha cutout near quad upload failed", near_quad.error());

    auto far_quad = host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
        .positions = far_positions,
        .triangle_indices = quad_indices,
    });
    if (!far_quad)
        return Fail("alpha cutout far quad upload failed", far_quad.error());

    auto packet_storage = std::make_unique<omega::runtime::RenderFramePacket>();
    omega::runtime::RenderFramePacket& packet = *packet_storage;
    packet.clear_color = omega::runtime::RenderClearColorRgba8{
        .red = 0U,
        .green = 0U,
        .blue = 0U,
        .alpha = 255U,
    };

    const auto assign_mesh_list =
        [](omega::runtime::RenderMeshDrawList& target,
            const std::span<const omega::runtime::RenderMeshDrawCommand> cmds)
    {
        auto list = omega::runtime::RenderMeshDrawList::Create(cmds);
        if (!list)
            return false;
        target = *list;
        return true;
    };

    constexpr std::array<std::size_t, 2U> kLeftCols{1U, 2U};
    constexpr std::array<std::size_t, 2U> kRightCols{5U, 6U};

    const auto verify_cutout_pass =
        [&](const omega::runtime::RenderTextureHandle near_texture,
            const std::string_view case_label) -> int
    {
        // Submit near cutout quad FIRST, far opaque green quad SECOND.
        const std::array cmds{
            omega::runtime::RenderMeshDrawCommand{
                .mesh = *near_quad,
                .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
                .color = {.red = 255U, .green = 0U, .blue = 255U, .alpha = 255U},
                .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
                .texture = near_texture,
            },
            omega::runtime::RenderMeshDrawCommand{
                .mesh = *far_quad,
                .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
                .color = {.red = 0U, .green = 255U, .blue = 0U, .alpha = 255U},
                .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
            },
        };
        if (!assign_mesh_list(packet.mesh_draw_list, cmds))
            return Fail("alpha cutout draw-list creation failed", std::string(case_label));
        const omega::app::GpuHostSnapshot before_readback = host.Snapshot();
        auto readback =
            omega::app::detail::SdlGpuHostTestAccess::ReadbackMeshesForTesting(host, packet);
        if (!readback)
            return Fail("alpha cutout readback failed", readback.error());
        if (host.Snapshot() != before_readback)
            return Fail("alpha cutout readback mutated production counters or residency");

        // Sample interior block centers (columns 1..2 on left, 5..6 on right) so bilinear
        // filtering has zero bleed across the u=0.5 seam or repeat wraparound at u=0/1.
        for (std::size_t row = 0U; row < kTextureExtent; ++row)
        {
            for (const std::size_t left_col : kLeftCols)
            {
                const auto left_px = (*readback)[row * kTextureExtent + left_col];
                const int red = static_cast<int>(left_px.red);
                const int green = static_cast<int>(left_px.green);
                if (green <= 100 || green <= red * 2 || left_px.alpha != 255U)
                {
                    return Fail(
                        "cutout left half did not discard color/depth to reveal far green quad",
                        std::string(case_label));
                }
            }
            for (const std::size_t right_col : kRightCols)
            {
                const auto right_px = (*readback)[row * kTextureExtent + right_col];
                const int red = static_cast<int>(right_px.red);
                const int green = static_cast<int>(right_px.green);
                if (red <= 100 || red <= green * 2 || right_px.alpha != 255U)
                {
                    return Fail(
                        "opaque right half did not render red and occlude far green quad",
                        std::string(case_label));
                }
            }
        }
        return 0;
    };

    if (const int binary_result = verify_cutout_pass(*cutout_texture, "alpha=0/255");
        binary_result != 0)
    {
        return binary_result;
    }
    if (const int threshold_result = verify_cutout_pass(*threshold_texture, "alpha=60/72");
        threshold_result != 0)
    {
        return threshold_result;
    }

    if (auto released = host.ReleaseRenderMesh(*near_quad); !released)
        return Fail("alpha cutout near quad release failed", released.error());
    if (auto released = host.ReleaseRenderMesh(*far_quad); !released)
        return Fail("alpha cutout far quad release failed", released.error());
    if (auto released = host.ReleaseTexture(*cutout_texture); !released)
        return Fail("alpha cutout texture release failed", released.error());
    if (auto released = host.ReleaseTexture(*threshold_texture); !released)
        return Fail("alpha threshold texture release failed", released.error());

    const omega::app::GpuHostSnapshot after_release = host.Snapshot();
    if (after_release.meshes.free_slots != 2U || after_release.meshes.resident_slots != 0U ||
        after_release.meshes.reserved_slots != 0U || after_release.meshes.retired_slots != 0U ||
        after_release.meshes.resident_positions != 0U ||
        after_release.meshes.resident_triangle_indices != 0U ||
        after_release.meshes.resident_uvs != 0U ||
        after_release.meshes.resident_logical_bytes != 0U ||
        after_release.successful_mesh_releases != 2U ||
        after_release.textures.free_slots != 2U || after_release.textures.resident_slots != 0U ||
        after_release.textures.reserved_slots != 0U ||
        after_release.textures.retired_slots != 0U ||
        after_release.textures.resident_logical_bytes != 0U ||
        after_release.successful_releases != 2U)
    {
        return Fail("alpha cutout teardown left residual GPU residency");
    }
    if (auto idle = host.WaitForIdle(); !idle)
        return Fail("alpha cutout idle wait failed", idle.error());

    std::cout << "omega_sdl_gpu_mesh_smoke: alpha cutout reveal passed driver=" << driver << '\n';
    return 0;
}

// Reuse the fog case's resident z=0 textured quad and unfogged perspective
// control. W=z+10 is constant across this quad but varies with object depth:
// a center at z=+1/8 is behind it, while z=-1/8 is in front of it.
[[nodiscard]] int RunNearForegroundFadeReadbacks(omega::app::SdlGpuHost& host,
    omega::runtime::RenderFramePacket& packet,
    const omega::asset::Matrix4x4IR& transform,
    const omega::runtime::RenderMeshHandle mesh,
    const omega::runtime::RenderTextureHandle texture,
    const std::array<omega::runtime::RenderClearColorRgba8, 64U>& baseline)
{
    auto projection = transform;
    const auto readback = [&](const omega::runtime::RenderMeshCutoutFade fade)
        -> std::expected<std::array<omega::runtime::RenderClearColorRgba8, 64U>, std::string>
    {
        const std::array commands{
            omega::runtime::RenderMeshDrawCommand{
                .mesh = mesh,
                .object_to_clip = projection,
                .color = {.red = 255U, .green = 0U, .blue = 255U, .alpha = 255U},
                .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
                .texture = texture,
                .cutout_fade = fade,
            },
        };
        // Assign directly into the heap-owned packet; another capacity-sized
        // draw list temporary can exhaust the MSVC Debug stack.
        if (!packet.mesh_draw_list.Assign(commands))
            return std::unexpected(std::string("foreground fade draw-list assignment failed"));
        const auto before = host.Snapshot();
        auto result =
            omega::app::detail::SdlGpuHostTestAccess::ReadbackMeshesForTesting(host, packet);
        if (result && host.Snapshot() != before)
            return std::unexpected(std::string("foreground fade readback mutated production state"));
        return result;
    };

    constexpr omega::runtime::RenderMeshCutoutFade kForegroundFade{
        .center = {.x = 0.0F, .y = 0.0F, .z = 0.125F}, .radius = 0.8F,
    };
    auto faded = readback(kForegroundFade);
    if (!faded)
        return Fail("foreground fade enabled readback failed", faded.error());
    // At 8x8 pixel centers the four innermost samples are (+/-1/8,+/-1/8,0),
    // distance sqrt(3)/8 < radius/2 from the center. The 28 outermost samples
    // have |x| or |y| = 7/8 > radius. These assertions avoid feather/dither
    // thresholds and triangle edges; clear color proves actual pixel discard.
    for (std::size_t y = 0U; y < 8U; ++y)
    {
        for (std::size_t x = 0U; x < 8U; ++x)
        {
            const std::size_t index = y * 8U + x;
            if ((x == 3U || x == 4U) && (y == 3U || y == 4U) &&
                (*faded)[index] != packet.clear_color)
                return Fail("foreground fade inner pixels did not expose the clear color");
            if ((x == 0U || x == 7U || y == 0U || y == 7U) &&
                (*faded)[index] != baseline[index])
                return Fail("foreground fade changed pixels outside its sphere");
        }
    }

    // These four samples have the same object-space distance in the feather.
    // Ordered coverage must leave a stable mixture of holes and solid texels.
    unsigned clear_samples = 0U;
    for (const auto index : {18U, 21U, 42U, 45U})
    {
        if ((*faded)[index] == packet.clear_color)
            ++clear_samples;
        else if ((*faded)[index] != baseline[index])
            return Fail("foreground fade blended a surviving texel");
    }
    const auto repeat = readback(kForegroundFade);
    if (!repeat || *repeat != *faded || clear_samples == 0U || clear_samples == 4U)
        return Fail("foreground fade did not produce stable partial coverage");

    const std::array unaffected_fades{
        // Disable immediately after the active draw to catch stale fade uniforms.
        omega::runtime::RenderMeshCutoutFade{
            .center = kForegroundFade.center, .radius = 0.0F},
        omega::runtime::RenderMeshCutoutFade{},
        // Geometry behind the center and geometry at exactly its depth stay opaque.
        omega::runtime::RenderMeshCutoutFade{
            .center = {.x = 0.0F, .y = 0.0F, .z = -0.125F}, .radius = 0.8F},
        omega::runtime::RenderMeshCutoutFade{
            .center = {.x = 0.0F, .y = 0.0F, .z = 0.0F}, .radius = 0.8F},
        omega::runtime::RenderMeshCutoutFade{
            .center = {.x = 3.0F, .y = 0.0F, .z = 0.125F}, .radius = 0.8F},
    };
    constexpr std::array<std::string_view, 5U> phases{
        "radius-zero", "default-restored", "behind", "equal-depth", "outside"};
    for (std::size_t index = 0U; index < unaffected_fades.size(); ++index)
    {
        auto unchanged = readback(unaffected_fades[index]);
        if (!unchanged)
            return Fail("foreground fade control readback failed", unchanged.error());
        if (*unchanged != baseline)
        {
            std::cerr << "omega_sdl_gpu_mesh_smoke: foreground fade " << phases[index]
                      << " control changed default-disabled pixels\n";
            return 1;
        }
    }
    // Shear view depth by x, so w = z + 10 + x crosses the focus depth
    // within the quad. Inner samples stay well inside the fade sphere.
    projection.row_major[8U] = projection.row_major[10U];
    projection.row_major[12U] = 1.0F;
    const auto sloped_control = readback({});
    const auto sloped = readback({.center = {}, .radius = 1.0F});
    if (!sloped || !sloped_control)
        return Fail("sloped foreground fade readback failed");
    for (const auto row : {3U, 4U})
    {
        const auto left = row * 8U + 3U;
        const auto right = left + 1U;
        if ((*sloped_control)[left] == packet.clear_color ||
            (*sloped_control)[right] == packet.clear_color ||
            (*sloped)[left] != packet.clear_color ||
            (*sloped)[right] != (*sloped_control)[right])
            return Fail("sloped foreground fade failed the per-pixel depth boundary");
    }
    std::cout << "omega_sdl_gpu_mesh_smoke: foreground cutout fade passed driver=direct3d12"
                 " sloped=passed feather=passed"
                 " inner=4 exterior=28 behind=passed equal_depth=passed outside=passed"
                 " radius_zero=passed default_restored=passed\n";
    return 0;
}

// Atmospheric depth fog readback proof.
//
// Renders the same bright white textured quad under three transforms against a solid white 8x8
// texture:
// 1. Ortho/clip-space control (clip_w = 1.0 -> view_z = 1.0, fog_factor = 0.0).
// 2. Near perspective depth (clip_w = 10.0 < 95.0 -> fog_factor = 0.0).
// 3. Far perspective depth (clip_w = 320.0 in [95.0, 360.0] -> fog_factor ~= 0.5519).
//
// Proves near perspective geometry preserves exact un-fogged luminance while distant perspective
// geometry attenuates and shifts toward the diagnostic dark-navy clear color (12, 16, 24).
[[nodiscard]] int RunAtmosphericDepthFogCase(const omega::app::SdlPlatformService& platform)
{
    constexpr std::uint32_t kTextureExtent = 8U;
    constexpr std::size_t kTextureBytes =
        static_cast<std::size_t>(kTextureExtent) * kTextureExtent * 4U;
    constexpr std::uint64_t kQuadPositions = 4U;
    constexpr std::uint64_t kQuadIndices = 6U;
    // positions*12 + indices*4 + uvs*8 = 104B.
    constexpr std::uint64_t kQuadLogicalBytes = 4U * 12U + 6U * 4U + 4U * 8U;
    static_assert(kQuadLogicalBytes == 104U);

    auto created_host = omega::app::SdlGpuHost::Create(platform, false,
        omega::runtime::RenderTexturePoolConfig{
            .slot_capacity = 1U,
            .maximum_resident_logical_bytes = kTextureBytes,
        },
        omega::runtime::RenderMeshPoolConfig{
            .slot_capacity = 1U,
            .maximum_resident_positions = kQuadPositions,
            .maximum_resident_triangle_indices = kQuadIndices,
            .maximum_resident_logical_bytes = kQuadLogicalBytes,
        });
    if (!created_host)
        return Fail("atmospheric depth fog host creation failed", created_host.error());
    auto host = std::move(*created_host);
    const std::string driver(host.driver_name());
    if (driver != "direct3d12")
    {
        std::cout << "omega_sdl_gpu_mesh_smoke: ATMOSPHERIC DEPTH FOG CASE SKIPPED (driver="
                  << driver << " has no DXIL textured pipeline; depth fog is unverified here)\n";
        return 0;
    }

    std::array<std::byte, kTextureBytes> white_pixels{};
    white_pixels.fill(std::byte{255U});
    auto white_texture = host.UploadRgba8Texture(omega::runtime::Rgba8TextureUploadView{
        .width = kTextureExtent,
        .height = kTextureExtent,
        .pixels = white_pixels,
    });
    if (!white_texture)
        return Fail("atmospheric depth fog texture upload failed", white_texture.error());

    constexpr std::array<omega::asset::Float3IR, 4U> quad_positions{
        omega::asset::Float3IR{.x = -1.0F, .y = -1.0F, .z = 0.0F},
        omega::asset::Float3IR{.x = 1.0F, .y = -1.0F, .z = 0.0F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 0.0F},
        omega::asset::Float3IR{.x = -1.0F, .y = 1.0F, .z = 0.0F},
    };
    constexpr std::array<std::array<float, 2U>, 4U> quad_uvs{
        std::array<float, 2U>{{0.0F, 0.0F}},
        std::array<float, 2U>{{1.0F, 0.0F}},
        std::array<float, 2U>{{1.0F, 1.0F}},
        std::array<float, 2U>{{0.0F, 1.0F}},
    };
    constexpr std::array<std::uint32_t, 6U> quad_indices{0U, 1U, 2U, 0U, 2U, 3U};

    auto quad = host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
        .positions = quad_positions,
        .triangle_indices = quad_indices,
        .uvs = quad_uvs,
    });
    if (!quad)
        return Fail("atmospheric depth fog quad upload failed", quad.error());

    // Standard D3D12 left-handed perspective projection (near = 1, far = 400, 90-degree vertical
    // FOV, aspect = 1) composed with a translation to view-space +depth and XY scale = depth so
    // the unit quad covers full NDC [-1, 1]^2 with clip_w == depth and NDC z strictly in (0, 1).
    const auto make_perspective_depth_mvp = [](const float depth) noexcept
    {
        constexpr float kNearPlane = 1.0F;
        constexpr float kFarPlane = 400.0F;
        constexpr float kZScale = kFarPlane / (kFarPlane - kNearPlane);
        constexpr float kZOffset = -(kNearPlane * kFarPlane) / (kFarPlane - kNearPlane);
        const float clip_z = kZScale * depth + kZOffset;
        return omega::asset::Matrix4x4IR{
            .row_major = {
                depth, 0.0F, 0.0F, 0.0F,
                0.0F, depth, 0.0F, 0.0F,
                0.0F, 0.0F, kZScale, clip_z,
                0.0F, 0.0F, 1.0F, depth,
            },
        };
    };

    constexpr omega::asset::Matrix4x4IR kOrthoMidDepth{
        .row_major = {
            1.0F, 0.0F, 0.0F, 0.0F,
            0.0F, 1.0F, 0.0F, 0.0F,
            0.0F, 0.0F, 1.0F, 0.5F,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
    constexpr float kNearDepth = 10.0F;
    constexpr float kFarDepth = 320.0F;
    const omega::asset::Matrix4x4IR near_mvp = make_perspective_depth_mvp(kNearDepth);
    const omega::asset::Matrix4x4IR far_mvp = make_perspective_depth_mvp(kFarDepth);

    auto packet_storage = std::make_unique<omega::runtime::RenderFramePacket>();
    omega::runtime::RenderFramePacket& packet = *packet_storage;
    packet.clear_color = omega::runtime::RenderClearColorRgba8{
        .red = 12U,
        .green = 16U,
        .blue = 24U,
        .alpha = 255U,
    };

    const auto readback_with_transform =
        [&](const omega::asset::Matrix4x4IR& transform)
            -> std::expected<std::array<omega::runtime::RenderClearColorRgba8, 64U>, std::string>
    {
        const std::array cmds{
            omega::runtime::RenderMeshDrawCommand{
                .mesh = *quad,
                .object_to_clip = transform,
                .color = {.red = 255U, .green = 0U, .blue = 255U, .alpha = 255U},
                .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
                .texture = *white_texture,
            },
        };
        auto list = omega::runtime::RenderMeshDrawList::Create(cmds);
        if (!list)
            return std::unexpected(std::string("atmospheric depth fog draw-list creation failed"));
        packet.mesh_draw_list = *list;
        const omega::app::GpuHostSnapshot before_readback = host.Snapshot();
        auto result =
            omega::app::detail::SdlGpuHostTestAccess::ReadbackMeshesForTesting(host, packet);
        if (result && host.Snapshot() != before_readback)
        {
            return std::unexpected(
                std::string("atmospheric depth fog readback mutated production state"));
        }
        return result;
    };

    auto ortho_readback = readback_with_transform(kOrthoMidDepth);
    if (!ortho_readback)
        return Fail("atmospheric depth fog ortho readback failed", ortho_readback.error());
    auto near_readback = readback_with_transform(near_mvp);
    if (!near_readback)
        return Fail("atmospheric depth fog near readback failed", near_readback.error());
    auto far_readback = readback_with_transform(far_mvp);
    if (!far_readback)
        return Fail("atmospheric depth fog far readback failed", far_readback.error());

    constexpr auto abs_diff = [](const int lhs, const int rhs) noexcept -> int
    {
        return lhs >= rhs ? lhs - rhs : rhs - lhs;
    };
    constexpr float kExpectedFarFogFactor =
        (((kFarDepth - 95.0F) / (360.0F - 95.0F)) * (360.0F / kFarDepth)) * 0.65F;
    constexpr float kFogRed8 = 0.047F * 255.0F;
    constexpr float kFogGreen8 = 0.063F * 255.0F;
    constexpr float kFogBlue8 = 0.094F * 255.0F;

    for (std::size_t index = 0U; index < near_readback->size(); ++index)
    {
        const auto ortho_px = (*ortho_readback)[index];
        const auto near_px = (*near_readback)[index];
        const auto far_px = (*far_readback)[index];
        if (ortho_px.alpha != 255U || near_px.alpha != 255U || far_px.alpha != 255U)
            return Fail("atmospheric depth fog readback produced non-opaque alpha");

        // Near perspective depth (10 < 95) must match ortho (clip_w = 1) with fog_factor == 0.
        if (near_px != ortho_px)
            return Fail("near perspective quad did not match un-fogged ortho luminance");

        const int near_r = static_cast<int>(near_px.red);
        const int near_g = static_cast<int>(near_px.green);
        const int near_b = static_cast<int>(near_px.blue);
        const int far_r = static_cast<int>(far_px.red);
        const int far_g = static_cast<int>(far_px.green);
        const int far_b = static_cast<int>(far_px.blue);

        if (near_r < 120 || near_g < 120 || near_b < 120)
            return Fail("near perspective quad did not preserve high un-fogged luminance");

        // Far perspective depth (320 in [95, 360]) must attenuate all channels and shift toward
        // the blue-dominant dark-navy fog color (12, 16, 24).
        if (far_r >= near_r || far_g >= near_g || far_b >= near_b)
            return Fail("far perspective quad was not attenuated relative to near quad");
        if (far_b <= far_g || far_g <= far_r || far_b - far_r < 4)
        {
            return Fail(
                "far perspective quad did not shift toward the blue-dominant dark-navy fog ratio");
        }

        const int expected_far_r = static_cast<int>(
            static_cast<float>(near_r) * (1.0F - kExpectedFarFogFactor) +
            kFogRed8 * kExpectedFarFogFactor + 0.5F);
        const int expected_far_g = static_cast<int>(
            static_cast<float>(near_g) * (1.0F - kExpectedFarFogFactor) +
            kFogGreen8 * kExpectedFarFogFactor + 0.5F);
        const int expected_far_b = static_cast<int>(
            static_cast<float>(near_b) * (1.0F - kExpectedFarFogFactor) +
            kFogBlue8 * kExpectedFarFogFactor + 0.5F);
        if (abs_diff(far_r, expected_far_r) > 3 || abs_diff(far_g, expected_far_g) > 3 ||
            abs_diff(far_b, expected_far_b) > 3)
        {
            return Fail(
                "far perspective quad did not match expected hyperbolic reverse-Z depth-fog blend");
        }
    }

    if (const int fade_result = RunNearForegroundFadeReadbacks(
            host, packet, near_mvp, *quad, *white_texture, *near_readback);
        fade_result != 0)
        return fade_result;

    if (auto released = host.ReleaseRenderMesh(*quad); !released)
        return Fail("atmospheric depth fog quad release failed", released.error());
    if (auto released = host.ReleaseTexture(*white_texture); !released)
        return Fail("atmospheric depth fog texture release failed", released.error());

    const omega::app::GpuHostSnapshot after_release = host.Snapshot();
    if (!MeshPoolIsEmpty(after_release.meshes) || !TexturePoolIsEmpty(after_release.textures) ||
        after_release.successful_mesh_releases != 1U || after_release.successful_releases != 1U)
    {
        return Fail("atmospheric depth fog teardown left residual GPU residency");
    }
    if (auto idle = host.WaitForIdle(); !idle)
        return Fail("atmospheric depth fog idle wait failed", idle.error());

    const auto near_sample = (*near_readback)[0];
    const auto far_sample = (*far_readback)[0];
    std::cout << "omega_sdl_gpu_mesh_smoke: atmospheric depth fog passed driver=" << driver
              << " near_rgb=(" << static_cast<unsigned>(near_sample.red) << ','
              << static_cast<unsigned>(near_sample.green) << ','
              << static_cast<unsigned>(near_sample.blue) << ") far_rgb=("
              << static_cast<unsigned>(far_sample.red) << ','
              << static_cast<unsigned>(far_sample.green) << ','
              << static_cast<unsigned>(far_sample.blue) << ")\n";
    return 0;
}

// Hardware-calibrated PS2 GS rendering rules GPU readback proof:
// 1. PS2 GS MODULATE overbright vertex color (255/128 ~= 1.992x) + COLCLAMP=1 saturation.
// 2. Data-driven alpha_cutout_threshold = 0.50F (discards 0.35, retains 0.75).
// 3. Data-driven RenderSceneAtmosphere fog color/range/strength (100% blue fog vs 0% disabled).
// 4. Hardware AlphaBlend (SRC_ALPHA/INV_SRC_ALPHA), Additive (SRC_ALPHA/ONE), and Clamp UVs.
[[nodiscard]] int RunPs2GsRenderingRulesCase(const omega::app::SdlPlatformService& platform)
{
    constexpr std::uint32_t kTextureExtent = 8U;
    constexpr std::size_t kTextureBytes =
        static_cast<std::size_t>(kTextureExtent) * kTextureExtent * 4U;
    constexpr std::uint64_t kQuadPositions = 4U;
    constexpr std::uint64_t kQuadIndices = 6U;
    // Full quad with positions (48) + indices (24) + uvs (32) + vertex_colors (48) = 152B.
    constexpr std::uint64_t kFullQuadLogicalBytes = 4U * 12U + 6U * 4U + 4U * 8U + 4U * 12U;
    static_assert(kFullQuadLogicalBytes == 152U);

    auto created_host = omega::app::SdlGpuHost::Create(platform, false,
        omega::runtime::RenderTexturePoolConfig{
            .slot_capacity = 6U,
            .maximum_resident_logical_bytes = 6U * kTextureBytes,
        },
        omega::runtime::RenderMeshPoolConfig{
            .slot_capacity = 5U,
            .maximum_resident_positions = 5U * kQuadPositions,
            .maximum_resident_triangle_indices = 5U * kQuadIndices,
            .maximum_resident_logical_bytes = 5U * kFullQuadLogicalBytes,
        });
    if (!created_host)
        return Fail("PS2 GS rules host creation failed", created_host.error());
    auto host = std::move(*created_host);
    const std::string driver(host.driver_name());
    if (driver != "direct3d12")
    {
        std::cout << "omega_sdl_gpu_mesh_smoke: PS2 GS RULES CASE SKIPPED (driver=" << driver
                  << " has no DXIL textured pipeline)\n";
        return 0;
    }

    const auto make_solid = [](const std::uint8_t r, const std::uint8_t g,
                               const std::uint8_t b, const std::uint8_t a) {
        std::array<std::byte, kTextureBytes> pixels{};
        for (std::size_t i = 0U; i < kTextureBytes; i += 4U)
        {
            pixels[i + 0U] = std::byte{r};
            pixels[i + 1U] = std::byte{g};
            pixels[i + 2U] = std::byte{b};
            pixels[i + 3U] = std::byte{a};
        }
        return pixels;
    };
    const auto make_split = [](const std::uint8_t lr, const std::uint8_t lg,
                               const std::uint8_t lb, const std::uint8_t la,
                               const std::uint8_t rr, const std::uint8_t rg,
                               const std::uint8_t rb, const std::uint8_t ra) {
        std::array<std::byte, kTextureBytes> pixels{};
        for (std::uint32_t y = 0U; y < kTextureExtent; ++y)
        {
            for (std::uint32_t x = 0U; x < kTextureExtent; ++x)
            {
                const bool right = x >= kTextureExtent / 2U;
                const std::size_t off =
                    (static_cast<std::size_t>(y) * kTextureExtent + x) * 4U;
                pixels[off + 0U] = std::byte{right ? rr : lr};
                pixels[off + 1U] = std::byte{right ? rg : lg};
                pixels[off + 2U] = std::byte{right ? rb : lb};
                pixels[off + 3U] = std::byte{right ? ra : la};
            }
        }
        return pixels;
    };

    const auto gray_px = make_solid(128U, 128U, 128U, 255U);
    const auto white_px = make_solid(255U, 255U, 255U, 255U);
    const auto cutout50_px = make_split(255U, 0U, 0U, 89U, 255U, 0U, 0U, 191U);
    const auto blend_red_px = make_solid(255U, 0U, 0U, 128U);
    const auto split_rg_px = make_split(255U, 0U, 0U, 255U, 0U, 255U, 0U, 255U);

    auto gray_tex = host.UploadRgba8Texture(
        {.width = kTextureExtent, .height = kTextureExtent, .pixels = gray_px});
    auto white_tex = host.UploadRgba8Texture(
        {.width = kTextureExtent, .height = kTextureExtent, .pixels = white_px});
    auto cutout50_tex = host.UploadRgba8Texture(
        {.width = kTextureExtent, .height = kTextureExtent, .pixels = cutout50_px});
    auto blend_red_tex = host.UploadRgba8Texture(
        {.width = kTextureExtent, .height = kTextureExtent, .pixels = blend_red_px});
    auto split_rg_tex = host.UploadRgba8Texture(
        {.width = kTextureExtent, .height = kTextureExtent, .pixels = split_rg_px});
    if (!gray_tex || !white_tex || !cutout50_tex || !blend_red_tex || !split_rg_tex)
        return Fail("PS2 GS rules texture upload failed");

    constexpr std::array<omega::asset::Float3IR, 4U> near_positions{
        omega::asset::Float3IR{.x = -1.0F, .y = -1.0F, .z = 0.2F},
        omega::asset::Float3IR{.x = 1.0F, .y = -1.0F, .z = 0.2F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 0.2F},
        omega::asset::Float3IR{.x = -1.0F, .y = 1.0F, .z = 0.2F},
    };
    constexpr std::array<omega::asset::Float3IR, 4U> far_positions{
        omega::asset::Float3IR{.x = -1.0F, .y = -1.0F, .z = 0.7F},
        omega::asset::Float3IR{.x = 1.0F, .y = -1.0F, .z = 0.7F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 0.7F},
        omega::asset::Float3IR{.x = -1.0F, .y = 1.0F, .z = 0.7F},
    };
    constexpr std::array<std::array<float, 2U>, 4U> quad_uvs{
        std::array<float, 2U>{{0.0F, 0.0F}},
        std::array<float, 2U>{{1.0F, 0.0F}},
        std::array<float, 2U>{{1.0F, 1.0F}},
        std::array<float, 2U>{{0.0F, 1.0F}},
    };
    constexpr std::array<std::array<float, 2U>, 4U> wrap_uvs{
        std::array<float, 2U>{{1.25F, 0.5F}},
        std::array<float, 2U>{{1.25F, 0.5F}},
        std::array<float, 2U>{{1.25F, 0.5F}},
        std::array<float, 2U>{{1.25F, 0.5F}},
    };
    constexpr std::array<std::uint32_t, 6U> quad_indices{0U, 1U, 2U, 0U, 2U, 3U};
    constexpr float kOverbright = 255.0F / 128.0F;
    constexpr std::array<omega::asset::Float3IR, 4U> unit_colors{
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 1.0F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 1.0F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 1.0F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 1.0F},
    };
    constexpr std::array<omega::asset::Float3IR, 4U> overbright_colors{
        omega::asset::Float3IR{.x = kOverbright, .y = kOverbright, .z = kOverbright},
        omega::asset::Float3IR{.x = kOverbright, .y = kOverbright, .z = kOverbright},
        omega::asset::Float3IR{.x = kOverbright, .y = kOverbright, .z = kOverbright},
        omega::asset::Float3IR{.x = kOverbright, .y = kOverbright, .z = kOverbright},
    };
    constexpr std::array<omega::asset::Float3IR, 4U> dark_colors{
        omega::asset::Float3IR{.x = 0.20F, .y = 0.20F, .z = 0.20F},
        omega::asset::Float3IR{.x = 0.20F, .y = 0.20F, .z = 0.20F},
        omega::asset::Float3IR{.x = 0.20F, .y = 0.20F, .z = 0.20F},
        omega::asset::Float3IR{.x = 0.20F, .y = 0.20F, .z = 0.20F},
    };

    auto unit_quad = host.UploadRenderMesh(
        {.positions = near_positions, .triangle_indices = quad_indices,
         .uvs = quad_uvs, .vertex_colors = unit_colors},
        omega::app::TexturedMeshLighting::VertexOnly);
    auto overbright_quad = host.UploadRenderMesh(
        {.positions = near_positions, .triangle_indices = quad_indices,
         .uvs = quad_uvs, .vertex_colors = overbright_colors},
        omega::app::TexturedMeshLighting::VertexOnly);
    auto far_flat_quad = host.UploadRenderMesh(
        {.positions = far_positions, .triangle_indices = quad_indices});
    auto wrap_quad = host.UploadRenderMesh(
        {.positions = near_positions, .triangle_indices = quad_indices,
         .uvs = wrap_uvs, .vertex_colors = unit_colors},
        omega::app::TexturedMeshLighting::VertexOnly);
    auto dark_quad = host.UploadRenderMesh(
        {.positions = near_positions, .triangle_indices = quad_indices,
         .uvs = quad_uvs, .vertex_colors = dark_colors},
        omega::app::TexturedMeshLighting::VertexOnly);
    if (!unit_quad || !overbright_quad || !far_flat_quad || !wrap_quad || !dark_quad)
        return Fail("PS2 GS rules mesh upload failed");

    auto packet_storage = std::make_unique<omega::runtime::RenderFramePacket>();
    omega::runtime::RenderFramePacket& packet = *packet_storage;
    const auto readback = [&](const std::span<const omega::runtime::RenderMeshDrawCommand> cmds) {
        auto list = omega::runtime::RenderMeshDrawList::Create(cmds);
        if (!list)
        {
            return std::expected<std::array<omega::runtime::RenderClearColorRgba8, 64U>,
                std::string>(std::unexpected(std::string{"draw-list create failed"}));
        }
        packet.mesh_draw_list = *list;
        return omega::app::detail::SdlGpuHostTestAccess::ReadbackMeshesForTesting(host, packet);
    };

    // 1. Overbright PS2 GS MODULATE (0.5 gray * 255/128 ~= 1.0) with COLCLAMP=1.
    packet.clear_color = {.red = 0U, .green = 0U, .blue = 0U, .alpha = 255U};
    packet.atmosphere = {};
    packet.atmosphere.fog_max_strength = 0.0F;
    const std::array unit_cmd{omega::runtime::RenderMeshDrawCommand{
        .mesh = *unit_quad,
        .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
        .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
        .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
        .texture = *gray_tex,
    }};
    const std::array overbright_cmd{omega::runtime::RenderMeshDrawCommand{
        .mesh = *overbright_quad,
        .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
        .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
        .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
        .texture = *gray_tex,
    }};
    auto unit_rb = readback(unit_cmd);
    auto overbright_rb = readback(overbright_cmd);
    if (!unit_rb || !overbright_rb)
        return Fail("PS2 GS overbright readback failed");
    const auto unit_px = (*unit_rb)[0U];
    const auto ob_px = (*overbright_rb)[0U];
    if (unit_px.red < 120U || unit_px.red > 136U || ob_px.red < 248U || ob_px.alpha != 255U)
        return Fail("PS2 GS overbright modulation (255/128) did not brighten 0.5 albedo to ~1.0");

    // 2. Hardware alpha_cutout_threshold = 0.50F discards alpha=0.35 and keeps alpha=0.75.
    packet.atmosphere = {};
    packet.atmosphere.fog_max_strength = 0.0F;
    packet.atmosphere.alpha_cutout_threshold = 0.50F;
    const std::array cutout50_cmds{
        omega::runtime::RenderMeshDrawCommand{
            .mesh = *unit_quad,
            .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
            .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
            .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
            .texture = *cutout50_tex,
        },
        omega::runtime::RenderMeshDrawCommand{
            .mesh = *far_flat_quad,
            .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
            .color = {.red = 0U, .green = 255U, .blue = 0U, .alpha = 255U},
            .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
        },
    };
    auto cutout50_rb = readback(cutout50_cmds);
    if (!cutout50_rb)
        return Fail("PS2 GS alpha cutout 0.50 readback failed");
    const auto c50_left = (*cutout50_rb)[4U * kTextureExtent + 1U];
    const auto c50_right = (*cutout50_rb)[4U * kTextureExtent + 6U];
    if (c50_left.green <= 100U || c50_left.green <= c50_left.red * 2U || c50_left.alpha != 255U ||
        c50_right.red <= 100U || c50_right.red <= c50_right.green * 2U || c50_right.alpha != 255U)
    {
        return Fail("alpha_cutout_threshold=0.50F did not discard 0.35 and retain 0.75");
    }

    // 3. Data-driven RenderSceneAtmosphere fog color/range/strength at view_z = 200.
    const omega::asset::Matrix4x4IR clip_w200{
        .row_major = {
            200.0F, 0.0F, 0.0F, 0.0F,
            0.0F, 200.0F, 0.0F, 0.0F,
            0.0F, 0.0F, 100.0F, 0.0F,
            0.0F, 0.0F, 0.0F, 200.0F,
        },
    };
    const std::array fog_cmd{omega::runtime::RenderMeshDrawCommand{
        .mesh = *unit_quad,
        .object_to_clip = clip_w200,
        .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
        .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
        .texture = *white_tex,
    }};
    packet.atmosphere = {};
    packet.atmosphere.fog_color = {.x = 0.0F, .y = 0.0F, .z = 1.0F};
    packet.atmosphere.fog_near = 100.0F;
    packet.atmosphere.fog_far = 200.0F;
    packet.atmosphere.fog_max_strength = 1.0F;
    auto fog_on_rb = readback(fog_cmd);
    packet.atmosphere.fog_max_strength = 0.0F;
    auto fog_off_rb = readback(fog_cmd);
    if (!fog_on_rb || !fog_off_rb)
        return Fail("custom atmosphere fog readback failed");
    const auto fog_on_px = (*fog_on_rb)[0U];
    const auto fog_off_px = (*fog_off_rb)[0U];
    if (fog_on_px.blue < 245U || fog_on_px.red > 10U || fog_on_px.green > 10U ||
        fog_off_px.red < 245U || fog_off_px.green < 245U || fog_off_px.blue < 245U)
    {
        return Fail("custom RenderSceneAtmosphere fog did not match expected on/off readback");
    }

    // 4. Hardware AlphaBlend (SRC_ALPHA/INV_SRC_ALPHA) and Additive (SRC_ALPHA/ONE).
    packet.clear_color = {.red = 0U, .green = 0U, .blue = 200U, .alpha = 255U};
    packet.atmosphere = {};
    packet.atmosphere.fog_max_strength = 0.0F;
    const std::array alpha_blend_cmd{omega::runtime::RenderMeshDrawCommand{
        .mesh = *unit_quad,
        .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
        .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
        .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
        .texture = *blend_red_tex,
        .blend_mode = omega::runtime::RenderMeshBlendMode::AlphaBlend,
    }};
    const std::array additive_cmd{omega::runtime::RenderMeshDrawCommand{
        .mesh = *unit_quad,
        .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
        .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
        .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
        .texture = *blend_red_tex,
        .blend_mode = omega::runtime::RenderMeshBlendMode::Additive,
    }};
    auto ab_rb = readback(alpha_blend_cmd);
    auto add_rb = readback(additive_cmd);
    if (!ab_rb || !add_rb)
        return Fail("AlphaBlend / Additive readback failed");
    const auto ab_px = (*ab_rb)[0U];
    const auto add_px = (*add_rb)[0U];
    if (ab_px.red < 105U || ab_px.red > 150U || ab_px.blue < 80U || ab_px.blue > 125U ||
        add_px.red < 105U || add_px.red > 150U || add_px.blue < 185U)
    {
        return Fail("AlphaBlend or Additive pipeline output did not match hardware blend math");
    }

    // 5. Sampler address mode: UV=(1.25, 0.5) wraps to left red under Repeat, clamps to right green under Clamp.
    packet.clear_color = {.red = 0U, .green = 0U, .blue = 0U, .alpha = 255U};
    const std::array repeat_cmd{omega::runtime::RenderMeshDrawCommand{
        .mesh = *wrap_quad,
        .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
        .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
        .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
        .texture = *split_rg_tex,
        .address_mode = omega::runtime::RenderMeshAddressMode::Repeat,
    }};
    const std::array clamp_cmd{omega::runtime::RenderMeshDrawCommand{
        .mesh = *wrap_quad,
        .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
        .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
        .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
        .texture = *split_rg_tex,
        .address_mode = omega::runtime::RenderMeshAddressMode::Clamp,
    }};
    auto rep_rb = readback(repeat_cmd);
    auto clp_rb = readback(clamp_cmd);
    if (!rep_rb || !clp_rb)
        return Fail("Repeat / Clamp sampler readback failed");
    if ((*rep_rb)[0U].red < 180U || (*rep_rb)[0U].green > 40U ||
        (*clp_rb)[0U].green < 180U || (*clp_rb)[0U].red > 40U)
    {
        return Fail("RenderMeshAddressMode::Clamp did not clamp UV=1.25 to edge texel");
    }

    // 6. Dynamic RenderSceneAtmosphere::point_lights brightens a dark vertex-lit mesh inside
    // outer_radius and falls off to unchanged outside outer_radius.
    const std::array dark_cmd{omega::runtime::RenderMeshDrawCommand{
        .mesh = *dark_quad,
        .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
        .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
        .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
        .texture = *white_tex,
    }};
    packet.clear_color = {.red = 0U, .green = 0U, .blue = 0U, .alpha = 255U};
    packet.atmosphere = {};
    packet.atmosphere.fog_max_strength = 0.0F;
    auto pt_base_rb = readback(dark_cmd);

    packet.atmosphere.point_light_count = 1U;
    packet.atmosphere.point_lights[0U] = omega::runtime::RenderScenePointLight{
        .position = {.x = 0.0F, .y = 0.0F, .z = 0.2F},
        .inner_radius = 2.0F,
        .color_rgb = {.x = 2.0F, .y = 0.0F, .z = 0.0F},
        .outer_radius = 4.0F,
    };
    auto pt_near_rb = readback(dark_cmd);

    packet.atmosphere.point_lights[0U] = omega::runtime::RenderScenePointLight{
        .position = {.x = 50.0F, .y = 0.0F, .z = 0.2F},
        .inner_radius = 1.0F,
        .color_rgb = {.x = 2.0F, .y = 0.0F, .z = 0.0F},
        .outer_radius = 5.0F,
    };
    auto pt_far_rb = readback(dark_cmd);
    if (!pt_base_rb || !pt_near_rb || !pt_far_rb)
        return Fail("point light readback failed");
    const auto pt_base_px = (*pt_base_rb)[0U];
    const auto pt_near_px = (*pt_near_rb)[0U];
    const auto pt_far_px = (*pt_far_rb)[0U];
    const auto abs_diff_u8 = [](const std::uint8_t a, const std::uint8_t b) noexcept -> int {
        return a >= b ? static_cast<int>(a - b) : static_cast<int>(b - a);
    };
    if (pt_base_px.red < 40U || pt_base_px.red > 62U ||
        pt_near_px.red < 200U || abs_diff_u8(pt_near_px.green, pt_base_px.green) > 4 ||
        abs_diff_u8(pt_near_px.blue, pt_base_px.blue) > 4 ||
        abs_diff_u8(pt_far_px.red, pt_base_px.red) > 2 ||
        abs_diff_u8(pt_far_px.green, pt_base_px.green) > 2 ||
        abs_diff_u8(pt_far_px.blue, pt_base_px.blue) > 2)
    {
        return Fail("RenderSceneAtmosphere::point_lights did not brighten inside / fall off outside outer_radius");
    }

    // 7. Additive blend fog fades toward black (not bright fog_color) at full fog distance.
    packet.clear_color = {.red = 0U, .green = 0U, .blue = 128U, .alpha = 255U};
    const std::array additive_fog_cmd{omega::runtime::RenderMeshDrawCommand{
        .mesh = *unit_quad,
        .object_to_clip = clip_w200,
        .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
        .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
        .texture = *blend_red_tex,
        .blend_mode = omega::runtime::RenderMeshBlendMode::Additive,
    }};
    packet.atmosphere = {};
    packet.atmosphere.fog_color = {.x = 0.0F, .y = 1.0F, .z = 0.0F};
    packet.atmosphere.fog_near = 100.0F;
    packet.atmosphere.fog_far = 200.0F;
    packet.atmosphere.fog_max_strength = 1.0F;
    auto add_fog_on_rb = readback(additive_fog_cmd);
    packet.atmosphere.fog_max_strength = 0.0F;
    auto add_fog_off_rb = readback(additive_fog_cmd);
    if (!add_fog_on_rb || !add_fog_off_rb)
        return Fail("Additive fog-to-black readback failed");
    const auto add_fog_on_px = (*add_fog_on_rb)[0U];
    const auto add_fog_off_px = (*add_fog_off_rb)[0U];
    if (add_fog_on_px.red > 4U || add_fog_on_px.green > 4U ||
        add_fog_on_px.blue < 115U || add_fog_on_px.blue > 140U ||
        add_fog_off_px.red < 105U || add_fog_off_px.red > 150U ||
        add_fog_off_px.green > 4U)
    {
        return Fail("Additive blend fog did not fade toward black instead of bright fog_color");
    }

    // 8. Hardware Subtractive blend (REVERSE_SUBTRACT: dst - src * src_alpha) darkens the
    // bright background cleanly, and extinguishes toward black at full fog distance.
    packet.clear_color = {.red = 200U, .green = 200U, .blue = 200U, .alpha = 255U};
    packet.atmosphere = {};
    packet.atmosphere.fog_max_strength = 0.0F;
    const std::array subtractive_cmd{omega::runtime::RenderMeshDrawCommand{
        .mesh = *unit_quad,
        .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
        .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
        .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
        .texture = *blend_red_tex,
        .blend_mode = omega::runtime::RenderMeshBlendMode::Subtractive,
    }};
    auto sub_rb = readback(subtractive_cmd);
    const std::array subtractive_fog_cmd{omega::runtime::RenderMeshDrawCommand{
        .mesh = *unit_quad,
        .object_to_clip = clip_w200,
        .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
        .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
        .texture = *blend_red_tex,
        .blend_mode = omega::runtime::RenderMeshBlendMode::Subtractive,
    }};
    packet.atmosphere.fog_color = {.x = 0.0F, .y = 1.0F, .z = 0.0F};
    packet.atmosphere.fog_near = 100.0F;
    packet.atmosphere.fog_far = 200.0F;
    packet.atmosphere.fog_max_strength = 1.0F;
    auto sub_fog_rb = readback(subtractive_fog_cmd);
    if (!sub_rb || !sub_fog_rb)
        return Fail("Subtractive blend readback failed");
    const auto sub_px = (*sub_rb)[0U];
    const auto sub_fog_px = (*sub_fog_rb)[0U];
    if (sub_px.red < 50U || sub_px.red > 95U || sub_px.green < 185U || sub_px.green > 215U ||
        sub_px.blue < 185U || sub_px.blue > 215U || sub_px.alpha != 255U ||
        sub_fog_px.red < 185U || sub_fog_px.green < 185U || sub_fog_px.blue < 185U)
    {
        return Fail("Subtractive blend pipeline did not match REVERSE_SUBTRACT or fog-to-black math");
    }

    // 9. Per-draw fog_enabled=false (PS2 GS PRIM.FGE=0) suppresses fog under fog_max_strength=1.0.
    packet.clear_color = {.red = 0U, .green = 0U, .blue = 0U, .alpha = 255U};
    packet.atmosphere = {};
    packet.atmosphere.fog_color = {.x = 0.0F, .y = 0.0F, .z = 1.0F};
    packet.atmosphere.fog_near = 100.0F;
    packet.atmosphere.fog_far = 200.0F;
    packet.atmosphere.fog_max_strength = 1.0F;
    const std::array fog_disabled_cmd{omega::runtime::RenderMeshDrawCommand{
        .mesh = *unit_quad,
        .object_to_clip = clip_w200,
        .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
        .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
        .texture = *white_tex,
        .fog_enabled = false,
    }};
    auto fge_on_rb = readback(fog_cmd);
    auto fge_off_rb = readback(fog_disabled_cmd);
    if (!fge_on_rb || !fge_off_rb)
        return Fail("Per-draw fog_enabled readback failed");
    const auto fge_on_px = (*fge_on_rb)[0U];
    const auto fge_off_px = (*fge_off_rb)[0U];
    if (fge_on_px.blue < 245U || fge_on_px.red > 10U || fge_on_px.green > 10U ||
        fge_off_px.red < 245U || fge_off_px.green < 245U || fge_off_px.blue < 245U)
    {
        return Fail("Per-draw fog_enabled=false did not suppress fog under fog_max_strength=1.0");
    }

    // 10. Wave 25 Dual Rendering Switch: Enhanced PC lighting (hemisphere bounce + specular/rim),
    // ACES filmic tonemap, 8x anisotropic sampler, and 2x supersampled offscreen pass lift dark
    // shadows cleanly, and toggling back to PS2 Classic restores bit-exact output.
    packet.clear_color = {.red = 0U, .green = 0U, .blue = 0U, .alpha = 255U};
    packet.atmosphere = {};
    packet.atmosphere.fog_max_strength = 0.0F;
    auto classic_dark_rb = readback(dark_cmd);

    packet.atmosphere.camera_world_position = {.x = 0.0F, .y = 0.0F, .z = 5.0F};
    packet.atmosphere.enhanced_lighting_strength = 1.0F;
    packet.atmosphere.filmic_tonemap_strength = 1.0F;
    packet.atmosphere.internal_render_scale_percent = 200U;
    packet.atmosphere.anisotropic_filtering = true;
    auto enhanced_dark_rb = readback(dark_cmd);

    packet.atmosphere = {};
    packet.atmosphere.fog_max_strength = 0.0F;
    auto restored_classic_rb = readback(dark_cmd);
    if (!classic_dark_rb || !enhanced_dark_rb || !restored_classic_rb)
        return Fail("Enhanced PC dual-renderer readback failed");
    const auto cls_px = (*classic_dark_rb)[0U];
    const auto enh_px = (*enhanced_dark_rb)[0U];
    const auto rst_px = (*restored_classic_rb)[0U];
    if (enh_px.red <= cls_px.red + 15U || enh_px.blue <= cls_px.blue + 15U ||
        enh_px.alpha != 255U || abs_diff_u8(rst_px.red, cls_px.red) > 1 ||
        abs_diff_u8(rst_px.green, cls_px.green) > 1 || abs_diff_u8(rst_px.blue, cls_px.blue) > 1)
    {
        return Fail("Enhanced PC lighting/tonemap/2x supersample did not lift shadows cleanly or restore PS2 Classic");
    }

    // 11. Wave 27 High-Res Scaled GPU Capture: verifies CaptureScaledFrameRgba8(1280x896)
    // renders 3D mesh + 2D HUD overlay cleanly (with 2x supersampling active), returns exact
    // 1280 * 896 * 4 RGBA8 bytes with non-uniform pixels, rejects out-of-bounds dimensions
    // counter-neutrally, and leaves zero GPU leaks on teardown.
    packet.clear_color = {.red = 0U, .green = 0U, .blue = 0U, .alpha = 255U};
    packet.atmosphere = {};
    packet.atmosphere.fog_max_strength = 0.0F;
    packet.atmosphere.internal_render_scale_percent = 200U;
    const std::array scaled_mesh_cmd{omega::runtime::RenderMeshDrawCommand{
        .mesh = *unit_quad,
        .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
        .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
        .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
        .texture = *split_rg_tex,
    }};
    if (!packet.mesh_draw_list.Assign(scaled_mesh_cmd))
        return Fail("Scaled capture mesh draw-list assignment failed");
    constexpr omega::runtime::RenderSourceRectQ16 scaled_full_source{
        .left = 0U,
        .top = 0U,
        .right = omega::runtime::kNormalizedRenderExtent,
        .bottom = omega::runtime::kNormalizedRenderExtent,
    };
    const std::array scaled_overlay_cmds{
        omega::runtime::RenderTextureBlitCommand{
            .texture = *white_tex,
            .source = scaled_full_source,
            .destination = omega::runtime::RenderTargetRectQ16{
                .left = 0U,
                .top = 0U,
                .right = omega::runtime::kNormalizedRenderExtent / 8U,
                .bottom = omega::runtime::kNormalizedRenderExtent / 8U,
            },
            .fit_mode = omega::runtime::RenderTextureFitMode::Stretch,
            .filter_mode = omega::runtime::RenderTextureFilterMode::Nearest,
        },
    };
    auto scaled_overlay_list = omega::runtime::RenderDrawList::Create(scaled_overlay_cmds);
    if (!scaled_overlay_list)
        return Fail("Scaled capture overlay draw-list creation failed");
    packet.draw_list = *scaled_overlay_list;

    const omega::app::GpuHostSnapshot before_scaled = host.Snapshot();
    if (host.CaptureScaledFrameRgba8(packet, 0U, 0U) ||
        host.CaptureScaledFrameRgba8(packet, 4096U, 4096U) ||
        host.CaptureScaledFrameRgba8(packet, 63U, 64U) ||
        host.CaptureScaledFrameRgba8(packet, 2561U, 64U) ||
        host.CaptureScaledFrameRgba8(packet, 64U, 1793U))
    {
        return Fail("CaptureScaledFrameRgba8 accepted out-of-bounds dimensions");
    }
    if (host.Snapshot() != before_scaled)
        return Fail("Out-of-bounds CaptureScaledFrameRgba8 mutated host counters or residency");

    constexpr std::uint32_t kScaledWidth = 1280U;
    constexpr std::uint32_t kScaledHeight = 896U;
    constexpr std::size_t kExpectedScaledBytes =
        static_cast<std::size_t>(kScaledWidth) * static_cast<std::size_t>(kScaledHeight) * 4U;
    auto scaled_rb = host.CaptureScaledFrameRgba8(packet, kScaledWidth, kScaledHeight);
    if (!scaled_rb)
        return Fail("CaptureScaledFrameRgba8(1280x896) failed", scaled_rb.error());
    if (scaled_rb->size() != kExpectedScaledBytes)
        return Fail("CaptureScaledFrameRgba8(1280x896) returned unexpected byte count");
    if (host.Snapshot() != before_scaled)
        return Fail("CaptureScaledFrameRgba8(1280x896) mutated host counters or residency");

    const auto scaled_pixel_offset = [](const std::uint32_t x, const std::uint32_t y) noexcept
    {
        return (static_cast<std::size_t>(y) * static_cast<std::size_t>(kScaledWidth) +
                static_cast<std::size_t>(x)) * 4U;
    };
    const std::size_t left_off = scaled_pixel_offset(320U, 448U);
    const std::size_t right_off = scaled_pixel_offset(960U, 448U);
    const std::size_t hud_off = scaled_pixel_offset(16U, 16U);
    if ((*scaled_rb)[left_off + 0U] < 200U || (*scaled_rb)[left_off + 1U] > 30U ||
        (*scaled_rb)[right_off + 1U] < 200U || (*scaled_rb)[right_off + 0U] > 30U ||
        (*scaled_rb)[hud_off + 0U] < 200U || (*scaled_rb)[hud_off + 1U] < 200U ||
        (*scaled_rb)[hud_off + 2U] < 200U)
    {
        return Fail(
            "CaptureScaledFrameRgba8(1280x896) pixels were uniform or missing 3D/2D overlay");
    }
    packet.draw_list = {};

    // 12. Wave 29 True GPU Alpha-Blended 2D Overlay: render a colored 3D mesh, composite an
    // alpha_blend=true overlay with alpha=0, alpha=128, and alpha=255 columns, and verify via
    // BOTH CaptureFrameRgba8 (640x448) and CaptureScaledFrameRgba8 (1280x896) that alpha=0
    // preserves 3D pixels verbatim, alpha=128 blends ~50/50 within +-3, and alpha=255 matches
    // the overlay color, with zero RenderMeshPool/RenderTexturePool leaks.
    std::array<std::byte, kTextureBytes> alpha_overlay_pixels{};
    for (std::uint32_t y = 0U; y < kTextureExtent; ++y)
    {
        for (std::uint32_t x = 0U; x < kTextureExtent; ++x)
        {
            const std::uint8_t alpha = (x < 2U) ? 0U : ((x < 6U) ? 128U : 255U);
            const std::size_t off = (static_cast<std::size_t>(y) * kTextureExtent + x) * 4U;
            alpha_overlay_pixels[off + 0U] = std::byte{20U};
            alpha_overlay_pixels[off + 1U] = std::byte{120U};
            alpha_overlay_pixels[off + 2U] = std::byte{240U};
            alpha_overlay_pixels[off + 3U] = std::byte{alpha};
        }
    }
    auto alpha_overlay_tex = host.UploadRgba8Texture(
        {.width = kTextureExtent, .height = kTextureExtent, .pixels = alpha_overlay_pixels});
    if (!alpha_overlay_tex)
        return Fail("Alpha overlay texture upload failed", alpha_overlay_tex.error());

    packet.clear_color = {.red = 0U, .green = 0U, .blue = 0U, .alpha = 255U};
    packet.atmosphere = {};
    packet.atmosphere.fog_max_strength = 0.0F;
    const std::array alpha_bg_mesh_cmd{omega::runtime::RenderMeshDrawCommand{
        .mesh = *far_flat_quad,
        .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
        .color = {.red = 200U, .green = 40U, .blue = 20U, .alpha = 255U},
        .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
    }};
    if (!packet.mesh_draw_list.Assign(alpha_bg_mesh_cmd))
        return Fail("Alpha overlay background mesh draw-list assignment failed");
    const std::array alpha_overlay_cmds{
        omega::runtime::RenderTextureBlitCommand{
            .texture = *alpha_overlay_tex,
            .source = scaled_full_source,
            .destination = omega::runtime::RenderTargetRectQ16{
                .left = 0U,
                .top = 0U,
                .right = omega::runtime::kNormalizedRenderExtent,
                .bottom = omega::runtime::kNormalizedRenderExtent,
            },
            .fit_mode = omega::runtime::RenderTextureFitMode::Stretch,
            .filter_mode = omega::runtime::RenderTextureFilterMode::Nearest,
            .alpha_blend = true,
        },
    };
    auto alpha_overlay_list = omega::runtime::RenderDrawList::Create(alpha_overlay_cmds);
    if (!alpha_overlay_list)
        return Fail("Alpha overlay draw-list creation failed");
    packet.draw_list = *alpha_overlay_list;

    const omega::app::GpuHostSnapshot before_alpha_overlay = host.Snapshot();
    auto alpha_640 = host.CaptureFrameRgba8(packet);
    if (!alpha_640 || alpha_640->size() != 640U * 448U)
        return Fail("Alpha overlay CaptureFrameRgba8(640x448) failed");
    auto alpha_1280 = host.CaptureScaledFrameRgba8(packet, kScaledWidth, kScaledHeight);
    if (!alpha_1280 || alpha_1280->size() != kExpectedScaledBytes)
        return Fail("Alpha overlay CaptureScaledFrameRgba8(1280x896) failed");
    if (host.Snapshot() != before_alpha_overlay)
        return Fail("Alpha overlay capture mutated RenderMeshPool/RenderTexturePool state");

    const auto check_alpha_triplet = [&](const std::uint8_t r0, const std::uint8_t g0,
                                         const std::uint8_t b0, const std::uint8_t a0,
                                         const std::uint8_t r1, const std::uint8_t g1,
                                         const std::uint8_t b1, const std::uint8_t a1,
                                         const std::uint8_t r2, const std::uint8_t g2,
                                         const std::uint8_t b2, const std::uint8_t a2) noexcept
    {
        const bool ok_a0 = (r0 == 200U && g0 == 40U && b0 == 20U && a0 == 255U);
        const bool ok_a128 = (abs_diff_u8(r1, 110U) <= 3 && abs_diff_u8(g1, 80U) <= 3 &&
                              abs_diff_u8(b1, 130U) <= 3 && a1 == 255U);
        const bool ok_a255 = (r2 == 20U && g2 == 120U && b2 == 240U && a2 == 255U);
        return ok_a0 && ok_a128 && ok_a255;
    };

    const auto px640_0 = (*alpha_640)[224U * 640U + 80U];
    const auto px640_128 = (*alpha_640)[224U * 640U + 320U];
    const auto px640_255 = (*alpha_640)[224U * 640U + 560U];
    if (!check_alpha_triplet(px640_0.red, px640_0.green, px640_0.blue, px640_0.alpha,
            px640_128.red, px640_128.green, px640_128.blue, px640_128.alpha,
            px640_255.red, px640_255.green, px640_255.blue, px640_255.alpha))
    {
        return Fail("Alpha overlay 640x448 blend verification failed for alpha=0/128/255");
    }

    const std::size_t off1280_0 = scaled_pixel_offset(160U, 448U);
    const std::size_t off1280_128 = scaled_pixel_offset(640U, 448U);
    const std::size_t off1280_255 = scaled_pixel_offset(1120U, 448U);
    if (!check_alpha_triplet((*alpha_1280)[off1280_0 + 0U], (*alpha_1280)[off1280_0 + 1U],
            (*alpha_1280)[off1280_0 + 2U], (*alpha_1280)[off1280_0 + 3U],
            (*alpha_1280)[off1280_128 + 0U], (*alpha_1280)[off1280_128 + 1U],
            (*alpha_1280)[off1280_128 + 2U], (*alpha_1280)[off1280_128 + 3U],
            (*alpha_1280)[off1280_255 + 0U], (*alpha_1280)[off1280_255 + 1U],
            (*alpha_1280)[off1280_255 + 2U], (*alpha_1280)[off1280_255 + 3U]))
    {
        return Fail("Alpha overlay 1280x896 blend verification failed for alpha=0/128/255");
    }
    packet.draw_list = {};

    if (!host.ReleaseRenderMesh(*unit_quad) || !host.ReleaseRenderMesh(*overbright_quad) ||
        !host.ReleaseRenderMesh(*far_flat_quad) || !host.ReleaseRenderMesh(*wrap_quad) ||
        !host.ReleaseRenderMesh(*dark_quad) ||
        !host.ReleaseTexture(*gray_tex) || !host.ReleaseTexture(*white_tex) ||
        !host.ReleaseTexture(*cutout50_tex) || !host.ReleaseTexture(*blend_red_tex) ||
        !host.ReleaseTexture(*split_rg_tex) || !host.ReleaseTexture(*alpha_overlay_tex))
    {
        return Fail("PS2 GS rules resource release failed");
    }
    const omega::app::GpuHostSnapshot after_release = host.Snapshot();
    if (after_release.meshes.slot_capacity != 5U || after_release.meshes.free_slots != 5U ||
        after_release.meshes.resident_slots != 0U || after_release.meshes.reserved_slots != 0U ||
        after_release.meshes.resident_positions != 0U ||
        after_release.meshes.resident_triangle_indices != 0U ||
        after_release.meshes.resident_uvs != 0U ||
        after_release.meshes.resident_logical_bytes != 0U ||
        after_release.successful_mesh_releases != 5U ||
        after_release.textures.slot_capacity != 6U || after_release.textures.free_slots != 6U ||
        after_release.textures.resident_slots != 0U ||
        after_release.textures.reserved_slots != 0U ||
        after_release.textures.resident_logical_bytes != 0U ||
        after_release.successful_releases != 6U)
    {
        return Fail("PS2 GS rules teardown left residual GPU residency");
    }
    if (auto idle = host.WaitForIdle(); !idle)
        return Fail("PS2 GS rules idle wait failed", idle.error());

    // 13. Wave 31 Smooth Per-Vertex Normals, WorldOrigin/Yaw Rotation, 0x64 Fixed-Alpha Glass,
    // and [2, 11] Spherical Reflection Additive Overlay.
    {
        constexpr float kDiag = 0.70710678F;
        constexpr std::array<omega::asset::Float3IR, 4U> tilted_normals{
            omega::asset::Float3IR{.x = kDiag, .y = 0.0F, .z = kDiag},
            omega::asset::Float3IR{.x = kDiag, .y = 0.0F, .z = kDiag},
            omega::asset::Float3IR{.x = kDiag, .y = 0.0F, .z = kDiag},
            omega::asset::Float3IR{.x = kDiag, .y = 0.0F, .z = kDiag},
        };
        auto smooth_quad = host.UploadRenderMesh(
            {.positions = near_positions,
             .triangle_indices = quad_indices,
             .uvs = quad_uvs,
             .vertex_colors = unit_colors,
             .normals = tilted_normals},
            omega::app::TexturedMeshLighting::Directional);
        auto w31_white_tex = host.UploadRgba8Texture(
            {.width = kTextureExtent, .height = kTextureExtent, .pixels = white_px});
        auto w31_split_tex = host.UploadRgba8Texture(
            {.width = kTextureExtent, .height = kTextureExtent, .pixels = split_rg_px});
        if (!smooth_quad || !w31_white_tex || !w31_split_tex)
            return Fail("Wave 31 smooth-normal / reflection resource upload failed");

        // 13a. Smooth normals override flat (0,0,1) derivative normal & rotate with normal_yaw_radians.
        packet.clear_color = {.red = 0U, .green = 0U, .blue = 0U, .alpha = 255U};
        packet.atmosphere = {};
        packet.atmosphere.fog_max_strength = 0.0F;
        packet.atmosphere.key_light_direction = {.x = 1.0F, .y = 0.0F, .z = 0.0F};
        const std::array smooth_lit_cmd{omega::runtime::RenderMeshDrawCommand{
            .mesh = *smooth_quad,
            .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
            .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
            .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
            .texture = *w31_white_tex,
            .world_origin = {.x = 0.0F, .y = 0.0F, .z = 0.0F},
            .normal_yaw_radians = 0.0F,
        }};
        const std::array smooth_away_cmd{omega::runtime::RenderMeshDrawCommand{
            .mesh = *smooth_quad,
            .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
            .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
            .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
            .texture = *w31_white_tex,
            .world_origin = {.x = 0.0F, .y = 0.0F, .z = 0.0F},
            .normal_yaw_radians = 3.14159265F,
        }};
        auto lit_rb = readback(smooth_lit_cmd);
        auto away_rb = readback(smooth_away_cmd);
        if (!lit_rb || !away_rb)
            return Fail("Wave 31 smooth-normal readback failed");
        const auto lit_px = (*lit_rb)[0U];
        const auto away_px = (*away_rb)[0U];
        // At yaw=0: dot((0.707,0,0.707), (1,0,0)) = 0.707 -> lambert = 0.918 -> ~234.
        // At yaw=pi: dot((-0.707,0,0.707), (1,0,0)) = -0.707 -> lambert = 0.600 -> ~153.
        if (lit_px.red < 215U || away_px.red > 170U || lit_px.red <= away_px.red + 55U)
            return Fail("Wave 31 slot-4 smooth normals or normal_yaw_radians rotation did not shade distinctly");

        // 13b. 0x64 fixed-alpha glass: opaque white texture with draw.color.alpha = 128 (~50%) over blue.
        packet.clear_color = {.red = 0U, .green = 0U, .blue = 200U, .alpha = 255U};
        packet.atmosphere = {};
        packet.atmosphere.fog_max_strength = 0.0F;
        packet.atmosphere.key_light_direction = {.x = 0.70710678F, .y = 0.0F, .z = 0.70710678F};
        const std::array fixed_alpha_cmd{omega::runtime::RenderMeshDrawCommand{
            .mesh = *smooth_quad,
            .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
            .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 128U},
            .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
            .texture = *w31_white_tex,
            .blend_mode = omega::runtime::RenderMeshBlendMode::AlphaBlend,
        }};
        auto glass_rb = readback(fixed_alpha_cmd);
        if (!glass_rb)
            return Fail("Wave 31 0x64 fixed-alpha glass readback failed");
        const auto glass_px = (*glass_rb)[0U];
        if (glass_px.red < 110U || glass_px.red > 145U || glass_px.blue < 210U || glass_px.blue > 245U)
            return Fail("Wave 31 0x64 draw.color.alpha did not scale AlphaBlend translucency to ~50%");

        // 13c. [2, 11] spherical reflection Additive pass with draw.color.alpha = 64 (~25%):
        // yaw=0 reflects to +X (u~=0.85 -> right green half), yaw=pi reflects to -X (u~=0.15 -> left red half).
        packet.clear_color = {.red = 0U, .green = 0U, .blue = 0U, .alpha = 255U};
        packet.atmosphere = {};
        packet.atmosphere.fog_max_strength = 0.0F;
        packet.atmosphere.camera_world_position = {.x = 0.0F, .y = -6.0F, .z = 6.0F};
        const std::array refl_pos_cmd{omega::runtime::RenderMeshDrawCommand{
            .mesh = *smooth_quad,
            .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
            .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 64U},
            .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
            .texture = *w31_split_tex,
            .blend_mode = omega::runtime::RenderMeshBlendMode::Additive,
            .address_mode = omega::runtime::RenderMeshAddressMode::Clamp,
            .normal_yaw_radians = 0.0F,
            .spherical_reflection_uv = true,
        }};
        const std::array refl_neg_cmd{omega::runtime::RenderMeshDrawCommand{
            .mesh = *smooth_quad,
            .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
            .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 64U},
            .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
            .texture = *w31_split_tex,
            .blend_mode = omega::runtime::RenderMeshBlendMode::Additive,
            .address_mode = omega::runtime::RenderMeshAddressMode::Clamp,
            .normal_yaw_radians = 3.14159265F,
            .spherical_reflection_uv = true,
        }};
        auto refl_pos_rb = readback(refl_pos_cmd);
        auto refl_neg_rb = readback(refl_neg_cmd);
        if (!refl_pos_rb || !refl_neg_rb)
            return Fail("Wave 31 spherical reflection readback failed");
        const auto rp_px = (*refl_pos_rb)[0U];
        const auto rn_px = (*refl_neg_rb)[0U];
        if (rp_px.green < 50U || rp_px.green > 80U || rp_px.red > 8U ||
            rn_px.red < 50U || rn_px.red > 80U || rn_px.green > 8U)
        {
            return Fail("Wave 31 spherical reflection UV or Additive alpha=64 scaling did not match");
        }

        if (!host.ReleaseRenderMesh(*smooth_quad) ||
            !host.ReleaseTexture(*w31_white_tex) || !host.ReleaseTexture(*w31_split_tex))
        {
            return Fail("Wave 31 resource release failed");
        }
        const omega::app::GpuHostSnapshot after_w31 = host.Snapshot();
        if (after_w31.meshes.resident_slots != 0U || after_w31.meshes.resident_logical_bytes != 0U ||
            after_w31.textures.resident_slots != 0U || after_w31.textures.resident_logical_bytes != 0U)
        {
            return Fail("Wave 31 teardown left residual GPU residency");
        }
        if (auto idle2 = host.WaitForIdle(); !idle2)
            return Fail("Wave 31 idle wait failed", idle2.error());
    }

    std::cout << "omega_sdl_gpu_mesh_smoke: PS2 GS rules passed driver=" << driver
              << " overbright_r=" << static_cast<unsigned>(ob_px.red)
              << " alpha_blend_rb=(" << static_cast<unsigned>(ab_px.red) << ','
              << static_cast<unsigned>(ab_px.blue) << ")"
              << " additive_rb=(" << static_cast<unsigned>(add_px.red) << ','
              << static_cast<unsigned>(add_px.blue) << ")"
              << " subtractive_rg=(" << static_cast<unsigned>(sub_px.red) << ','
              << static_cast<unsigned>(sub_px.green) << ")"
              << " fge_off_r=" << static_cast<unsigned>(fge_off_px.red)
              << " enhanced_rb=(" << static_cast<unsigned>(enh_px.red) << ','
              << static_cast<unsigned>(enh_px.blue) << ")\n";
    return 0;
}

// In-place dynamic vertex stream update proof (single + batch + transactional validation).
//
// Proves:
// 1. UpdateRenderMeshVertices and UpdateRenderMeshVerticesBatch move resident geometry in place
//    without changing RenderMeshHandle, successful_mesh_uploads, or successful_mesh_releases.
// 2. Empty batch succeeds as a no-op.
// 3. Invalid batch entries (default handle, stale released handle, wrong position/normal/color
//    counts, NaN/Inf components) fail transactionally BEFORE mutating any mesh in the batch.
// 4. On D3D12 textured meshes (even when initially uploaded with empty normals & vertex_colors),
//    in-place updates to normals and vertex_colors visibly change shading/tint while preserving
//    streams left empty.
[[nodiscard]] int RunInPlaceVertexUpdateCase(const omega::app::SdlPlatformService& platform)
{
    constexpr std::uint32_t kTextureExtent = 8U;
    constexpr std::size_t kTextureBytes =
        static_cast<std::size_t>(kTextureExtent) * kTextureExtent * 4U;
    constexpr std::uint64_t kQuadPositions = 4U;
    constexpr std::uint64_t kQuadIndices = 6U;
    constexpr std::uint64_t kMaxQuadLogicalBytes =
        4U * 12U + 6U * 4U + 4U * 8U + 4U * 12U + 4U * 12U;
    static_assert(kMaxQuadLogicalBytes == 200U);

    auto created_host = omega::app::SdlGpuHost::Create(platform, false,
        omega::runtime::RenderTexturePoolConfig{
            .slot_capacity = 1U,
            .maximum_resident_logical_bytes = kTextureBytes,
        },
        omega::runtime::RenderMeshPoolConfig{
            .slot_capacity = 3U,
            .maximum_resident_positions = 3U * kQuadPositions,
            .maximum_resident_triangle_indices = 3U * kQuadIndices,
            .maximum_resident_logical_bytes = 3U * kMaxQuadLogicalBytes,
        });
    if (!created_host)
        return Fail("in-place vertex update host creation failed", created_host.error());
    auto host = std::move(*created_host);
    const std::string driver(host.driver_name());

    constexpr std::array<omega::asset::Float3IR, 4U> tl_positions{
        omega::asset::Float3IR{.x = -1.0F, .y = 0.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = 0.0F, .y = 1.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = -1.0F, .y = 1.0F, .z = 0.5F},
    };
    constexpr std::array<omega::asset::Float3IR, 4U> tr_positions{
        omega::asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = 1.0F, .y = 0.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = 0.0F, .y = 1.0F, .z = 0.5F},
    };
    constexpr std::array<omega::asset::Float3IR, 4U> bl_positions{
        omega::asset::Float3IR{.x = -1.0F, .y = -1.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = 0.0F, .y = -1.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = -1.0F, .y = 0.0F, .z = 0.5F},
    };
    constexpr std::array<omega::asset::Float3IR, 4U> br_positions{
        omega::asset::Float3IR{.x = 0.0F, .y = -1.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = 1.0F, .y = -1.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = 1.0F, .y = 0.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.5F},
    };
    constexpr std::array<omega::asset::Float3IR, 4U> full_positions{
        omega::asset::Float3IR{.x = -1.0F, .y = -1.0F, .z = 0.2F},
        omega::asset::Float3IR{.x = 1.0F, .y = -1.0F, .z = 0.2F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 0.2F},
        omega::asset::Float3IR{.x = -1.0F, .y = 1.0F, .z = 0.2F},
    };
    constexpr std::array<std::array<float, 2U>, 4U> quad_uvs{
        std::array<float, 2U>{{0.0F, 0.0F}},
        std::array<float, 2U>{{1.0F, 0.0F}},
        std::array<float, 2U>{{1.0F, 1.0F}},
        std::array<float, 2U>{{0.0F, 1.0F}},
    };
    constexpr std::array<std::uint32_t, 6U> quad_indices{0U, 1U, 2U, 0U, 2U, 3U};

    auto mesh_a = host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
        .positions = tl_positions,
        .triangle_indices = quad_indices,
    });
    auto mesh_b = host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
        .positions = tr_positions,
        .triangle_indices = quad_indices,
    });
    auto mesh_stale = host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
        .positions = bl_positions,
        .triangle_indices = quad_indices,
    });
    if (!mesh_a || !mesh_b || !mesh_stale)
        return Fail("in-place vertex update initial mesh upload failed");
    if (auto released = host.ReleaseRenderMesh(*mesh_stale); !released)
        return Fail("in-place vertex update stale mesh release failed", released.error());

    const omega::app::GpuHostSnapshot baseline_snapshot = host.Snapshot();
    if (baseline_snapshot.successful_mesh_uploads != 3U ||
        baseline_snapshot.successful_mesh_releases != 1U ||
        baseline_snapshot.meshes.resident_slots != 2U)
    {
        return Fail("in-place vertex update initial snapshot mismatch");
    }

    // Empty batch must succeed as a no-op.
    if (auto empty_ok = host.UpdateRenderMeshVerticesBatch({}); !empty_ok)
        return Fail("empty UpdateRenderMeshVerticesBatch failed", empty_ok.error());
    if (host.Snapshot() != baseline_snapshot)
        return Fail("empty UpdateRenderMeshVerticesBatch mutated host snapshot");

    constexpr omega::runtime::RenderClearColorRgba8 kBlack{0U, 0U, 0U, 255U};
    constexpr omega::runtime::RenderClearColorRgba8 kRed{255U, 0U, 0U, 255U};
    constexpr omega::runtime::RenderClearColorRgba8 kGreen{0U, 255U, 0U, 255U};

    auto packet_storage = std::make_unique<omega::runtime::RenderFramePacket>();
    omega::runtime::RenderFramePacket& packet = *packet_storage;
    packet.clear_color = kBlack;

    const std::array pair_cmds{
        omega::runtime::RenderMeshDrawCommand{
            .mesh = *mesh_a,
            .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
            .color = {.red = 255U, .green = 0U, .blue = 0U, .alpha = 255U},
            .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
        },
        omega::runtime::RenderMeshDrawCommand{
            .mesh = *mesh_b,
            .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
            .color = {.red = 0U, .green = 255U, .blue = 0U, .alpha = 255U},
            .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
        },
    };
    const auto readback_pair = [&]() {
        if (!packet.mesh_draw_list.Assign(pair_cmds))
        {
            return std::expected<std::array<omega::runtime::RenderClearColorRgba8, 64U>,
                std::string>(std::unexpected(std::string{"pair draw-list assign failed"}));
        }
        return omega::app::detail::SdlGpuHostTestAccess::ReadbackMeshesForTesting(host, packet);
    };
    constexpr auto px_at = [](const auto& pixels, const std::size_t col,
                               const std::size_t row) noexcept {
        return pixels[row * 8U + col];
    };

    // Initial layout: mesh_a=TL(red), mesh_b=TR(green).
    auto rb_init = readback_pair();
    if (!rb_init)
        return Fail("in-place vertex update initial readback failed", rb_init.error());
    if (px_at(*rb_init, 1U, 1U) != kRed || px_at(*rb_init, 5U, 1U) != kGreen ||
        px_at(*rb_init, 1U, 5U) != kBlack || px_at(*rb_init, 5U, 5U) != kBlack)
    {
        return Fail("in-place vertex update initial quadrant pixels did not match");
    }

    // Single update: move mesh_a from TL to BL in place.
    if (auto updated = host.UpdateRenderMeshVertices(omega::app::RenderMeshVertexUpdate{
            .handle = *mesh_a,
            .positions = bl_positions,
        });
        !updated)
    {
        return Fail("UpdateRenderMeshVertices failed", updated.error());
    }
    if (host.Snapshot() != baseline_snapshot)
        return Fail("UpdateRenderMeshVertices mutated upload/release/residency counters");
    auto rb_single = readback_pair();
    if (!rb_single)
        return Fail("post-single vertex update readback failed", rb_single.error());
    if (px_at(*rb_single, 1U, 1U) != kBlack || px_at(*rb_single, 5U, 1U) != kGreen ||
        px_at(*rb_single, 1U, 5U) != kRed || px_at(*rb_single, 5U, 5U) != kBlack)
    {
        return Fail("UpdateRenderMeshVertices did not visibly move mesh_a from TL to BL");
    }

    // Batch update: move mesh_a to BR and mesh_b to TL in one copy pass.
    const std::array batch_updates{
        omega::app::RenderMeshVertexUpdate{
            .handle = *mesh_a,
            .positions = br_positions,
        },
        omega::app::RenderMeshVertexUpdate{
            .handle = *mesh_b,
            .positions = tl_positions,
        },
    };
    if (auto batch_ok = host.UpdateRenderMeshVerticesBatch(batch_updates); !batch_ok)
        return Fail("UpdateRenderMeshVerticesBatch failed", batch_ok.error());
    if (host.Snapshot() != baseline_snapshot)
        return Fail("UpdateRenderMeshVerticesBatch mutated upload/release/residency counters");
    auto rb_batch = readback_pair();
    if (!rb_batch)
        return Fail("post-batch vertex update readback failed", rb_batch.error());
    if (px_at(*rb_batch, 1U, 1U) != kGreen || px_at(*rb_batch, 5U, 1U) != kBlack ||
        px_at(*rb_batch, 1U, 5U) != kBlack || px_at(*rb_batch, 5U, 5U) != kRed)
    {
        return Fail("UpdateRenderMeshVerticesBatch did not move both meshes in place");
    }

    // Transactional validation failures: entry 0 tries to move mesh_a into TR (currently black),
    // while entry 1 is invalid. Every batch must fail WITHOUT mutating mesh_a on the GPU.
    omega::app::GpuHostSnapshot expected_snapshot = baseline_snapshot;
    const omega::app::RenderMeshVertexUpdate valid_move_a_to_tr{
        .handle = *mesh_a,
        .positions = tr_positions,
    };

    // 1. Default handle must fail without incrementing rejected_nondefault_mesh_handles.
    const std::array bad_default{
        valid_move_a_to_tr,
        omega::app::RenderMeshVertexUpdate{
            .handle = omega::runtime::RenderMeshHandle{},
            .positions = bl_positions,
        },
    };
    if (host.UpdateRenderMeshVerticesBatch(bad_default) || host.Snapshot() != expected_snapshot)
        return Fail("default handle in vertex update batch was accepted or mutated counters");

    // 2. Stale non-default handle must fail and increment rejected_nondefault_mesh_handles by 1.
    const std::array bad_stale{
        valid_move_a_to_tr,
        omega::app::RenderMeshVertexUpdate{
            .handle = *mesh_stale,
            .positions = bl_positions,
        },
    };
    ++expected_snapshot.rejected_nondefault_mesh_handles;
    if (host.UpdateRenderMeshVerticesBatch(bad_stale) || host.Snapshot() != expected_snapshot)
        return Fail("stale handle in vertex update batch was accepted or missed rejection count");

    // 3. Wrong position count.
    const std::array<omega::asset::Float3IR, 3U> short_positions{
        bl_positions[0U], bl_positions[1U], bl_positions[2U]};
    const std::array bad_pos_count{
        valid_move_a_to_tr,
        omega::app::RenderMeshVertexUpdate{
            .handle = *mesh_b,
            .positions = short_positions,
        },
    };
    if (host.UpdateRenderMeshVerticesBatch(bad_pos_count) || host.Snapshot() != expected_snapshot)
        return Fail("wrong position count in vertex update batch was accepted");

    // 4. Wrong normal count.
    constexpr std::array<omega::asset::Float3IR, 2U> short_stream{
        omega::asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F},
        omega::asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F},
    };
    const std::array bad_norm_count{
        valid_move_a_to_tr,
        omega::app::RenderMeshVertexUpdate{
            .handle = *mesh_b,
            .positions = bl_positions,
            .normals = short_stream,
        },
    };
    if (host.UpdateRenderMeshVerticesBatch(bad_norm_count) || host.Snapshot() != expected_snapshot)
        return Fail("wrong normal count in vertex update batch was accepted");

    // 5. Wrong vertex_color count.
    const std::array bad_vc_count{
        valid_move_a_to_tr,
        omega::app::RenderMeshVertexUpdate{
            .handle = *mesh_b,
            .positions = bl_positions,
            .vertex_colors = short_stream,
        },
    };
    if (host.UpdateRenderMeshVerticesBatch(bad_vc_count) || host.Snapshot() != expected_snapshot)
        return Fail("wrong vertex_color count in vertex update batch was accepted");

    // 6. NaN position.
    auto nan_positions = bl_positions;
    nan_positions[2U].x = std::numeric_limits<float>::quiet_NaN();
    const std::array bad_nan_pos{
        valid_move_a_to_tr,
        omega::app::RenderMeshVertexUpdate{
            .handle = *mesh_b,
            .positions = nan_positions,
        },
    };
    if (host.UpdateRenderMeshVerticesBatch(bad_nan_pos) || host.Snapshot() != expected_snapshot)
        return Fail("NaN position in vertex update batch was accepted");

    // 7. Infinite normal.
    std::array<omega::asset::Float3IR, 4U> inf_normals{
        omega::asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F},
        omega::asset::Float3IR{.x = 0.0F, .y = std::numeric_limits<float>::infinity(), .z = 1.0F},
        omega::asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F},
        omega::asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F},
    };
    const std::array bad_inf_norm{
        valid_move_a_to_tr,
        omega::app::RenderMeshVertexUpdate{
            .handle = *mesh_b,
            .positions = bl_positions,
            .normals = inf_normals,
        },
    };
    if (host.UpdateRenderMeshVerticesBatch(bad_inf_norm) || host.Snapshot() != expected_snapshot)
        return Fail("infinite normal in vertex update batch was accepted");

    // 8. NaN vertex color.
    std::array<omega::asset::Float3IR, 4U> nan_colors{
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 1.0F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 1.0F},
        omega::asset::Float3IR{.x = 1.0F, .y = std::numeric_limits<float>::quiet_NaN(), .z = 1.0F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 1.0F},
    };
    const std::array bad_nan_vc{
        valid_move_a_to_tr,
        omega::app::RenderMeshVertexUpdate{
            .handle = *mesh_b,
            .positions = bl_positions,
            .vertex_colors = nan_colors,
        },
    };
    if (host.UpdateRenderMeshVerticesBatch(bad_nan_vc) || host.Snapshot() != expected_snapshot)
        return Fail("NaN vertex_color in vertex update batch was accepted");

    // 9. Duplicate handle in one batch (must reject so cycle=true never hits same buffer twice).
    const std::array dup_handle_batch{
        valid_move_a_to_tr,
        omega::app::RenderMeshVertexUpdate{
            .handle = *mesh_a,
            .positions = bl_positions,
        },
    };
    if (host.UpdateRenderMeshVerticesBatch(dup_handle_batch) || host.Snapshot() != expected_snapshot)
        return Fail("duplicate handle in vertex update batch was accepted");

    // 10. Wrong UV count and NaN UV.
    constexpr std::array<std::array<float, 2U>, 2U> short_uvs{
        std::array<float, 2U>{{0.0F, 0.0F}},
        std::array<float, 2U>{{1.0F, 1.0F}},
    };
    const std::array bad_uv_count{
        valid_move_a_to_tr,
        omega::app::RenderMeshVertexUpdate{
            .handle = *mesh_b,
            .positions = bl_positions,
            .uvs = short_uvs,
        },
    };
    if (host.UpdateRenderMeshVerticesBatch(bad_uv_count) || host.Snapshot() != expected_snapshot)
        return Fail("wrong uv count in vertex update batch was accepted");

    std::array<std::array<float, 2U>, 4U> nan_uvs = quad_uvs;
    nan_uvs[1U][0U] = std::numeric_limits<float>::quiet_NaN();
    const std::array bad_nan_uv{
        valid_move_a_to_tr,
        omega::app::RenderMeshVertexUpdate{
            .handle = *mesh_b,
            .positions = bl_positions,
            .uvs = nan_uvs,
        },
    };
    if (host.UpdateRenderMeshVerticesBatch(bad_nan_uv) || host.Snapshot() != expected_snapshot)
        return Fail("NaN uv in vertex update batch was accepted");

    // Confirm transactional safety on GPU: mesh_a is STILL in BR, TR is STILL black, mesh_b in TL.
    auto rb_after_rejects = readback_pair();
    if (!rb_after_rejects)
        return Fail("post-rejection readback failed", rb_after_rejects.error());
    if (px_at(*rb_after_rejects, 1U, 1U) != kGreen || px_at(*rb_after_rejects, 5U, 1U) != kBlack ||
        px_at(*rb_after_rejects, 1U, 5U) != kBlack || px_at(*rb_after_rejects, 5U, 5U) != kRed)
    {
        return Fail("a rejected vertex update batch partially mutated an earlier mesh on GPU");
    }

    // D3D12 textured stream test: upload with EMPTY normals and EMPTY vertex_colors, then update
    // normals and vertex_colors in place and confirm GPU readback reflects each stream cleanly.
    if (driver == "direct3d12")
    {
        std::array<std::byte, kTextureBytes> white_pixels{};
        white_pixels.fill(std::byte{255U});
        auto white_tex = host.UploadRgba8Texture(omega::runtime::Rgba8TextureUploadView{
            .width = kTextureExtent,
            .height = kTextureExtent,
            .pixels = white_pixels,
        });
        if (!white_tex)
            return Fail("in-place vertex update white texture upload failed", white_tex.error());

        auto tex_quad = host.UploadRenderMesh(
            omega::runtime::RenderMeshUploadView{
                .positions = full_positions,
                .triangle_indices = quad_indices,
                .uvs = quad_uvs,
            },
            omega::app::TexturedMeshLighting::Directional);
        if (!tex_quad)
            return Fail("in-place vertex update textured quad upload failed", tex_quad.error());

        const omega::app::GpuHostSnapshot before_tex_updates = host.Snapshot();
        packet.clear_color = kBlack;
        packet.atmosphere = {};
        packet.atmosphere.fog_max_strength = 0.0F;
        packet.atmosphere.key_light_direction = {.x = 1.0F, .y = 0.0F, .z = 0.0F};
        const std::array tex_cmd{omega::runtime::RenderMeshDrawCommand{
            .mesh = *tex_quad,
            .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
            .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
            .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
            .texture = *white_tex,
        }};
        const auto readback_tex = [&]() {
            if (!packet.mesh_draw_list.Assign(tex_cmd))
            {
                return std::expected<std::array<omega::runtime::RenderClearColorRgba8, 64U>,
                    std::string>(std::unexpected(std::string{"tex draw-list assign failed"}));
            }
            return omega::app::detail::SdlGpuHostTestAccess::ReadbackMeshesForTesting(host, packet);
        };

        constexpr float kDiag = 0.70710678F;
        constexpr std::array<omega::asset::Float3IR, 4U> toward_light_normals{
            omega::asset::Float3IR{.x = kDiag, .y = 0.0F, .z = kDiag},
            omega::asset::Float3IR{.x = kDiag, .y = 0.0F, .z = kDiag},
            omega::asset::Float3IR{.x = kDiag, .y = 0.0F, .z = kDiag},
            omega::asset::Float3IR{.x = kDiag, .y = 0.0F, .z = kDiag},
        };
        constexpr std::array<omega::asset::Float3IR, 4U> away_light_normals{
            omega::asset::Float3IR{.x = -kDiag, .y = 0.0F, .z = kDiag},
            omega::asset::Float3IR{.x = -kDiag, .y = 0.0F, .z = kDiag},
            omega::asset::Float3IR{.x = -kDiag, .y = 0.0F, .z = kDiag},
            omega::asset::Float3IR{.x = -kDiag, .y = 0.0F, .z = kDiag},
        };
        constexpr std::array<omega::asset::Float3IR, 4U> red_vc{
            omega::asset::Float3IR{.x = 1.0F, .y = 0.0F, .z = 0.0F},
            omega::asset::Float3IR{.x = 1.0F, .y = 0.0F, .z = 0.0F},
            omega::asset::Float3IR{.x = 1.0F, .y = 0.0F, .z = 0.0F},
            omega::asset::Float3IR{.x = 1.0F, .y = 0.0F, .z = 0.0F},
        };
        constexpr std::array<omega::asset::Float3IR, 4U> blue_vc{
            omega::asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F},
            omega::asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F},
            omega::asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F},
            omega::asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F},
        };

        // Step A: update normals (toward light) on mesh uploaded with empty normals.
        if (auto ok = host.UpdateRenderMeshVertices({
                .handle = *tex_quad,
                .positions = full_positions,
                .normals = toward_light_normals,
            });
            !ok)
            return Fail("in-place toward-light normal update failed", ok.error());
        auto rb_lit = readback_tex();
        if (!rb_lit)
            return Fail("in-place toward-light readback failed", rb_lit.error());
        const auto lit_px = px_at(*rb_lit, 1U, 1U);

        // Step B: update normals (away from light), leaving vertex_colors empty (still white).
        if (auto ok = host.UpdateRenderMeshVertices({
                .handle = *tex_quad,
                .positions = full_positions,
                .normals = away_light_normals,
            });
            !ok)
            return Fail("in-place away-light normal update failed", ok.error());
        auto rb_dark = readback_tex();
        if (!rb_dark)
            return Fail("in-place away-light readback failed", rb_dark.error());
        const auto dark_px = px_at(*rb_dark, 1U, 1U);
        if (lit_px.red < 215U || dark_px.red > 170U || lit_px.red <= dark_px.red + 55U)
            return Fail("in-place normal updates did not change directional shading");

        // Step C: update positions (moved to TL) + vertex_colors (red), leaving normals empty
        // so the previously uploaded away-facing normals remain intact.
        if (auto ok = host.UpdateRenderMeshVertices({
                .handle = *tex_quad,
                .positions = tl_positions,
                .vertex_colors = red_vc,
            });
            !ok)
            return Fail("in-place position + vertex_color update failed", ok.error());
        auto rb_tl_red = readback_tex();
        if (!rb_tl_red)
            return Fail("in-place TL red readback failed", rb_tl_red.error());
        const auto tl_px = px_at(*rb_tl_red, 1U, 1U);
        const auto br_px = px_at(*rb_tl_red, 5U, 5U);
        if (tl_px.red < 120U || tl_px.red > 170U || tl_px.green > 4U || tl_px.blue > 4U ||
            br_px != kBlack)
        {
            return Fail(
                "in-place position+vertex_color update did not tint red, move to TL, or preserve normals");
        }

        // Step D: update positions + normals (toward light) + vertex_colors (blue) together.
        if (auto ok = host.UpdateRenderMeshVertices({
                .handle = *tex_quad,
                .positions = full_positions,
                .normals = toward_light_normals,
                .vertex_colors = blue_vc,
            });
            !ok)
            return Fail("in-place combined pos+norm+vc update failed", ok.error());
        auto rb_full_blue = readback_tex();
        if (!rb_full_blue)
            return Fail("in-place combined readback failed", rb_full_blue.error());
        const auto blue_px = px_at(*rb_full_blue, 5U, 5U);
        if (blue_px.blue < 215U || blue_px.red > 4U || blue_px.green > 4U)
            return Fail("in-place combined pos+norm+vc update did not render bright blue");

        if (host.Snapshot() != before_tex_updates)
            return Fail("textured in-place vertex updates mutated upload/release/residency state");

        // Step E: in-place UV stream update (split left-red / right-green texture).
        std::array<std::byte, kTextureBytes> split_pixels{};
        for (std::uint32_t y = 0U; y < kTextureExtent; ++y)
        {
            for (std::uint32_t x = 0U; x < kTextureExtent; ++x)
            {
                const std::size_t o = (static_cast<std::size_t>(y) * kTextureExtent + x) * 4U;
                split_pixels[o + 0U] = (x < kTextureExtent / 2U) ? std::byte{255U} : std::byte{0U};
                split_pixels[o + 1U] = (x < kTextureExtent / 2U) ? std::byte{0U} : std::byte{255U};
                split_pixels[o + 2U] = std::byte{0U};
                split_pixels[o + 3U] = std::byte{255U};
            }
        }
        if (auto ok = host.UpdateRgba8Texture(*white_tex, omega::runtime::Rgba8TextureUploadView{
                .width = kTextureExtent,
                .height = kTextureExtent,
                .pixels = split_pixels,
            });
            !ok)
            return Fail("in-place UV test split texture update failed", ok.error());
        constexpr std::array<omega::asset::Float3IR, 4U> white_vc{
            omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 1.0F},
            omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 1.0F},
            omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 1.0F},
            omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 1.0F},
        };
        constexpr std::array<std::array<float, 2U>, 4U> left_uvs{
            std::array<float, 2U>{{0.25F, 0.5F}},
            std::array<float, 2U>{{0.25F, 0.5F}},
            std::array<float, 2U>{{0.25F, 0.5F}},
            std::array<float, 2U>{{0.25F, 0.5F}},
        };
        constexpr std::array<std::array<float, 2U>, 4U> right_uvs{
            std::array<float, 2U>{{0.75F, 0.5F}},
            std::array<float, 2U>{{0.75F, 0.5F}},
            std::array<float, 2U>{{0.75F, 0.5F}},
            std::array<float, 2U>{{0.75F, 0.5F}},
        };
        if (auto ok = host.UpdateRenderMeshVertices({
                .handle = *tex_quad,
                .positions = full_positions,
                .uvs = left_uvs,
                .vertex_colors = white_vc,
            });
            !ok)
            return Fail("in-place left UV update failed", ok.error());
        auto rb_uv_left = readback_tex();
        if (!rb_uv_left)
            return Fail("in-place left UV readback failed", rb_uv_left.error());
        if (auto ok = host.UpdateRenderMeshVertices({
                .handle = *tex_quad,
                .positions = full_positions,
                .uvs = right_uvs,
            });
            !ok)
            return Fail("in-place right UV update failed", ok.error());
        auto rb_uv_right = readback_tex();
        if (!rb_uv_right)
            return Fail("in-place right UV readback failed", rb_uv_right.error());
        const auto uv_left_px = px_at(*rb_uv_left, 4U, 4U);
        const auto uv_right_px = px_at(*rb_uv_right, 4U, 4U);
        if (uv_left_px.red < 200U || uv_left_px.green > 16U ||
            uv_right_px.green < 200U || uv_right_px.red > 16U)
        {
            return Fail("in-place UV update did not shift sampled texel from red half to green half");
        }

        if (!host.ReleaseRenderMesh(*tex_quad) || !host.ReleaseTexture(*white_tex))
            return Fail("in-place vertex update textured teardown release failed");
    }

    if (!host.ReleaseRenderMesh(*mesh_a) || !host.ReleaseRenderMesh(*mesh_b))
        return Fail("in-place vertex update mesh release failed");
    if (auto idle = host.WaitForIdle(); !idle)
        return Fail("in-place vertex update idle wait failed", idle.error());

    const omega::app::GpuHostSnapshot final = host.Snapshot();
    if (final.meshes.resident_slots != 0U || final.meshes.reserved_slots != 0U ||
        final.meshes.resident_positions != 0U || final.meshes.resident_triangle_indices != 0U ||
        final.meshes.resident_logical_bytes != 0U || final.textures.resident_slots != 0U ||
        final.textures.resident_logical_bytes != 0U)
    {
        return Fail("in-place vertex update left residual GPU residency");
    }

    std::cout << "omega_sdl_gpu_mesh_smoke: in-place vertex update passed driver=" << driver
              << " single=passed batch=passed transactional_rejects=8\n";
    return 0;
}

// Dynamic transfer-buffer reuse and growth proof for repeated UpdateRgba8Texture calls.
//
// Exercises create (16B) -> reuse (16B) -> grow (1024B) -> reuse smaller (16B) -> reuse
// larger (1024B) -> back-to-back burst without WaitForIdle, verifying readback pixels and
// exact update counters on every GPU driver.
[[nodiscard]] int RunDynamicTextureUpdateReuseCase(const omega::app::SdlPlatformService& platform)
{
    constexpr std::uint32_t kSmallExtent = 2U;
    constexpr std::size_t kSmallBytes =
        static_cast<std::size_t>(kSmallExtent) * kSmallExtent * 4U;
    constexpr std::uint32_t kLargeExtent = 16U;
    constexpr std::size_t kLargeBytes =
        static_cast<std::size_t>(kLargeExtent) * kLargeExtent * 4U;

    auto created_host = omega::app::SdlGpuHost::Create(platform, false,
        omega::runtime::RenderTexturePoolConfig{
            .slot_capacity = 2U,
            .maximum_resident_logical_bytes = kSmallBytes + kLargeBytes,
        },
        omega::runtime::RenderMeshPoolConfig{
            .slot_capacity = 1U,
            .maximum_resident_positions = 4U,
            .maximum_resident_triangle_indices = 6U,
            .maximum_resident_logical_bytes = 72U,
        });
    if (!created_host)
        return Fail("dynamic texture update host creation failed", created_host.error());
    auto host = std::move(*created_host);
    const std::string driver(host.driver_name());

    const auto fill_solid = [](auto& pixels, const std::uint8_t r, const std::uint8_t g,
                               const std::uint8_t b) {
        for (std::size_t i = 0U; i < pixels.size(); i += 4U)
        {
            pixels[i + 0U] = std::byte{r};
            pixels[i + 1U] = std::byte{g};
            pixels[i + 2U] = std::byte{b};
            pixels[i + 3U] = std::byte{255U};
        }
    };

    std::array<std::byte, kSmallBytes> small_pixels{};
    std::array<std::byte, kLargeBytes> large_pixels{};
    fill_solid(small_pixels, 0U, 0U, 0U);
    fill_solid(large_pixels, 0U, 0U, 0U);

    auto small_tex = host.UploadRgba8Texture(omega::runtime::Rgba8TextureUploadView{
        .width = kSmallExtent,
        .height = kSmallExtent,
        .pixels = small_pixels,
    });
    auto large_tex = host.UploadRgba8Texture(omega::runtime::Rgba8TextureUploadView{
        .width = kLargeExtent,
        .height = kLargeExtent,
        .pixels = large_pixels,
    });
    if (!small_tex || !large_tex)
        return Fail("dynamic texture update initial upload failed");

    constexpr std::array<omega::asset::Float3IR, 4U> quad_positions{
        omega::asset::Float3IR{.x = -1.0F, .y = -1.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = 1.0F, .y = -1.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 0.5F},
        omega::asset::Float3IR{.x = -1.0F, .y = 1.0F, .z = 0.5F},
    };
    constexpr std::array<std::uint32_t, 6U> quad_indices{0U, 1U, 2U, 0U, 2U, 3U};
    auto dummy_quad = host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
        .positions = quad_positions,
        .triangle_indices = quad_indices,
    });
    if (!dummy_quad)
        return Fail("dynamic texture update dummy quad upload failed", dummy_quad.error());

    auto packet_storage = std::make_unique<omega::runtime::RenderFramePacket>();
    omega::runtime::RenderFramePacket& packet = *packet_storage;
    packet.clear_color = {.red = 0U, .green = 0U, .blue = 0U, .alpha = 255U};
    const std::array dummy_cmds{omega::runtime::RenderMeshDrawCommand{
        .mesh = *dummy_quad,
        .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
        .color = {.red = 0U, .green = 0U, .blue = 0U, .alpha = 255U},
        .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
    }};
    if (!packet.mesh_draw_list.Assign(dummy_cmds))
        return Fail("dynamic texture update dummy draw-list assign failed");

    constexpr omega::runtime::RenderSourceRectQ16 kFullSource{
        .left = 0U,
        .top = 0U,
        .right = omega::runtime::kNormalizedRenderExtent,
        .bottom = omega::runtime::kNormalizedRenderExtent,
    };
    constexpr omega::runtime::RenderTargetRectQ16 kFullDest{
        .left = 0U,
        .top = 0U,
        .right = omega::runtime::kNormalizedRenderExtent,
        .bottom = omega::runtime::kNormalizedRenderExtent,
    };
    const auto verify_texture_color = [&](const omega::runtime::RenderTextureHandle tex,
                                          const omega::runtime::RenderClearColorRgba8 expected,
                                          const std::string_view label) -> bool {
        const std::array overlay_cmds{omega::runtime::RenderTextureBlitCommand{
            .texture = tex,
            .source = kFullSource,
            .destination = kFullDest,
            .fit_mode = omega::runtime::RenderTextureFitMode::Stretch,
            .filter_mode = omega::runtime::RenderTextureFilterMode::Nearest,
        }};
        auto list = omega::runtime::RenderDrawList::Create(overlay_cmds);
        if (!list)
        {
            (void)Fail("dynamic texture update overlay list create failed", std::string(label));
            return false;
        }
        packet.draw_list = *list;
        auto rb = omega::app::detail::SdlGpuHostTestAccess::ReadbackMeshesForTesting(host, packet);
        if (!rb)
        {
            (void)Fail("dynamic texture update readback failed", rb.error());
            return false;
        }
        for (const auto px : *rb)
        {
            if (px != expected)
            {
                (void)Fail("dynamic texture update pixel mismatch", std::string(label));
                return false;
            }
        }
        return true;
    };

    // 1. Create dynamic transfer buffer at 16B.
    fill_solid(small_pixels, 255U, 0U, 0U);
    if (auto ok = host.UpdateRgba8Texture(*small_tex,
            {.width = kSmallExtent, .height = kSmallExtent, .pixels = small_pixels});
        !ok)
        return Fail("dynamic texture update step 1 failed", ok.error());
    if (!verify_texture_color(*small_tex, {255U, 0U, 0U, 255U}, "step1-red-16B"))
        return 1;

    // 2. Reuse dynamic transfer buffer at 16B.
    fill_solid(small_pixels, 0U, 255U, 0U);
    if (auto ok = host.UpdateRgba8Texture(*small_tex,
            {.width = kSmallExtent, .height = kSmallExtent, .pixels = small_pixels});
        !ok)
        return Fail("dynamic texture update step 2 failed", ok.error());
    if (!verify_texture_color(*small_tex, {0U, 255U, 0U, 255U}, "step2-green-16B"))
        return 1;

    // 3. Grow dynamic transfer buffer from 16B to 1024B.
    fill_solid(large_pixels, 0U, 0U, 255U);
    if (auto ok = host.UpdateRgba8Texture(*large_tex,
            {.width = kLargeExtent, .height = kLargeExtent, .pixels = large_pixels});
        !ok)
        return Fail("dynamic texture update step 3 failed", ok.error());
    if (!verify_texture_color(*large_tex, {0U, 0U, 255U, 255U}, "step3-blue-1024B"))
        return 1;

    // 4. Reuse 1024B dynamic transfer buffer for 16B update.
    fill_solid(small_pixels, 255U, 255U, 0U);
    if (auto ok = host.UpdateRgba8Texture(*small_tex,
            {.width = kSmallExtent, .height = kSmallExtent, .pixels = small_pixels});
        !ok)
        return Fail("dynamic texture update step 4 failed", ok.error());
    if (!verify_texture_color(*small_tex, {255U, 255U, 0U, 255U}, "step4-yellow-16B"))
        return 1;

    // 5. Reuse 1024B dynamic transfer buffer for 1024B update.
    fill_solid(large_pixels, 0U, 255U, 255U);
    if (auto ok = host.UpdateRgba8Texture(*large_tex,
            {.width = kLargeExtent, .height = kLargeExtent, .pixels = large_pixels});
        !ok)
        return Fail("dynamic texture update step 5 failed", ok.error());
    if (!verify_texture_color(*large_tex, {0U, 255U, 255U, 255U}, "step5-cyan-1024B"))
        return 1;

    // 6. Back-to-back alternating burst without WaitForIdle to verify cycle=true transfer reuse.
    for (std::uint32_t i = 0U; i < 4U; ++i)
    {
        const bool last = (i == 3U);
        fill_solid(small_pixels, last ? 255U : static_cast<std::uint8_t>(20U + i * 30U),
            0U, last ? 255U : 40U);
        if (auto ok = host.UpdateRgba8Texture(*small_tex,
                {.width = kSmallExtent, .height = kSmallExtent, .pixels = small_pixels});
            !ok)
            return Fail("dynamic texture update burst small failed", ok.error());
        fill_solid(large_pixels, last ? 255U : 50U,
            last ? 255U : static_cast<std::uint8_t>(30U + i * 25U), last ? 255U : 60U);
        if (auto ok = host.UpdateRgba8Texture(*large_tex,
                {.width = kLargeExtent, .height = kLargeExtent, .pixels = large_pixels});
            !ok)
            return Fail("dynamic texture update burst large failed", ok.error());
    }
    if (!verify_texture_color(*small_tex, {255U, 0U, 255U, 255U}, "burst-final-small-magenta") ||
        !verify_texture_color(*large_tex, {255U, 255U, 255U, 255U}, "burst-final-large-white"))
    {
        return 1;
    }

    const omega::app::GpuHostSnapshot after_updates = host.Snapshot();
    constexpr std::uint64_t kExpectedUpdates = 13U;
    constexpr std::uint64_t kExpectedUpdateBytes = 7U * kSmallBytes + 6U * kLargeBytes;
    if (after_updates.successful_updates != kExpectedUpdates ||
        after_updates.successful_update_logical_bytes != kExpectedUpdateBytes)
    {
        return Fail("dynamic texture update counters did not match expected totals");
    }

    // Dimension mismatch must still fail without mutating counters.
    if (host.UpdateRgba8Texture(*small_tex,
            {.width = kLargeExtent, .height = kLargeExtent, .pixels = large_pixels}) ||
        host.Snapshot() != after_updates)
    {
        return Fail("mismatched UpdateRgba8Texture was accepted or mutated counters");
    }

    packet.draw_list = {};
    if (!host.ReleaseTexture(*small_tex) || !host.ReleaseTexture(*large_tex) ||
        !host.ReleaseRenderMesh(*dummy_quad))
    {
        return Fail("dynamic texture update teardown release failed");
    }
    if (auto idle = host.WaitForIdle(); !idle)
        return Fail("dynamic texture update idle wait failed", idle.error());

    const omega::app::GpuHostSnapshot final = host.Snapshot();
    if (final.textures.resident_slots != 0U || final.textures.resident_logical_bytes != 0U ||
        !MeshPoolIsEmpty(final.meshes))
    {
        return Fail("dynamic texture update left residual GPU residency");
    }

    std::cout << "omega_sdl_gpu_mesh_smoke: dynamic texture update reuse passed driver=" << driver
              << " updates=" << final.successful_updates
              << " bytes=" << final.successful_update_logical_bytes << '\n';
    return 0;
}

// Multi-draw RecordMeshPass state-caching proof.
//
// Proves that pipeline, fragment-uniform (memcmp), and fragment-sampler caching in RecordMeshPass
// produces identical pixels across:
// 1. Consecutive draws sharing identical pipeline, fragment uniforms, texture, and sampler.
// 2. Pipeline switches between Textured OpaqueCutout, Flat Fill, Wireframe, AlphaBlend, Additive,
//    and returning to the exact same textured state after switching away.
// 3. Per-draw fragment uniform mutations (fog_enabled) and texture/sampler switches (Repeat/Clamp)
//    while keeping the same pipeline bound.
[[nodiscard]] int RunRecordMeshPassStateCacheCase(const omega::app::SdlPlatformService& platform)
{
    constexpr std::uint32_t kTextureExtent = 8U;
    constexpr std::size_t kTextureBytes =
        static_cast<std::size_t>(kTextureExtent) * kTextureExtent * 4U;
    constexpr std::uint64_t kQuadPositions = 4U;
    constexpr std::uint64_t kQuadIndices = 6U;
    constexpr std::uint64_t kFullQuadBytes = 4U * 12U + 6U * 4U + 4U * 8U + 4U * 12U;
    static_assert(kFullQuadBytes == 152U);

    auto created_host = omega::app::SdlGpuHost::Create(platform, false,
        omega::runtime::RenderTexturePoolConfig{
            .slot_capacity = 4U,
            .maximum_resident_logical_bytes = 4U * kTextureBytes,
        },
        omega::runtime::RenderMeshPoolConfig{
            .slot_capacity = 3U,
            .maximum_resident_positions = 3U * kQuadPositions,
            .maximum_resident_triangle_indices = 3U * kQuadIndices,
            .maximum_resident_logical_bytes = 3U * kFullQuadBytes,
        });
    if (!created_host)
        return Fail("state cache host creation failed", created_host.error());
    auto host = std::move(*created_host);
    const std::string driver(host.driver_name());

    constexpr std::array<omega::asset::Float3IR, 4U> unit_positions{
        omega::asset::Float3IR{.x = -1.0F, .y = -1.0F, .z = 0.2F},
        omega::asset::Float3IR{.x = 1.0F, .y = -1.0F, .z = 0.2F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 0.2F},
        omega::asset::Float3IR{.x = -1.0F, .y = 1.0F, .z = 0.2F},
    };
    constexpr std::array<std::array<float, 2U>, 4U> quad_uvs{
        std::array<float, 2U>{{0.0F, 0.0F}},
        std::array<float, 2U>{{1.0F, 0.0F}},
        std::array<float, 2U>{{1.0F, 1.0F}},
        std::array<float, 2U>{{0.0F, 1.0F}},
    };
    constexpr std::array<std::array<float, 2U>, 4U> wrap_uvs{
        std::array<float, 2U>{{1.25F, 0.5F}},
        std::array<float, 2U>{{1.25F, 0.5F}},
        std::array<float, 2U>{{1.25F, 0.5F}},
        std::array<float, 2U>{{1.25F, 0.5F}},
    };
    constexpr std::array<omega::asset::Float3IR, 4U> unit_colors{
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 1.0F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 1.0F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 1.0F},
        omega::asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 1.0F},
    };
    constexpr std::array<std::uint32_t, 6U> quad_indices{0U, 1U, 2U, 0U, 2U, 3U};

    auto flat_quad = host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
        .positions = unit_positions,
        .triangle_indices = quad_indices,
    });
    if (!flat_quad)
        return Fail("state cache flat quad upload failed", flat_quad.error());

    constexpr omega::asset::Matrix4x4IR kTL{
        .row_major = {
            0.5F, 0.0F, 0.0F, -0.5F,
            0.0F, 0.5F, 0.0F, 0.5F,
            0.0F, 0.0F, 1.0F, 0.0F,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
    constexpr omega::asset::Matrix4x4IR kTR{
        .row_major = {
            0.5F, 0.0F, 0.0F, 0.5F,
            0.0F, 0.5F, 0.0F, 0.5F,
            0.0F, 0.0F, 1.0F, 0.0F,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
    constexpr omega::asset::Matrix4x4IR kTRBehind{
        .row_major = {
            0.5F, 0.0F, 0.0F, 0.5F,
            0.0F, 0.5F, 0.0F, 0.5F,
            0.0F, 0.0F, 1.0F, 0.6F,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
    constexpr omega::asset::Matrix4x4IR kBL{
        .row_major = {
            0.5F, 0.0F, 0.0F, -0.5F,
            0.0F, 0.5F, 0.0F, -0.5F,
            0.0F, 0.0F, 1.0F, 0.0F,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
    constexpr omega::asset::Matrix4x4IR kBLInset{
        .row_major = {
            0.35F, 0.0F, 0.0F, -0.5F,
            0.0F, 0.35F, 0.0F, -0.5F,
            0.0F, 0.0F, 1.0F, 0.0F,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
    constexpr omega::asset::Matrix4x4IR kBR{
        .row_major = {
            0.5F, 0.0F, 0.0F, 0.5F,
            0.0F, 0.5F, 0.0F, -0.5F,
            0.0F, 0.0F, 1.0F, 0.0F,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
    constexpr omega::asset::Matrix4x4IR kTLw200{
        .row_major = {
            100.0F, 0.0F, 0.0F, -100.0F,
            0.0F, 100.0F, 0.0F, 100.0F,
            0.0F, 0.0F, 100.0F, 0.0F,
            0.0F, 0.0F, 0.0F, 200.0F,
        },
    };
    constexpr omega::asset::Matrix4x4IR kTRw200{
        .row_major = {
            100.0F, 0.0F, 0.0F, 100.0F,
            0.0F, 100.0F, 0.0F, 100.0F,
            0.0F, 0.0F, 100.0F, 0.0F,
            0.0F, 0.0F, 0.0F, 200.0F,
        },
    };

    auto packet_storage = std::make_unique<omega::runtime::RenderFramePacket>();
    omega::runtime::RenderFramePacket& packet = *packet_storage;
    const auto readback = [&](const std::span<const omega::runtime::RenderMeshDrawCommand> cmds) {
        if (!packet.mesh_draw_list.Assign(cmds))
        {
            return std::expected<std::array<omega::runtime::RenderClearColorRgba8, 64U>,
                std::string>(std::unexpected(std::string{"state cache draw-list assign failed"}));
        }
        return omega::app::detail::SdlGpuHostTestAccess::ReadbackMeshesForTesting(host, packet);
    };
    constexpr auto px_at = [](const auto& pixels, const std::size_t col,
                               const std::size_t row) noexcept {
        return pixels[row * 8U + col];
    };

    // Part 1 (all drivers): Fill -> Fill (cached) -> Wireframe -> Fill in one pass.
    packet.clear_color = {.red = 0U, .green = 0U, .blue = 0U, .alpha = 255U};
    const std::array flat_mixed_cmds{
        omega::runtime::RenderMeshDrawCommand{
            .mesh = *flat_quad,
            .object_to_clip = kTL,
            .color = {.red = 255U, .green = 0U, .blue = 0U, .alpha = 255U},
            .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
        },
        omega::runtime::RenderMeshDrawCommand{
            .mesh = *flat_quad,
            .object_to_clip = kTR,
            .color = {.red = 0U, .green = 255U, .blue = 0U, .alpha = 255U},
            .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
        },
        omega::runtime::RenderMeshDrawCommand{
            .mesh = *flat_quad,
            .object_to_clip = kBLInset,
            .color = {.red = 255U, .green = 255U, .blue = 0U, .alpha = 255U},
            .raster_mode = omega::runtime::RenderMeshRasterMode::Wireframe,
        },
        omega::runtime::RenderMeshDrawCommand{
            .mesh = *flat_quad,
            .object_to_clip = kBR,
            .color = {.red = 0U, .green = 0U, .blue = 255U, .alpha = 255U},
            .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
        },
    };
    auto flat_rb = readback(flat_mixed_cmds);
    if (!flat_rb)
        return Fail("state cache flat/wireframe readback failed", flat_rb.error());
    bool found_wireframe_yellow = false;
    for (std::size_t row = 4U; row < 8U; ++row)
    {
        for (std::size_t col = 0U; col < 4U; ++col)
        {
            const auto px = px_at(*flat_rb, col, row);
            if (px.red == 255U && px.green == 255U && px.blue == 0U && px.alpha == 255U)
                found_wireframe_yellow = true;
        }
    }
    if (px_at(*flat_rb, 1U, 1U) != omega::runtime::RenderClearColorRgba8{255U, 0U, 0U, 255U} ||
        px_at(*flat_rb, 5U, 1U) != omega::runtime::RenderClearColorRgba8{0U, 255U, 0U, 255U} ||
        px_at(*flat_rb, 5U, 5U) != omega::runtime::RenderClearColorRgba8{0U, 0U, 255U, 255U} ||
        !found_wireframe_yellow)
    {
        return Fail("state cache Fill->Fill->Wireframe->Fill pass produced wrong pixels");
    }

    // Part 2 (D3D12): Textured state cache across identical draws, pipeline switches,
    // fragment-uniform mutations, and texture/sampler transitions.
    if (driver == "direct3d12")
    {
        const auto make_solid = [](const std::uint8_t r, const std::uint8_t g,
                                   const std::uint8_t b, const std::uint8_t a) {
            std::array<std::byte, kTextureBytes> pixels{};
            for (std::size_t i = 0U; i < kTextureBytes; i += 4U)
            {
                pixels[i + 0U] = std::byte{r};
                pixels[i + 1U] = std::byte{g};
                pixels[i + 2U] = std::byte{b};
                pixels[i + 3U] = std::byte{a};
            }
            return pixels;
        };
        std::array<std::byte, kTextureBytes> split_rg_px{};
        for (std::uint32_t y = 0U; y < kTextureExtent; ++y)
        {
            for (std::uint32_t x = 0U; x < kTextureExtent; ++x)
            {
                const bool right = x >= kTextureExtent / 2U;
                const std::size_t off =
                    (static_cast<std::size_t>(y) * kTextureExtent + x) * 4U;
                split_rg_px[off + 0U] = right ? std::byte{0U} : std::byte{255U};
                split_rg_px[off + 1U] = right ? std::byte{255U} : std::byte{0U};
                split_rg_px[off + 2U] = std::byte{0U};
                split_rg_px[off + 3U] = std::byte{255U};
            }
        }
        const auto red_px = make_solid(255U, 0U, 0U, 255U);
        const auto white_px = make_solid(255U, 255U, 255U, 255U);
        const auto blend_red_px = make_solid(255U, 0U, 0U, 128U);

        auto red_tex = host.UploadRgba8Texture(
            {.width = kTextureExtent, .height = kTextureExtent, .pixels = red_px});
        auto white_tex = host.UploadRgba8Texture(
            {.width = kTextureExtent, .height = kTextureExtent, .pixels = white_px});
        auto blend_red_tex = host.UploadRgba8Texture(
            {.width = kTextureExtent, .height = kTextureExtent, .pixels = blend_red_px});
        auto split_rg_tex = host.UploadRgba8Texture(
            {.width = kTextureExtent, .height = kTextureExtent, .pixels = split_rg_px});
        auto tex_quad = host.UploadRenderMesh(
            {.positions = unit_positions,
             .triangle_indices = quad_indices,
             .uvs = quad_uvs,
             .vertex_colors = unit_colors},
            omega::app::TexturedMeshLighting::VertexOnly);
        auto wrap_quad = host.UploadRenderMesh(
            {.positions = unit_positions,
             .triangle_indices = quad_indices,
             .uvs = wrap_uvs,
             .vertex_colors = unit_colors},
            omega::app::TexturedMeshLighting::VertexOnly);
        if (!red_tex || !white_tex || !blend_red_tex || !split_rg_tex || !tex_quad || !wrap_quad)
            return Fail("state cache textured resource upload failed");

        // Subtest A: consecutive identical textured draws + mid-pass texture switch.
        packet.clear_color = {.red = 0U, .green = 0U, .blue = 0U, .alpha = 255U};
        packet.atmosphere = {};
        packet.atmosphere.fog_max_strength = 0.0F;
        const std::array identical_cmds{
            omega::runtime::RenderMeshDrawCommand{
                .mesh = *tex_quad,
                .object_to_clip = kTL,
                .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
                .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
                .texture = *red_tex,
                .fog_enabled = false,
            },
            omega::runtime::RenderMeshDrawCommand{
                .mesh = *tex_quad,
                .object_to_clip = kTR,
                .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
                .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
                .texture = *red_tex,
                .fog_enabled = false,
            },
            omega::runtime::RenderMeshDrawCommand{
                .mesh = *tex_quad,
                .object_to_clip = kBL,
                .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
                .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
                .texture = *white_tex,
                .fog_enabled = false,
            },
            omega::runtime::RenderMeshDrawCommand{
                .mesh = *tex_quad,
                .object_to_clip = kBR,
                .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
                .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
                .texture = *white_tex,
                .fog_enabled = false,
            },
        };
        auto rb_a = readback(identical_cmds);
        if (!rb_a)
            return Fail("state cache identical-draw readback failed", rb_a.error());
        const auto a_tl = px_at(*rb_a, 1U, 1U);
        const auto a_tr = px_at(*rb_a, 5U, 1U);
        const auto a_bl = px_at(*rb_a, 1U, 5U);
        const auto a_br = px_at(*rb_a, 5U, 5U);
        if (a_tl.red < 245U || a_tl.green > 4U || a_tr.red < 245U || a_tr.green > 4U ||
            a_bl.red < 245U || a_bl.green < 245U || a_bl.blue < 245U ||
            a_br.red < 245U || a_br.green < 245U || a_br.blue < 245U)
        {
            return Fail("state cache identical/switched textured draws rendered wrong colors");
        }

        // Subtest B: Textured -> Flat Fill -> Wireframe -> same Textured (must rebind) -> Clamp.
        const std::array rebind_cmds{
            omega::runtime::RenderMeshDrawCommand{
                .mesh = *tex_quad,
                .object_to_clip = kTL,
                .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
                .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
                .texture = *red_tex,
                .address_mode = omega::runtime::RenderMeshAddressMode::Repeat,
                .fog_enabled = false,
            },
            omega::runtime::RenderMeshDrawCommand{
                .mesh = *flat_quad,
                .object_to_clip = kTR,
                .color = {.red = 0U, .green = 255U, .blue = 255U, .alpha = 255U},
                .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
            },
            omega::runtime::RenderMeshDrawCommand{
                .mesh = *flat_quad,
                .object_to_clip = kTRBehind,
                .color = {.red = 255U, .green = 255U, .blue = 0U, .alpha = 255U},
                .raster_mode = omega::runtime::RenderMeshRasterMode::Wireframe,
            },
            omega::runtime::RenderMeshDrawCommand{
                .mesh = *tex_quad,
                .object_to_clip = kBL,
                .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
                .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
                .texture = *red_tex,
                .address_mode = omega::runtime::RenderMeshAddressMode::Repeat,
                .fog_enabled = false,
            },
            omega::runtime::RenderMeshDrawCommand{
                .mesh = *wrap_quad,
                .object_to_clip = kBR,
                .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
                .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
                .texture = *split_rg_tex,
                .address_mode = omega::runtime::RenderMeshAddressMode::Clamp,
                .fog_enabled = false,
            },
        };
        auto rb_b = readback(rebind_cmds);
        if (!rb_b)
            return Fail("state cache pipeline-rebind readback failed", rb_b.error());
        const auto b_tl = px_at(*rb_b, 1U, 1U);
        const auto b_tr = px_at(*rb_b, 5U, 1U);
        const auto b_bl = px_at(*rb_b, 1U, 5U);
        const auto b_br = px_at(*rb_b, 5U, 5U);
        if (b_tl.red < 245U || b_tl.green > 4U ||
            b_tr.red > 4U || b_tr.green < 245U || b_tr.blue < 245U ||
            b_bl.red < 245U || b_bl.green > 4U ||
            b_br.green < 245U || b_br.red > 4U)
        {
            return Fail(
                "state cache failed to rebind sampler/uniforms after flat+wireframe switch or Clamp switch");
        }

        // Subtest C: Fragment uniform change (fog_enabled true -> false) on same pipeline+texture,
        // followed by AlphaBlend -> Additive pipeline switches on the same translucent texture.
        packet.clear_color = {.red = 0U, .green = 0U, .blue = 200U, .alpha = 255U};
        packet.atmosphere = {};
        packet.atmosphere.fog_color = {.x = 0.0F, .y = 1.0F, .z = 0.0F};
        packet.atmosphere.fog_near = 100.0F;
        packet.atmosphere.fog_far = 200.0F;
        packet.atmosphere.fog_max_strength = 1.0F;
        const std::array blend_and_fog_cmds{
            omega::runtime::RenderMeshDrawCommand{
                .mesh = *tex_quad,
                .object_to_clip = kTLw200,
                .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
                .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
                .texture = *white_tex,
                .blend_mode = omega::runtime::RenderMeshBlendMode::OpaqueCutout,
                .fog_enabled = true,
            },
            omega::runtime::RenderMeshDrawCommand{
                .mesh = *tex_quad,
                .object_to_clip = kTRw200,
                .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
                .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
                .texture = *white_tex,
                .blend_mode = omega::runtime::RenderMeshBlendMode::OpaqueCutout,
                .fog_enabled = false,
            },
            omega::runtime::RenderMeshDrawCommand{
                .mesh = *tex_quad,
                .object_to_clip = kBL,
                .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
                .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
                .texture = *blend_red_tex,
                .blend_mode = omega::runtime::RenderMeshBlendMode::AlphaBlend,
                .fog_enabled = false,
            },
            omega::runtime::RenderMeshDrawCommand{
                .mesh = *tex_quad,
                .object_to_clip = kBR,
                .color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U},
                .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
                .texture = *blend_red_tex,
                .blend_mode = omega::runtime::RenderMeshBlendMode::Additive,
                .fog_enabled = false,
            },
        };
        auto rb_c = readback(blend_and_fog_cmds);
        if (!rb_c)
            return Fail("state cache fog/blend readback failed", rb_c.error());
        const auto c_tl = px_at(*rb_c, 1U, 1U);
        const auto c_tr = px_at(*rb_c, 5U, 1U);
        const auto c_bl = px_at(*rb_c, 1U, 5U);
        const auto c_br = px_at(*rb_c, 5U, 5U);
        if (c_tl.green < 245U || c_tl.red > 10U || c_tl.blue > 10U ||
            c_tr.red < 245U || c_tr.green < 245U || c_tr.blue < 245U ||
            c_bl.red < 105U || c_bl.red > 150U || c_bl.blue < 80U || c_bl.blue > 125U ||
            c_br.red < 105U || c_br.red > 150U || c_br.blue < 185U)
        {
            return Fail("state cache fog_enabled or AlphaBlend/Additive transition produced wrong pixels");
        }

        if (!host.ReleaseRenderMesh(*tex_quad) || !host.ReleaseRenderMesh(*wrap_quad) ||
            !host.ReleaseTexture(*red_tex) || !host.ReleaseTexture(*white_tex) ||
            !host.ReleaseTexture(*blend_red_tex) || !host.ReleaseTexture(*split_rg_tex))
        {
            return Fail("state cache textured resource release failed");
        }
    }

    if (!host.ReleaseRenderMesh(*flat_quad))
        return Fail("state cache flat quad release failed");
    if (auto idle = host.WaitForIdle(); !idle)
        return Fail("state cache idle wait failed", idle.error());

    const omega::app::GpuHostSnapshot final = host.Snapshot();
    if (final.meshes.resident_slots != 0U || final.meshes.resident_logical_bytes != 0U ||
        final.textures.resident_slots != 0U || final.textures.resident_logical_bytes != 0U)
    {
        return Fail("state cache test left residual GPU residency");
    }

    std::cout << "omega_sdl_gpu_mesh_smoke: RecordMeshPass state cache passed driver=" << driver
              << " flat_wireframe=passed"
              << (driver == "direct3d12" ? " textured_rebind_blend_fog=passed" : " textured=skipped")
              << '\n';
    return 0;
}
} // namespace

int main()
{
    auto created_platform = omega::app::SdlPlatformService::Create();
    if (!created_platform)
        return Fail("platform creation failed", created_platform.error());
    auto platform = std::move(*created_platform);

    // Runs first with its own host so only one GPU device is live at a time.
    if (const int uv_result = RunUvCheckerCase(platform); uv_result != 0)
        return uv_result;
    if (const int mip_result = RunExplicitMipCase(platform); mip_result != 0)
        return mip_result;
    if (const int vc_result = RunVertexColorModulationCase(platform); vc_result != 0)
        return vc_result;
    if (const int ac_result = RunAlphaCutoutRevealCase(platform); ac_result != 0)
        return ac_result;
    if (const int fog_result = RunAtmosphericDepthFogCase(platform); fog_result != 0)
        return fog_result;
    if (const int gs_result = RunPs2GsRenderingRulesCase(platform); gs_result != 0)
        return gs_result;
    if (const int vtx_result = RunInPlaceVertexUpdateCase(platform); vtx_result != 0)
        return vtx_result;
    if (const int dyn_tex_result = RunDynamicTextureUpdateReuseCase(platform); dyn_tex_result != 0)
        return dyn_tex_result;
    if (const int cache_result = RunRecordMeshPassStateCacheCase(platform); cache_result != 0)
        return cache_result;

    auto created_host = omega::app::SdlGpuHost::Create(platform, false,
        omega::runtime::RenderTexturePoolConfig{
            .slot_capacity = 1U,
            .maximum_resident_logical_bytes = 4U,
        },
        omega::runtime::RenderMeshPoolConfig{
            .slot_capacity = 1U,
            .maximum_resident_positions = 5U,
            .maximum_resident_triangle_indices = 3U,
            .maximum_resident_logical_bytes = 72U,
        });
    if (!created_host)
        return Fail("GPU host creation failed", created_host.error());
    auto host = std::move(*created_host);
    const std::string driver(host.driver_name());
    if (driver.empty())
        return Fail("GPU driver name is empty");

    const omega::app::GpuHostSnapshot initial = host.Snapshot();
    if (!MeshPoolIsEmpty(initial.meshes) || host.MeshSnapshot() != initial.meshes)
        return Fail("initial aggregate mesh residency is inconsistent");

    auto packet_storage = std::make_unique<omega::runtime::RenderFramePacket>();
    omega::runtime::RenderFramePacket& packet = *packet_storage;
    const auto assign_mesh_list = [](omega::runtime::RenderMeshDrawList& target,
                                      const std::span<const omega::runtime::RenderMeshDrawCommand> cmds) {
        auto list = omega::runtime::RenderMeshDrawList::Create(cmds);
        if (!list)
            return false;
        target = *list;
        return true;
    };
    auto empty_readback = omega::app::detail::SdlGpuHostTestAccess::
        ReadbackMeshesForTesting(host, packet);
    if (empty_readback || host.Snapshot() != initial)
        return Fail("empty mesh readback was accepted or mutated production state");

    omega::asset::SceneIR scene;
    scene.render_meshes.push_back(omega::asset::RenderMeshIR{
        .positions = {
            omega::asset::Float3IR{.x = -0.75F, .y = -0.75F, .z = 0.5F},
            omega::asset::Float3IR{.x = -0.75F, .y = -0.75F, .z = 0.5F},
            omega::asset::Float3IR{.x = -0.75F, .y = -0.75F, .z = 0.5F},
            omega::asset::Float3IR{.x = 0.75F, .y = -0.75F, .z = 0.5F},
            omega::asset::Float3IR{.x = 0.0F, .y = 0.75F, .z = 0.5F},
        },
        // The first three positions are degenerate. A visible readback therefore proves that the
        // indexed path selected positions 0, 3, and 4 instead of drawing the first three values.
        .triangle_indices = {0U, 3U, 4U},
    });
    scene.mesh_instances.push_back(omega::asset::SceneMeshInstanceIR{});

    constexpr std::array invalid_indices{0U, 3U, 5U};
    auto invalid_upload = host.UploadRenderMesh(omega::runtime::RenderMeshUploadView{
        .positions = std::span<const omega::asset::Float3IR>(
            scene.render_meshes.front().positions),
        .triangle_indices = invalid_indices,
    });
    if (invalid_upload || host.Snapshot() != initial)
        return Fail("out-of-range synthetic triangle index was accepted or mutated state");

    auto uploaded = host.UploadRenderMesh(scene.render_meshes.front());
    if (!uploaded)
        return Fail("SceneIR-owned mesh upload failed", uploaded.error());
    const omega::app::GpuHostSnapshot after_upload = host.Snapshot();
    if (after_upload.successful_mesh_uploads != 1U ||
        after_upload.successful_mesh_upload_logical_bytes != 72U ||
        after_upload.meshes.free_slots != 0U ||
        after_upload.meshes.resident_slots != 1U ||
        after_upload.meshes.resident_positions != 5U ||
        after_upload.meshes.resident_triangle_indices != 3U ||
        after_upload.meshes.resident_logical_bytes != 72U ||
        after_upload.meshes.reserved_slots != 0U)
    {
        return Fail("mesh upload counters or aggregate residency are inconsistent");
    }

    constexpr omega::runtime::RenderClearColorRgba8 opaque_black{
        .red = 0U,
        .green = 0U,
        .blue = 0U,
        .alpha = 255U,
    };
    constexpr omega::runtime::RenderClearColorRgba8 opaque_green{
        .red = 0U,
        .green = 255U,
        .blue = 0U,
        .alpha = 255U,
    };
    const omega::runtime::RenderMeshDrawCommand fill_command{
        .mesh = *uploaded,
        .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
        .color = {
            .red = 0U,
            .green = 255U,
            .blue = 0U,
            .alpha = 17U,
        },
        .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
    };
    const std::array fill_commands{fill_command};
    auto fill_draw_list = std::make_unique<omega::runtime::RenderMeshDrawList>();
    if (!assign_mesh_list(*fill_draw_list, fill_commands))
        return Fail("fill mesh draw-list creation failed");
    packet.clear_color = opaque_black;
    packet.mesh_draw_list = *fill_draw_list;

    const omega::app::GpuHostSnapshot before_readback = host.Snapshot();
    auto readback = omega::app::detail::SdlGpuHostTestAccess::
        ReadbackMeshesForTesting(host, packet);
    if (!readback)
        return Fail("indexed triangle readback failed", readback.error());
    std::size_t green_pixels = 0U;
    std::size_t black_pixels = 0U;
    std::size_t overlay_pixel_index = readback->size();
    for (std::size_t index = 0U; index < readback->size(); ++index)
    {
        const omega::runtime::RenderClearColorRgba8 pixel = (*readback)[index];
        if (pixel == opaque_green)
        {
            if (overlay_pixel_index == readback->size())
                overlay_pixel_index = index;
            ++green_pixels;
        }
        else if (pixel == opaque_black)
            ++black_pixels;
        else
            return Fail("indexed triangle readback contained an unexpected RGBA8 pixel");
    }
    if (green_pixels < 2U || black_pixels == 0U ||
        green_pixels + black_pixels != readback->size())
    {
        return Fail(
            "indexed triangle readback did not leave both overlay and survivor pixels");
    }
    if (host.Snapshot() != before_readback)
        return Fail("indexed triangle readback mutated production counters or residency");

    // Row-major, column-vector transform with unequal X/Y scales and translation into the lower
    // right clip quadrant. If the backend omits its row-to-column storage conversion, the final
    // column becomes a perspective W term and colored pixels escape this quadrant.
    constexpr omega::asset::Matrix4x4IR asymmetric_transform{
        .row_major = {
            0.4F, 0.0F, 0.0F, 0.5F,
            0.0F, 0.3F, 0.0F, -0.4F,
            0.0F, 0.0F, 1.0F, 0.0F,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
    auto transformed_command = fill_command;
    transformed_command.object_to_clip = asymmetric_transform;
    const std::array transformed_commands{transformed_command};
    if (!assign_mesh_list(packet.mesh_draw_list, transformed_commands))
        return Fail("asymmetric transform draw-list creation failed");
    auto transformed_readback = omega::app::detail::SdlGpuHostTestAccess::
        ReadbackMeshesForTesting(host, packet);
    if (!transformed_readback)
        return Fail("asymmetric transform readback failed", transformed_readback.error());
    std::size_t transformed_green_pixels = 0U;
    for (std::size_t index = 0U; index < transformed_readback->size(); ++index)
    {
        const omega::runtime::RenderClearColorRgba8 pixel =
            (*transformed_readback)[index];
        if (pixel == opaque_green)
        {
            ++transformed_green_pixels;
            const std::size_t row = index / 8U;
            const std::size_t column = index % 8U;
            if (row < 4U || column < 4U)
            {
                return Fail(
                    "asymmetric transform escaped its expected lower-right quadrant");
            }
        }
        else if (pixel != opaque_black)
        {
            return Fail("asymmetric transform readback contained an unexpected RGBA8 pixel");
        }
    }
    if (transformed_green_pixels == 0U)
        return Fail("asymmetric transform readback produced no colored pixels");
    if (host.Snapshot() != before_readback)
        return Fail("asymmetric transform readback mutated production counters or residency");

    // Depth-occlusion proof: submit NEAR first, FAR second over identical XY coverage so
    // submission order and depth order disagree. A far-only control pass first establishes the
    // exact pixel set the far layer paints so the ordered pass cannot pass trivially.
    constexpr omega::runtime::RenderClearColorRgba8 opaque_near_red{
        .red = 255U,
        .green = 0U,
        .blue = 0U,
        .alpha = 255U,
    };
    constexpr omega::runtime::RenderClearColorRgba8 opaque_far_blue{
        .red = 0U,
        .green = 0U,
        .blue = 255U,
        .alpha = 255U,
    };
    constexpr omega::asset::Matrix4x4IR near_depth_transform{
        .row_major = {
            1.0F, 0.0F, 0.0F, 0.0F,
            0.0F, 1.0F, 0.0F, 0.0F,
            0.0F, 0.0F, 1.0F, -0.25F,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
    constexpr omega::asset::Matrix4x4IR far_depth_transform{
        .row_major = {
            1.0F, 0.0F, 0.0F, 0.0F,
            0.0F, 1.0F, 0.0F, 0.0F,
            0.0F, 0.0F, 1.0F, 0.25F,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
    auto near_depth_command = fill_command;
    near_depth_command.object_to_clip = near_depth_transform;
    near_depth_command.color = omega::runtime::RenderMeshColorRgba8{
        .red = 255U,
        .green = 0U,
        .blue = 0U,
        .alpha = 255U,
    };
    auto far_depth_command = fill_command;
    far_depth_command.object_to_clip = far_depth_transform;
    far_depth_command.color = omega::runtime::RenderMeshColorRgba8{
        .red = 0U,
        .green = 0U,
        .blue = 255U,
        .alpha = 255U,
    };

    const std::array far_only_commands{far_depth_command};
    if (!assign_mesh_list(packet.mesh_draw_list, far_only_commands))
        return Fail("far-only depth control draw-list creation failed");
    auto far_only_readback = omega::app::detail::SdlGpuHostTestAccess::
        ReadbackMeshesForTesting(host, packet);
    if (!far_only_readback)
        return Fail("far-only depth control readback failed", far_only_readback.error());
    std::array<bool, 64U> covered_by_far_layer{};
    std::size_t far_control_pixels = 0U;
    for (std::size_t index = 0U; index < far_only_readback->size(); ++index)
    {
        const omega::runtime::RenderClearColorRgba8 pixel = (*far_only_readback)[index];
        if (pixel == opaque_far_blue)
        {
            covered_by_far_layer[index] = true;
            ++far_control_pixels;
        }
        else if (pixel != opaque_black)
            return Fail("far-only depth control readback contained an unexpected RGBA8 pixel");
    }
    if (far_control_pixels < 8U)
        return Fail("far-only depth control covered too few pixels to prove depth ordering");
    if (host.Snapshot() != before_readback)
        return Fail("far-only depth control readback mutated production counters or residency");

    const std::array depth_ordered_commands{near_depth_command, far_depth_command};
    if (!assign_mesh_list(packet.mesh_draw_list, depth_ordered_commands))
        return Fail("near-then-far depth draw-list creation failed");
    auto depth_readback = omega::app::detail::SdlGpuHostTestAccess::
        ReadbackMeshesForTesting(host, packet);
    if (!depth_readback)
        return Fail("near-then-far depth readback failed", depth_readback.error());
    std::size_t depth_near_pixels = 0U;
    for (std::size_t index = 0U; index < depth_readback->size(); ++index)
    {
        const omega::runtime::RenderClearColorRgba8 pixel = (*depth_readback)[index];
        if (pixel == opaque_far_blue)
        {
            return Fail(
                "the far mesh painted over the near mesh: the depth test or the depth-stencil "
                "target is not active for the mesh pass");
        }
        if (covered_by_far_layer[index])
        {
            if (pixel != opaque_near_red)
            {
                return Fail(
                    "a pixel covered by both depth layers did not keep the near mesh color");
            }
            ++depth_near_pixels;
        }
        else if (pixel != opaque_black && pixel != opaque_near_red)
            return Fail("near-then-far depth readback contained an unexpected RGBA8 pixel");
    }
    if (depth_near_pixels != far_control_pixels)
        return Fail("the near mesh did not cover the whole region the far mesh covers");
    if (host.Snapshot() != before_readback)
        return Fail("near-then-far depth readback mutated production counters or residency");

    packet.mesh_draw_list = *fill_draw_list;

    constexpr omega::runtime::RenderClearColorRgba8 opaque_blue{
        .red = 0U,
        .green = 0U,
        .blue = 255U,
        .alpha = 255U,
    };
    constexpr std::array<std::byte, 4U> overlay_pixels{
        std::byte{0U}, std::byte{0U}, std::byte{255U}, std::byte{255U}};
    auto overlay_texture = host.UploadRgba8Texture(
        omega::runtime::Rgba8TextureUploadView{
            .width = 1U,
            .height = 1U,
            .pixels = overlay_pixels,
        });
    if (!overlay_texture)
        return Fail("mesh overlay texture upload failed", overlay_texture.error());

    constexpr std::uint32_t kReadbackExtent = 8U;
    static_assert(omega::runtime::kNormalizedRenderExtent % kReadbackExtent == 0U);
    constexpr std::uint32_t kPixelSpan =
        omega::runtime::kNormalizedRenderExtent / kReadbackExtent;
    const std::uint32_t overlay_row =
        static_cast<std::uint32_t>(overlay_pixel_index / kReadbackExtent);
    const std::uint32_t overlay_column =
        static_cast<std::uint32_t>(overlay_pixel_index % kReadbackExtent);
    constexpr omega::runtime::RenderSourceRectQ16 full_source{
        .left = 0U,
        .top = 0U,
        .right = omega::runtime::kNormalizedRenderExtent,
        .bottom = omega::runtime::kNormalizedRenderExtent,
    };
    const std::array overlay_commands{
        omega::runtime::RenderTextureBlitCommand{
            .texture = *overlay_texture,
            .source = full_source,
            .destination = omega::runtime::RenderTargetRectQ16{
                .left = overlay_column * kPixelSpan,
                .top = overlay_row * kPixelSpan,
                .right = (overlay_column + 1U) * kPixelSpan,
                .bottom = (overlay_row + 1U) * kPixelSpan,
            },
            .fit_mode = omega::runtime::RenderTextureFitMode::Stretch,
            .filter_mode = omega::runtime::RenderTextureFilterMode::Nearest,
        },
    };
    auto overlay_draw_list =
        omega::runtime::RenderDrawList::Create(overlay_commands);
    if (!overlay_draw_list)
        return Fail("mesh overlay draw-list creation failed");
    packet.draw_list = *overlay_draw_list;
    const omega::app::GpuHostSnapshot before_overlay_readback = host.Snapshot();
    auto overlay_readback = omega::app::detail::SdlGpuHostTestAccess::
        ReadbackMeshesForTesting(host, packet);
    if (!overlay_readback)
        return Fail("mesh plus texture overlay readback failed", overlay_readback.error());
    std::size_t surviving_green_pixels = 0U;
    for (std::size_t index = 0U; index < overlay_readback->size(); ++index)
    {
        if (index == overlay_pixel_index)
        {
            if ((*overlay_readback)[index] != opaque_blue)
                return Fail("texture overlay did not replace its selected mesh pixel");
            continue;
        }
        if ((*overlay_readback)[index] != (*readback)[index])
            return Fail("texture overlay changed a pixel outside its exact destination");
        if ((*overlay_readback)[index] == opaque_green)
            ++surviving_green_pixels;
    }
    if (surviving_green_pixels != green_pixels - 1U)
        return Fail("mesh pixels did not survive around the ordered texture overlay");
    if (host.Snapshot() != before_overlay_readback)
        return Fail("mesh overlay readback mutated production counters or residency");
    packet.draw_list = {};
    auto released_overlay = host.ReleaseTexture(*overlay_texture);
    if (!released_overlay)
        return Fail("mesh overlay texture release failed", released_overlay.error());

    if (!RenderUntil(host, packet,
            [](const omega::app::GpuHostSnapshot& snapshot)
            {
                return snapshot.mesh_submissions == 1U &&
                       snapshot.successful_mesh_draws == 1U;
            },
            "fill mesh"))
    {
        return 1;
    }

    const omega::runtime::RenderMeshDrawCommand wireframe_command{
        .mesh = *uploaded,
        .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
        .color = {
            .red = 0U,
            .green = 255U,
            .blue = 255U,
            .alpha = 255U,
        },
        .raster_mode = omega::runtime::RenderMeshRasterMode::Wireframe,
    };
    const std::array wireframe_commands{wireframe_command};
    auto wireframe_draw_list = std::make_unique<omega::runtime::RenderMeshDrawList>();
    if (!assign_mesh_list(*wireframe_draw_list, wireframe_commands))
        return Fail("wireframe mesh draw-list creation failed");
    packet.mesh_draw_list = *wireframe_draw_list;
    if (!RenderUntil(host, packet,
            [](const omega::app::GpuHostSnapshot& snapshot)
            {
                return snapshot.mesh_submissions == 2U &&
                       snapshot.successful_mesh_draws == 2U;
            },
            "wireframe mesh"))
    {
        return 1;
    }

    if (!RenderAlternatingMeshBurst(
            host, packet, *fill_draw_list, *wireframe_draw_list))
    {
        return 1;
    }

    auto released = host.ReleaseRenderMesh(*uploaded);
    if (!released)
        return Fail("mesh release failed", released.error());
    const omega::app::GpuHostSnapshot after_release = host.Snapshot();
    if (after_release.successful_mesh_releases != 1U ||
        !MeshPoolIsEmpty(after_release.meshes))
    {
        return Fail("mesh release did not restore zero-residual residency");
    }

    auto stale_render = host.RenderFrame(packet);
    omega::app::GpuHostSnapshot expected_stale = after_release;
    ++expected_stale.rejected_nondefault_mesh_handles;
    if (stale_render || host.Snapshot() != expected_stale)
        return Fail("released mesh generation was accepted or mutated unrelated state");

    auto reused = host.UploadRenderMesh(scene.render_meshes.front());
    if (!reused)
        return Fail("mesh slot reuse upload failed", reused.error());
    if (reused->pool_identity != uploaded->pool_identity ||
        reused->slot_index != uploaded->slot_index ||
        reused->generation == uploaded->generation || reused->generation == 0U)
    {
        return Fail("mesh slot was not reused with a fresh generation");
    }
    auto released_reused = host.ReleaseRenderMesh(*reused);
    if (!released_reused)
        return Fail("reused mesh release failed", released_reused.error());
    auto idle = host.WaitForIdle();
    if (!idle)
        return Fail("final GPU idle wait failed", idle.error());

    const omega::app::GpuHostSnapshot final = host.Snapshot();
    if (final.successful_mesh_uploads != 2U ||
        final.successful_mesh_upload_logical_bytes != 144U ||
        final.successful_mesh_releases != 2U || final.mesh_submissions != 66U ||
        final.successful_mesh_draws != 66U ||
        final.rejected_nondefault_mesh_handles != 1U ||
        final.frame_submissions != 66U + final.unavailable_swapchain_submissions ||
        final.successful_uploads != 1U ||
        final.successful_upload_logical_bytes != 4U ||
        final.successful_releases != 1U || !TexturePoolIsEmpty(final.textures) ||
        final.blit_submissions != 0U || final.successful_blit_draws != 0U ||
        final.clear_submissions != 0U || !MeshPoolIsEmpty(final.meshes))
    {
        return Fail("final mesh counters or zero-residual residency are inconsistent");
    }

    std::cout << "omega_sdl_gpu_mesh_smoke: passed driver=" << driver
              << " uploads=2 releases=2 mesh_frames=66 mesh_draws=66 colored_pixels="
              << green_pixels << " transformed_pixels=" << transformed_green_pixels
              << " depth_occluded_pixels=" << depth_near_pixels
              << " surviving_overlay_pixels=" << surviving_green_pixels
              << " unavailable="
              << final.unavailable_swapchain_submissions << '\n';
    return 0;
}
