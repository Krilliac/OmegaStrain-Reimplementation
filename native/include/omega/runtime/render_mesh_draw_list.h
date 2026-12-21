#pragma once

#include "omega/asset/geometry_ir.h"
#include "omega/runtime/render_mesh.h"
#include "omega/runtime/render_texture.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <type_traits>

namespace omega::runtime
{
// The largest measured mounted scene asks for 715 material batches before
// local actors and overlays. Keep the per-frame packet bounded and inline.
inline constexpr std::size_t kMaximumRenderMeshDrawsPerFrame = 768U;

// Project-owned constant mesh color. All byte combinations are valid and assign no retail material,
// lighting, blending, or color-space semantics.
struct RenderMeshColorRgba8
{
    std::uint8_t red = 0U;
    std::uint8_t green = 0U;
    std::uint8_t blue = 0U;
    std::uint8_t alpha = 0U;

    friend constexpr bool operator==(
        const RenderMeshColorRgba8&, const RenderMeshColorRgba8&) noexcept = default;
};

enum class RenderMeshRasterMode : std::uint8_t
{
    Fill = 0U,
    Wireframe = 1U,
};

enum class RenderMeshBlendMode : std::uint8_t
{
    OpaqueCutout = 0U,
    AlphaBlend = 1U,
    Additive = 2U,
    Subtractive = 3U,
};

enum class RenderMeshAddressMode : std::uint8_t
{
    Repeat = 0U,
    Clamp = 1U,
};

// Owned renderer-neutral value; copying and moving preserve all fields. No thread affinity;
// mutation requires exclusive access. Radius zero disables the effect; a positive radius uses
// the object-space center and radius on textured fills only. All components must be finite.
struct RenderMeshCutoutFade
{
    asset::Float3IR center{};
    float radius = 0.0F;

    friend constexpr bool operator==(
        const RenderMeshCutoutFade&, const RenderMeshCutoutFade&) noexcept = default;
};

struct RenderMeshDrawCommand
{
    RenderMeshHandle mesh;
    asset::Matrix4x4IR object_to_clip;
    RenderMeshColorRgba8 color;
    RenderMeshRasterMode raster_mode = RenderMeshRasterMode::Fill;
    // Optional albedo texture sampled with the mesh's per-vertex UV attribute.
    // A default (invalid) handle selects the flat solid-color mesh pipeline; a
    // valid handle selects the textured pipeline when available (fail-soft to
    // flat when unavailable). The caller keeps the referenced texture generation
    // resident through synchronous consumption, matching mesh lifetime rules.
    RenderTextureHandle texture{};
    RenderMeshCutoutFade cutout_fade{};
    RenderMeshBlendMode blend_mode = RenderMeshBlendMode::OpaqueCutout;
    RenderMeshAddressMode address_mode = RenderMeshAddressMode::Repeat;
    bool fog_enabled = true;
    asset::Float3IR world_origin{};
    float normal_yaw_radians = 0.0F;
    bool spherical_reflection_uv = false;
    bool unlit_sky = false;
    // A precomposited opaque backdrop uses its RGB even where alpha is zero.
    bool disable_alpha_cutout = false;

