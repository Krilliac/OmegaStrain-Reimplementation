#pragma once

#include "omega/runtime/render_draw_list.h"
#include "omega/runtime/render_mesh_draw_list.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <type_traits>

namespace omega::runtime
{
// Renderer-neutral project-owned clear value. All byte combinations are valid; this assigns no
// blending, color-space, retail-format, or serialized-wire semantics.
struct RenderClearColorRgba8
{
    std::uint8_t red = 0U;
    std::uint8_t green = 0U;
    std::uint8_t blue = 0U;
    std::uint8_t alpha = 0U;

    friend constexpr bool operator==(
        const RenderClearColorRgba8&, const RenderClearColorRgba8&) noexcept = default;
};

inline constexpr RenderClearColorRgba8 kDefaultRenderClearColor{
    .red = 4U,
    .green = 5U,
    .blue = 10U,
    .alpha = 255U,
};

static_assert(sizeof(RenderClearColorRgba8) == 4U);
static_assert(std::is_trivially_copyable_v<RenderClearColorRgba8>);
static_assert(std::is_standard_layout_v<RenderClearColorRgba8>);

// Renderer-neutral point light descriptor copied with RenderSceneAtmosphere.
struct RenderScenePointLight
{
    asset::Float3IR position{};
    float inner_radius = 0.0F;
    asset::Float3IR color_rgb{};
    float outer_radius = 0.0F;

    friend constexpr bool operator==(
        const RenderScenePointLight&, const RenderScenePointLight&) noexcept = default;
};

static_assert(sizeof(RenderScenePointLight) == 32U);
static_assert(std::is_trivially_copyable_v<RenderScenePointLight>);
static_assert(std::is_standard_layout_v<RenderScenePointLight>);

inline constexpr std::size_t kMaxRenderScenePointLights = 4U;

// Renderer-neutral scene fog, key-light, point-light, and alpha-cutout parameters copied with the
// frame. Default values match the diagnostic textured-mesh shader bit-for-bit; data-driven level
// scenes override these from decoded level environment/light descriptors and hardware-calibrated
// rules.
struct RenderSceneAtmosphere
{
    asset::Float3IR fog_color{.x = 0.047F, .y = 0.063F, .z = 0.094F};
    float fog_near = 95.0F;
    float fog_far = 360.0F;
    float fog_max_strength = 0.65F;
    asset::Float3IR key_light_direction{.x = 0.4F, .y = 0.9F, .z = 0.3F};
    float alpha_cutout_threshold = 0.25F;
    std::array<RenderScenePointLight, kMaxRenderScenePointLights> point_lights{};
    std::uint32_t point_light_count = 0U;
    asset::Float3IR camera_world_position{};
    float enhanced_lighting_strength = 0.0F;
    float filmic_tonemap_strength = 0.0F;
    std::uint32_t internal_render_scale_percent = 100U;
    bool anisotropic_filtering = false;
    std::uint8_t padding_enhanced[3]{};

    friend constexpr bool operator==(
        const RenderSceneAtmosphere&, const RenderSceneAtmosphere&) noexcept = default;
};

static_assert(std::is_trivially_copyable_v<RenderSceneAtmosphere>);
static_assert(std::is_standard_layout_v<RenderSceneAtmosphere>);

// Owned renderer-neutral value copied at the game/render boundary. It contains only project-owned
// host state; no component pointers, retail-format views, SDL types, or reloadable vtables escape
// with it. The current same-thread host consumes it synchronously, but the ownership contract also
// permits a future render queue to move complete immutable copies.
struct RenderFramePacket
{
    std::uint64_t rendered_frame_index = 0;
    std::uint64_t completed_simulation_steps = 0;
    std::chrono::nanoseconds simulated_time{0};
    std::uint32_t alive_entities = 0;
    // Explicit project-owned target clear policy copied with the frame.
    RenderClearColorRgba8 clear_color = kDefaultRenderClearColor;
    // Data-driven scene fog, key-light, and alpha-cutout parameters for textured mesh draws.
    RenderSceneAtmosphere atmosphere{};
    // Owned fixed command value. Commands do not pin texture generations; the current synchronous
    // caller keeps every referenced texture resident through consumption.
    RenderDrawList draw_list;
    // Owned fixed indexed-mesh command value. It defaults empty so callers which publish only the
    // existing clear/texture presentation retain exactly that behavior. Commands do not pin mesh
    // generations; the synchronous caller keeps every referenced mesh resident through consumption.
    RenderMeshDrawList mesh_draw_list;
};

static_assert(std::is_trivially_copyable_v<RenderFramePacket>);
static_assert(std::is_standard_layout_v<RenderFramePacket>);
} // namespace omega::runtime