    friend constexpr bool operator==(
        const RenderMeshDrawCommand&, const RenderMeshDrawCommand&) noexcept = default;
};

enum class RenderMeshDrawListErrorCode
{
    CapacityExceeded,
    InvalidMeshHandle,
    NonFiniteTransform,
    InvalidRasterMode,
    InvalidCutoutFade,
    InvalidBlendMode,
    InvalidAddressMode,
};

[[nodiscard]] constexpr std::string_view RenderMeshDrawListErrorCodeName(
    const RenderMeshDrawListErrorCode code) noexcept
{
    switch (code)
    {
    case RenderMeshDrawListErrorCode::CapacityExceeded:
        return "capacity-exceeded";
    case RenderMeshDrawListErrorCode::InvalidMeshHandle:
        return "invalid-mesh-handle";
    case RenderMeshDrawListErrorCode::NonFiniteTransform:
        return "non-finite-transform";
    case RenderMeshDrawListErrorCode::InvalidRasterMode:
        return "invalid-raster-mode";
    case RenderMeshDrawListErrorCode::InvalidCutoutFade:
        return "invalid-cutout-fade";
    case RenderMeshDrawListErrorCode::InvalidBlendMode:
        return "invalid-blend-mode";
    case RenderMeshDrawListErrorCode::InvalidAddressMode:
        return "invalid-address-mode";
    }
    return "unknown";
}

[[nodiscard]] constexpr std::string_view RenderMeshDrawListErrorMessage(
    const RenderMeshDrawListErrorCode code) noexcept
{
    switch (code)
    {
    case RenderMeshDrawListErrorCode::CapacityExceeded:
        return "render mesh draw list command capacity is exceeded";
    case RenderMeshDrawListErrorCode::InvalidMeshHandle:
        return "render mesh draw list handle is invalid";
    case RenderMeshDrawListErrorCode::NonFiniteTransform:
        return "render mesh draw list transform is non-finite";
    case RenderMeshDrawListErrorCode::InvalidRasterMode:
        return "render mesh draw list raster mode is invalid";
    case RenderMeshDrawListErrorCode::InvalidCutoutFade:
        return "render mesh draw list cutout fade is invalid";
    case RenderMeshDrawListErrorCode::InvalidBlendMode:
        return "render mesh draw list blend mode is invalid";
    case RenderMeshDrawListErrorCode::InvalidAddressMode:
        return "render mesh draw list address mode is invalid";
    }
    return "render mesh draw list error is unknown";
}

struct RenderMeshDrawListError
{
    RenderMeshDrawListErrorCode code = RenderMeshDrawListErrorCode::CapacityExceeded;
    std::string_view message = RenderMeshDrawListErrorMessage(code);
};

namespace detail
{
struct RenderMeshDrawListTestAccess;
}

// Fixed owned renderer-neutral draw value. Commands retain generation identities but do not pin
// resources; the caller keeps referenced mesh generations resident through synchronous consumption.
class RenderMeshDrawList final
{
public:
    // Clears complete backing storage, including padding, so inactive commands never retain an
    // earlier handle or transform when the list is copied as raw bytes.
    RenderMeshDrawList() noexcept;

    [[nodiscard]] static std::expected<RenderMeshDrawList, RenderMeshDrawListError> Create(
        std::span<const RenderMeshDrawCommand> commands) noexcept;

    // [exclusive access] Validate the entire span before replacement. Failure
    // leaves this list intact. Accepts a subspan of the current commands,
    // owns the result, clears inactive slots and needs no second draw list.
    [[nodiscard]] std::expected<void, RenderMeshDrawListError> Assign(
        std::span<const RenderMeshDrawCommand> commands) noexcept;

    [[nodiscard]] std::span<const RenderMeshDrawCommand> commands() const noexcept
    {
        return {commands_.data(), static_cast<std::size_t>(count_)};
    }

    [[nodiscard]] std::uint32_t size() const noexcept { return count_; }
    [[nodiscard]] bool empty() const noexcept { return count_ == 0U; }

private:
    friend struct detail::RenderMeshDrawListTestAccess;

    std::array<RenderMeshDrawCommand, kMaximumRenderMeshDrawsPerFrame> commands_{};
    std::uint32_t count_ = 0U;
};

// [any thread; reentrant] Conservatively tests an object-space axis-aligned box against this
// project's Direct3D homogeneous clip volume. The matrix follows the existing row-major,
// column-vector convention: -w <= x <= w, -w <= y <= w, and 0 <= z <= w.
//
// The predicate rejects only when every transformed corner lies strictly outside the same plane.
// It therefore may retain an invisible box, but never rejects one whose bounds intersect the clip
// volume. No perspective divide, allocation, renderer state, or GPU resource is involved.
//
// Non-finite inputs and inverted bounds fail soft to visible. Zero-extent bounds are valid.
[[nodiscard]] bool IsBoxPossiblyVisible(const asset::Matrix4x4IR& object_to_clip,
    const asset::Float3IR& minimum, const asset::Float3IR& maximum) noexcept;

static_assert(sizeof(RenderMeshColorRgba8) == 4U);
static_assert(std::is_trivially_copyable_v<RenderMeshColorRgba8>);
static_assert(std::is_standard_layout_v<RenderMeshColorRgba8>);
static_assert(sizeof(RenderMeshRasterMode) == 1U);
static_assert(sizeof(RenderMeshBlendMode) == 1U);
static_assert(sizeof(RenderMeshAddressMode) == 1U);
static_assert(std::is_trivially_copyable_v<RenderMeshCutoutFade>);
static_assert(std::is_standard_layout_v<RenderMeshCutoutFade>);
static_assert(std::is_trivially_copyable_v<RenderMeshDrawCommand>);
static_assert(std::is_standard_layout_v<RenderMeshDrawCommand>);
static_assert(std::is_trivially_copyable_v<RenderMeshDrawList>);
static_assert(std::is_standard_layout_v<RenderMeshDrawList>);
} // namespace omega::runtime
