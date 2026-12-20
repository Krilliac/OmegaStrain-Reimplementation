#include "omega/runtime/render_mesh_draw_list.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iostream>
#include <limits>
#include <memory>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace omega::runtime::detail
{
struct RenderMeshDrawListTestAccess final
{
    static const auto& Storage(const RenderMeshDrawList& list) noexcept
    {
        return list.commands_;
    }
};
} // namespace omega::runtime::detail

namespace
{
using omega::asset::Float3IR;
using omega::asset::Matrix4x4IR;
using omega::runtime::IsBoxPossiblyVisible;
using omega::runtime::RenderMeshAddressMode;
using omega::runtime::RenderMeshBlendMode;
using omega::runtime::RenderMeshColorRgba8;
using omega::runtime::RenderMeshCutoutFade;
using omega::runtime::RenderMeshDrawCommand;
using omega::runtime::RenderMeshDrawList;
using omega::runtime::RenderMeshDrawListError;
using omega::runtime::RenderMeshDrawListErrorCode;
using omega::runtime::RenderMeshHandle;
using omega::runtime::RenderMeshRasterMode;

int failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

template <typename Value>
void CheckError(const std::expected<Value, RenderMeshDrawListError>& result,
    const RenderMeshDrawListErrorCode code, const std::string_view message)
{
    Check(!result && result.error().code == code &&
              result.error().message == omega::runtime::RenderMeshDrawListErrorMessage(code),
        message);
}

[[nodiscard]] constexpr RenderMeshHandle Handle(const std::uint32_t index = 0U) noexcept
{
    return RenderMeshHandle{
        .pool_identity = 7U,
        .generation = 11U,
        .slot_index = index,
    };
}

[[nodiscard]] constexpr RenderMeshDrawCommand Command(const std::uint32_t index = 0U,
    const RenderMeshRasterMode raster_mode = RenderMeshRasterMode::Fill) noexcept
{
    return RenderMeshDrawCommand{
        .mesh = Handle(index),
        .object_to_clip = omega::asset::kIdentityMatrix4x4IR,
        .color = {
            .red = static_cast<std::uint8_t>(index),
            .green = 20U,
            .blue = 30U,
            .alpha = 255U,
        },
        .raster_mode = raster_mode,
    };
}

void CheckTransactionalAssignment()
{
    using omega::runtime::detail::RenderMeshDrawListTestAccess;
    auto list = std::make_unique<RenderMeshDrawList>();
    const std::array initial{Command(1), Command(2), Command(3)};
    Check(list->Assign(initial).has_value(), "draws can be assigned into existing storage");
    auto broken = initial;
    broken[0] = Command(7);
    broken[2].mesh = {};
    CheckError(list->Assign(broken), RenderMeshDrawListErrorCode::InvalidMeshHandle,
        "late invalid draw rejects the entire update");
    Check(std::ranges::equal(list->commands(), initial), "no prefix survives failed assignment");
    const std::vector<RenderMeshDrawCommand> overflow(
        omega::runtime::kMaximumRenderMeshDrawsPerFrame + 1U, Command());
    CheckError(list->Assign(overflow), RenderMeshDrawListErrorCode::CapacityExceeded,
        "in-place update checks capacity");
    Check(std::ranges::equal(list->commands(), initial), "overflow preserves previous commands");
    Check(list->Assign(list->commands().subspan(1)).has_value() &&
              std::ranges::equal(list->commands(), std::span{initial}.subspan(1)),
        "overlapping subspan is copied before clearing inactive commands");
    const auto storage = std::as_bytes(std::span{RenderMeshDrawListTestAccess::Storage(*list)});
    const auto zero = [](const std::byte b) { return b == std::byte{0}; };
    Check(std::ranges::all_of(storage.subspan(list->commands().size_bytes()), zero),
        "shorter update clears retired handles, transforms and padding");
    Check(list->Assign({}).has_value() && list->empty() && std::ranges::all_of(storage, zero),
        "empty assignment retires every command");
}

void CheckOptionalTexture()
{
    // The default draw command carries an invalid texture handle, selecting the
    // flat pipeline; a valid handle round-trips through the draw list unchanged
    // so the textured mesh pipeline can be selected per draw.
    Check(!RenderMeshDrawCommand{}.texture.valid(),
        "a default mesh draw command has no (flat) texture");

    RenderMeshDrawCommand textured = Command(0U);
    textured.texture = omega::runtime::RenderTextureHandle{
        .pool_identity = 3U,
        .generation = 5U,
        .slot_index = 9U,
    };
    Check(textured.texture.valid(), "an assigned texture handle is valid");

    const std::array<RenderMeshDrawCommand, 1U> caller{textured};
    auto created = RenderMeshDrawList::Create(caller);
    Check(created && created->size() == 1U &&
              created->commands()[0].texture == textured.texture &&
              created->commands()[0] == textured,
        "a textured mesh draw command round-trips its texture handle");
}

void CheckContractAndErrors()
{
    static_assert(sizeof(RenderMeshColorRgba8) == 4U);
    static_assert(std::is_trivially_copyable_v<RenderMeshColorRgba8>);
    static_assert(std::is_standard_layout_v<RenderMeshColorRgba8>);
    static_assert(sizeof(RenderMeshRasterMode) == 1U);
    static_assert(std::is_trivially_copyable_v<RenderMeshCutoutFade>);
    static_assert(std::is_standard_layout_v<RenderMeshCutoutFade>);
    static_assert(static_cast<int>(RenderMeshDrawListErrorCode::CapacityExceeded) == 0);
    static_assert(static_cast<int>(RenderMeshDrawListErrorCode::InvalidMeshHandle) == 1);
    static_assert(static_cast<int>(RenderMeshDrawListErrorCode::NonFiniteTransform) == 2);
    static_assert(static_cast<int>(RenderMeshDrawListErrorCode::InvalidRasterMode) == 3);
    static_assert(sizeof(RenderMeshDrawCommand) == 160U);
    static_assert(std::is_trivially_copyable_v<RenderMeshDrawCommand>);
    static_assert(std::is_standard_layout_v<RenderMeshDrawCommand>);
    static_assert(std::is_trivially_copyable_v<RenderMeshDrawList>);
    static_assert(std::is_standard_layout_v<RenderMeshDrawList>);
    static_assert(std::is_nothrow_copy_constructible_v<RenderMeshDrawList>);
    static_assert(std::is_nothrow_copy_assignable_v<RenderMeshDrawList>);
    static_assert(std::is_same_v<decltype(std::declval<const RenderMeshDrawList&>().commands()),
        std::span<const RenderMeshDrawCommand>>);
    static_assert(noexcept(RenderMeshDrawList::Create(
        std::declval<std::span<const RenderMeshDrawCommand>>())));

    Check(omega::runtime::kMaximumRenderMeshDrawsPerFrame == 768U,
        "the fixed mesh draw capacity is explicit");
    struct ExpectedError
    {
        RenderMeshDrawListErrorCode code;
        std::string_view name;
        std::string_view message;
    };
    constexpr std::array errors{
        ExpectedError{RenderMeshDrawListErrorCode::CapacityExceeded, "capacity-exceeded",
            "render mesh draw list command capacity is exceeded"},
        ExpectedError{RenderMeshDrawListErrorCode::InvalidMeshHandle, "invalid-mesh-handle",
            "render mesh draw list handle is invalid"},
        ExpectedError{RenderMeshDrawListErrorCode::NonFiniteTransform, "non-finite-transform",
            "render mesh draw list transform is non-finite"},
        ExpectedError{RenderMeshDrawListErrorCode::InvalidRasterMode, "invalid-raster-mode",
            "render mesh draw list raster mode is invalid"},
        ExpectedError{RenderMeshDrawListErrorCode::InvalidCutoutFade, "invalid-cutout-fade",
            "render mesh draw list cutout fade is invalid"},
        ExpectedError{RenderMeshDrawListErrorCode::InvalidBlendMode, "invalid-blend-mode",
            "render mesh draw list blend mode is invalid"},
        ExpectedError{RenderMeshDrawListErrorCode::InvalidAddressMode, "invalid-address-mode",
            "render mesh draw list address mode is invalid"},
    };
    for (const ExpectedError& error : errors)
    {
        Check(omega::runtime::RenderMeshDrawListErrorCodeName(error.code) == error.name,
            "every mesh draw-list error has a fixed name");
        Check(omega::runtime::RenderMeshDrawListErrorMessage(error.code) == error.message,
            "every mesh draw-list error has a fixed message");
    }
}

void CheckCutoutFade()
{
    Check(RenderMeshDrawCommand{}.cutout_fade == RenderMeshCutoutFade{} &&
              RenderMeshCutoutFade{}.center == Float3IR{} &&
              RenderMeshCutoutFade{}.radius == 0.0F,
        "default draw commands disable cutout fade with a zero center and radius");

    auto enabled = Command(1U);
    enabled.texture = {.pool_identity = 3U, .generation = 5U, .slot_index = 9U};
    enabled.cutout_fade = {.center = {.x = -2.0F, .y = 3.0F, .z = 4.0F}, .radius = 5.0F};
    auto disabled = Command(2U);
    disabled.cutout_fade.center = {.x = 1.0F, .y = -2.0F, .z = 3.0F};
    auto wireframe = Command(3U, RenderMeshRasterMode::Wireframe);
    wireframe.cutout_fade = enabled.cutout_fade;
    const std::array original{enabled, disabled, wireframe};
    auto caller = original;
    auto created = RenderMeshDrawList::Create(caller);
    caller.fill({});
    Check(created && std::ranges::equal(created->commands(), original),
        "creation owns cutout values, including disabled centers and unused wireframe values");

    auto list = std::make_unique<RenderMeshDrawList>();
    Check(list->Assign(original).has_value() && std::ranges::equal(list->commands(), original),
        "assignment round-trips finite cutout values without pipeline restrictions");
    // Stack-owned input and exclusive access to this local list; each rejected update changes
    // an earlier command too, proving validation cannot leave a partially replaced active list.
    const auto reject = [&](const RenderMeshCutoutFade& fade)
    {
        auto broken = original;
        broken[0] = Command(7U);
        broken.back().cutout_fade = fade;
        CheckError(list->Assign(broken), RenderMeshDrawListErrorCode::InvalidCutoutFade,
            "assignment rejects an invalid cutout fade");
        Check(std::ranges::equal(list->commands(), original),
            "invalid cutout assignment preserves the entire prior active list");
        CheckError(RenderMeshDrawList::Create(broken),
            RenderMeshDrawListErrorCode::InvalidCutoutFade,
            "creation validates cutout fade through assignment");
    };
    for (const float radius : std::array{-1.0F, std::numeric_limits<float>::infinity(),
             -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()})
    {
        reject(RenderMeshCutoutFade{.radius = radius});
    }
    constexpr std::array components{&Float3IR::x, &Float3IR::y, &Float3IR::z};
    for (const float radius : std::array{0.0F, 1.0F})
    {
        for (const auto component : components)
        {
            for (const float nonfinite : std::array{std::numeric_limits<float>::infinity(),
                     -std::numeric_limits<float>::infinity(),
                     std::numeric_limits<float>::quiet_NaN()})
            {
                RenderMeshCutoutFade fade{.radius = radius};
                fade.center.*component = nonfinite;
                reject(fade);
            }
        }
    }
}

void CheckCapacityOwnershipAndZeroTail()
{
    constexpr RenderMeshDrawCommand kZeroInactiveCommand = []() constexpr noexcept {
        RenderMeshDrawCommand cmd{};
        cmd.fog_enabled = false;
        cmd.unlit_sky = false;
        return cmd;
    }();
    {
        auto empty = std::make_unique<RenderMeshDrawList>();
        Check(empty->empty() && empty->size() == 0U && empty->commands().empty(),
            "a default mesh draw list is empty");
        const auto& empty_storage =
            omega::runtime::detail::RenderMeshDrawListTestAccess::Storage(*empty);
        for (const RenderMeshDrawCommand& command : empty_storage)
            Check(command == kZeroInactiveCommand, "default inactive commands are zero values");
        for (const std::byte byte : std::as_bytes(std::span{empty_storage}))
            Check(byte == std::byte{0}, "default inactive command bytes are zero");
    }

    {
        std::vector<RenderMeshDrawCommand> maximum(
            omega::runtime::kMaximumRenderMeshDrawsPerFrame);
        for (std::uint32_t index = 0U; index < maximum.size(); ++index)
            maximum[index] = Command(index);
        std::unique_ptr<std::expected<RenderMeshDrawList, RenderMeshDrawListError>> accepted(
            new auto(RenderMeshDrawList::Create(maximum)));
        Check(*accepted && (*accepted)->size() == maximum.size() &&
                  (*accepted)->commands()[511U] == maximum[511U] &&
                  (*accepted)->commands()[512U] == maximum[512U] &&
                  (*accepted)->commands().back() == maximum.back(),
            "the exact draw capacity is accepted");
    }

    {
        std::vector<RenderMeshDrawCommand> overflow(
            omega::runtime::kMaximumRenderMeshDrawsPerFrame + 1U, Command());
        overflow[0].mesh = {};
        std::unique_ptr<std::expected<RenderMeshDrawList, RenderMeshDrawListError>> rejected(
            new auto(RenderMeshDrawList::Create(overflow)));
        CheckError(*rejected,
            RenderMeshDrawListErrorCode::CapacityExceeded,
            "capacity plus one is rejected before command validation");
    }

    {
        const std::array original{
            Command(1U, RenderMeshRasterMode::Fill),
            Command(2U, RenderMeshRasterMode::Wireframe),
            Command(1U, RenderMeshRasterMode::Fill),
        };
        auto caller = original;
        std::unique_ptr<std::expected<RenderMeshDrawList, RenderMeshDrawListError>> created(
            new auto(RenderMeshDrawList::Create(caller)));
        caller.fill({});
        Check(*created && (*created)->commands().size() == original.size() &&
                  (*created)->commands()[0] == original[0] &&
                  (*created)->commands()[1] == original[1] &&
                  (*created)->commands()[2] == original[2],
            "creation owns an ordered copy including duplicate handles, transforms, colors, and modes");
        if (*created)
        {
            const auto& storage =
                omega::runtime::detail::RenderMeshDrawListTestAccess::Storage(**created);
            const auto tail = std::span{storage}.subspan((*created)->size());
            for (const RenderMeshDrawCommand& command : tail)
                Check(command == kZeroInactiveCommand, "inactive tail commands remain zero values");
            for (const std::byte byte : std::as_bytes(tail))
                Check(byte == std::byte{0}, "inactive tail bytes remain zero");
        }
    }
}

void CheckValidation()
{
    auto invalid_handle = Command();
    invalid_handle.mesh = {};
    invalid_handle.object_to_clip.row_major[0] =
        std::numeric_limits<float>::quiet_NaN();
    invalid_handle.raster_mode = static_cast<RenderMeshRasterMode>(0xffU);
    CheckError(RenderMeshDrawList::Create(std::span{&invalid_handle, 1U}),
        RenderMeshDrawListErrorCode::InvalidMeshHandle,
        "an invalid handle is rejected before later command fields");

    for (std::size_t element = 0U; element < 16U; ++element)
    {
        auto nonfinite = Command();
        nonfinite.object_to_clip.row_major[element] =
            element % 2U == 0U ? std::numeric_limits<float>::infinity()
                                : std::numeric_limits<float>::quiet_NaN();
        nonfinite.raster_mode = static_cast<RenderMeshRasterMode>(0xffU);
        CheckError(RenderMeshDrawList::Create(std::span{&nonfinite, 1U}),
            RenderMeshDrawListErrorCode::NonFiniteTransform,
            "every object-to-clip matrix element must be finite before raster validation");
    }

    auto invalid_mode = Command();
    invalid_mode.raster_mode = static_cast<RenderMeshRasterMode>(0xffU);
    CheckError(RenderMeshDrawList::Create(std::span{&invalid_mode, 1U}),
        RenderMeshDrawListErrorCode::InvalidRasterMode,
        "an undeclared raster mode is rejected");

    auto later_invalid_handle = Command(2U);
    later_invalid_handle.mesh = {};
    const std::array source_order{invalid_mode, later_invalid_handle};
    CheckError(RenderMeshDrawList::Create(source_order),
        RenderMeshDrawListErrorCode::InvalidRasterMode,
        "commands are validated completely in source order");

    auto transparent_fill = Command(0U, RenderMeshRasterMode::Fill);
    transparent_fill.color = {};
    auto opaque_wire = Command(1U, RenderMeshRasterMode::Wireframe);
    opaque_wire.color = {.red = 255U, .green = 255U, .blue = 255U, .alpha = 255U};
    const std::array boundaries{transparent_fill, opaque_wire};
    Check(RenderMeshDrawList::Create(boundaries).has_value(),
        "both raster modes and all RGBA byte boundaries are accepted as project values");
}

[[nodiscard]] constexpr Float3IR Point(const float x, const float y, const float z) noexcept
{
    return Float3IR{.x = x, .y = y, .z = z};
}

// Project-owned 90-degree, square, left-handed projection with near = 1 and far = 101.
// A point maps to (x, y, 1.01z - 1.01, z), making the visible region
// |x| <= z, |y| <= z, and 1 <= z <= 101.
constexpr Matrix4x4IR kTestProjection{
    .row_major = {
        1.0F, 0.0F, 0.0F, 0.0F,
        0.0F, 1.0F, 0.0F, 0.0F,
        0.0F, 0.0F, 1.01F, -1.01F,
        0.0F, 0.0F, 1.0F, 0.0F,
    },
};

[[nodiscard]] bool Visible(const Float3IR& minimum, const Float3IR& maximum) noexcept
{
    return IsBoxPossiblyVisible(kTestProjection, minimum, maximum);
}

[[nodiscard]] bool AnyCornerInside(const Float3IR& minimum, const Float3IR& maximum) noexcept
{
    const std::array<float, 2U> xs{minimum.x, maximum.x};
    const std::array<float, 2U> ys{minimum.y, maximum.y};
    const std::array<float, 2U> zs{minimum.z, maximum.z};
    for (const float z : zs)
    {
        for (const float y : ys)
        {
            for (const float x : xs)
            {
                const double clip_z = static_cast<double>(1.01F) * static_cast<double>(z) +
                                      static_cast<double>(-1.01F);
                const double clip_w = static_cast<double>(z);
                if (static_cast<double>(x) >= -clip_w &&
                    static_cast<double>(x) <= clip_w &&
                    static_cast<double>(y) >= -clip_w &&
                    static_cast<double>(y) <= clip_w && clip_z >= 0.0 && clip_z <= clip_w)
                {
                    return true;
                }
            }
        }
    }
    return false;
}

void CheckFrustumPredicate()
{
    static_assert(noexcept(IsBoxPossiblyVisible(std::declval<const Matrix4x4IR&>(),
        std::declval<const Float3IR&>(), std::declval<const Float3IR&>())));

    Check(Visible(Point(-1.0F, -1.0F, 9.0F), Point(1.0F, 1.0F, 11.0F)),
        "a centered box is possibly visible");

    Check(!Visible(Point(-100.0F, -1.0F, 9.0F), Point(-90.0F, 1.0F, 11.0F)),
        "a box beyond the left plane is culled");
    Check(!Visible(Point(90.0F, -1.0F, 9.0F), Point(100.0F, 1.0F, 11.0F)),
        "a box beyond the right plane is culled");
    Check(!Visible(Point(-1.0F, -100.0F, 9.0F), Point(1.0F, -90.0F, 11.0F)),
        "a box beyond the bottom plane is culled");
    Check(!Visible(Point(-1.0F, 90.0F, 9.0F), Point(1.0F, 100.0F, 11.0F)),
        "a box beyond the top plane is culled");
    Check(!Visible(Point(-1.0F, -1.0F, -11.0F), Point(1.0F, 1.0F, -9.0F)),
        "a box behind the near plane is culled");
    Check(!Visible(Point(-1.0F, -1.0F, 200.0F), Point(1.0F, 1.0F, 300.0F)),
        "a box beyond the far plane is culled");

    Check(Visible(Point(-20.0F, -1.0F, 9.0F), Point(0.0F, 1.0F, 11.0F)),
        "a box straddling a side plane stays visible");
    Check(Visible(Point(-1.0F, -1.0F, -5.0F), Point(1.0F, 1.0F, 20.0F)),
        "a box straddling the camera plane stays visible");
    Check(Visible(Point(-1000.0F, -1000.0F, -1000.0F),
              Point(1000.0F, 1000.0F, 1000.0F)),
        "a box enclosing the camera stays visible");
    Check(!AnyCornerInside(Point(-1000.0F, -1000.0F, -1000.0F),
              Point(1000.0F, 1000.0F, 1000.0F)),
        "the camera-enclosing fixture has no corner inside the frustum");

    Check(IsBoxPossiblyVisible(omega::asset::kIdentityMatrix4x4IR,
              Point(-0.5F, -0.5F, 0.25F), Point(0.5F, 0.5F, 0.75F)),
        "identity-space bounds inside the homogeneous clip volume stay visible");
    Check(!IsBoxPossiblyVisible(omega::asset::kIdentityMatrix4x4IR,
              Point(2.0F, -0.5F, 0.25F), Point(3.0F, 0.5F, 0.75F)),
        "identity-space bounds beyond x equals w are culled");

    Matrix4x4IR nonfinite = kTestProjection;
    nonfinite.row_major[0] = std::numeric_limits<float>::quiet_NaN();
    Check(IsBoxPossiblyVisible(nonfinite, Point(-100.0F, -1.0F, 9.0F),
              Point(-90.0F, 1.0F, 11.0F)),
        "a non-finite transform fails soft to visible");
    Check(Visible(Point(-90.0F, 1.0F, 11.0F), Point(-100.0F, -1.0F, 9.0F)),
        "inverted bounds fail soft to visible");
    Check(Visible(Point(0.0F, 0.0F, 9.0F), Point(0.0F, 0.0F, 9.0F)),
        "a visible zero-extent box remains visible");

    // The exact x result is -1 and w is 1, so this point lies on the left plane. A plain
    // left-to-right binary64 sum loses +2^-23 between the opposing 2^100 terms and produces
    // -1-2^-23 instead. The conservative predicate must retain that numerically uncertain boundary.
    constexpr Matrix4x4IR cancellation_boundary{
        .row_major = {
            0x1p100F, 0x1p-23F, -0x1p100F, -0x1.000002p0F,
            0.0F, 0.0F, 0.0F, 0.0F,
            0.0F, 0.0F, 0.0F, 0.5F,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
    Check(IsBoxPossiblyVisible(
              cancellation_boundary, Point(1.0F, 1.0F, 1.0F), Point(1.0F, 1.0F, 1.0F)),
        "catastrophic cancellation at a clip-plane boundary fails soft to visible");

    for (int center_x = -6; center_x <= 6; ++center_x)
    {
        for (int center_y = -6; center_y <= 6; ++center_y)
        {
            for (int center_z = -6; center_z <= 6; ++center_z)
            {
                const Float3IR minimum = Point(static_cast<float>(center_x) * 20.0F - 5.0F,
                    static_cast<float>(center_y) * 20.0F - 5.0F,
                    static_cast<float>(center_z) * 20.0F - 5.0F);
                const Float3IR maximum = Point(static_cast<float>(center_x) * 20.0F + 5.0F,
                    static_cast<float>(center_y) * 20.0F + 5.0F,
                    static_cast<float>(center_z) * 20.0F + 5.0F);
                if (AnyCornerInside(minimum, maximum))
                {
                    Check(Visible(minimum, maximum),
                        "a box with an inside corner is never culled");
                }
            }
        }
    }
}
void CheckBlendAddressWorldAndSky()
{
    static_assert(sizeof(RenderMeshBlendMode) == 1U);
    static_assert(sizeof(RenderMeshAddressMode) == 1U);
    Check(RenderMeshDrawCommand{}.blend_mode == RenderMeshBlendMode::OpaqueCutout &&
              RenderMeshDrawCommand{}.address_mode == RenderMeshAddressMode::Repeat &&
              RenderMeshDrawCommand{}.fog_enabled,
        "default draw command selects OpaqueCutout blend, Repeat addressing, and fog enabled");

    RenderMeshDrawCommand alpha_cmd = Command(1U);
    alpha_cmd.blend_mode = RenderMeshBlendMode::AlphaBlend;
    alpha_cmd.address_mode = RenderMeshAddressMode::Clamp;
    RenderMeshDrawCommand additive_cmd = Command(2U);
    additive_cmd.blend_mode = RenderMeshBlendMode::Additive;
    additive_cmd.address_mode = RenderMeshAddressMode::Repeat;
    RenderMeshDrawCommand subtractive_cmd = Command(3U);
    subtractive_cmd.blend_mode = RenderMeshBlendMode::Subtractive;
    subtractive_cmd.address_mode = RenderMeshAddressMode::Clamp;
    subtractive_cmd.fog_enabled = false;
    const std::array valid_cmds{alpha_cmd, additive_cmd, subtractive_cmd};

    auto list = std::make_unique<RenderMeshDrawList>();
    Check(list->Assign(valid_cmds).has_value() &&
              std::ranges::equal(list->commands(), valid_cmds) &&
              list->commands()[0].blend_mode == RenderMeshBlendMode::AlphaBlend &&
              list->commands()[0].address_mode == RenderMeshAddressMode::Clamp &&
              list->commands()[0].fog_enabled &&
              list->commands()[1].blend_mode == RenderMeshBlendMode::Additive &&
              list->commands()[1].address_mode == RenderMeshAddressMode::Repeat &&
              list->commands()[1].fog_enabled &&
              list->commands()[2].blend_mode == RenderMeshBlendMode::Subtractive &&
              list->commands()[2].address_mode == RenderMeshAddressMode::Clamp &&
              !list->commands()[2].fog_enabled,
        "AlphaBlend, Additive, Subtractive, Clamp, and fog_enabled commands round-trip cleanly");

    auto bad_blend = valid_cmds;
    bad_blend[1].blend_mode = static_cast<RenderMeshBlendMode>(99U);
    CheckError(list->Assign(bad_blend), RenderMeshDrawListErrorCode::InvalidBlendMode,
        "invalid blend_mode fails closed with InvalidBlendMode");
    Check(std::ranges::equal(list->commands(), valid_cmds),
        "rejected blend_mode leaves prior draw list intact");
    {
        std::unique_ptr<std::expected<RenderMeshDrawList, RenderMeshDrawListError>> rejected(
            new auto(RenderMeshDrawList::Create(bad_blend)));
        CheckError(*rejected, RenderMeshDrawListErrorCode::InvalidBlendMode,
            "Create rejects invalid blend_mode");
    }

    auto bad_address = valid_cmds;
    bad_address[0].address_mode = static_cast<RenderMeshAddressMode>(77U);
    CheckError(list->Assign(bad_address), RenderMeshDrawListErrorCode::InvalidAddressMode,
        "invalid address_mode fails closed with InvalidAddressMode");
    Check(std::ranges::equal(list->commands(), valid_cmds),
        "rejected address_mode leaves prior draw list intact");
    {
        std::unique_ptr<std::expected<RenderMeshDrawList, RenderMeshDrawListError>> rejected(
            new auto(RenderMeshDrawList::Create(bad_address)));
        CheckError(*rejected, RenderMeshDrawListErrorCode::InvalidAddressMode,
            "Create rejects invalid address_mode");
    }

    // Wave 31 world_origin, normal_yaw_radians, and spherical_reflection_uv round-trip & validation,
    // plus Wave 63 unlit_sky default-false and round-trip preservation.
    Check(RenderMeshDrawCommand{}.world_origin == Float3IR{} &&
              RenderMeshDrawCommand{}.normal_yaw_radians == 0.0F &&
              !RenderMeshDrawCommand{}.spherical_reflection_uv &&
              !RenderMeshDrawCommand{}.unlit_sky,
        "default draw command zero-initializes world_origin, normal_yaw_radians, spherical_reflection_uv, and unlit_sky");

    auto world_cmds = valid_cmds;
    world_cmds[0].world_origin = Float3IR{.x = 12.5F, .y = -8.25F, .z = 3.0F};
    world_cmds[0].normal_yaw_radians = 1.5707963F;
    world_cmds[1].spherical_reflection_uv = true;
    world_cmds[2].unlit_sky = true;
    Check(list->Assign(world_cmds).has_value() &&
              std::ranges::equal(list->commands(), world_cmds) &&
              list->commands()[0].world_origin == Float3IR{.x = 12.5F, .y = -8.25F, .z = 3.0F} &&
              list->commands()[0].normal_yaw_radians == 1.5707963F &&
              list->commands()[1].spherical_reflection_uv &&
              !list->commands()[0].unlit_sky &&
              !list->commands()[1].unlit_sky &&
              list->commands()[2].unlit_sky,
        "finite world_origin, normal_yaw_radians, spherical_reflection_uv, and unlit_sky round-trip cleanly");
    {
        std::unique_ptr<std::expected<RenderMeshDrawList, RenderMeshDrawListError>> created_sky(
            new auto(RenderMeshDrawList::Create(world_cmds)));
        Check(created_sky->has_value() && (*created_sky)->size() == world_cmds.size() &&
                  (*created_sky)->commands()[2].unlit_sky &&
                  !(*created_sky)->commands()[0].unlit_sky,
            "RenderMeshDrawList::Create preserves unlit_sky flag");
    }

    const auto check_nonfinite = [&](auto mutate, const std::string_view msg) {
        auto bad = world_cmds;
        mutate(bad[0]);
        CheckError(list->Assign(bad), RenderMeshDrawListErrorCode::NonFiniteTransform, msg);
        Check(std::ranges::equal(list->commands(), world_cmds),
            "rejected non-finite world_origin/yaw leaves prior draw list intact");
    };
    check_nonfinite([](RenderMeshDrawCommand& c) {
        c.world_origin.x = std::numeric_limits<float>::quiet_NaN();
    }, "NaN world_origin.x fails closed with NonFiniteTransform");
    check_nonfinite([](RenderMeshDrawCommand& c) {
        c.world_origin.y = std::numeric_limits<float>::infinity();
    }, "infinite world_origin.y fails closed with NonFiniteTransform");
    check_nonfinite([](RenderMeshDrawCommand& c) {
        c.world_origin.z = -std::numeric_limits<float>::infinity();
    }, "negative-infinite world_origin.z fails closed with NonFiniteTransform");
    check_nonfinite([](RenderMeshDrawCommand& c) {
        c.normal_yaw_radians = std::numeric_limits<float>::quiet_NaN();
    }, "NaN normal_yaw_radians fails closed with NonFiniteTransform");
    check_nonfinite([](RenderMeshDrawCommand& c) {
        c.normal_yaw_radians = std::numeric_limits<float>::infinity();
    }, "infinite normal_yaw_radians fails closed with NonFiniteTransform");
}
} // namespace

int main()
{
    CheckContractAndErrors();
    CheckCapacityOwnershipAndZeroTail();
    CheckValidation();
    CheckTransactionalAssignment();
    CheckOptionalTexture();
    CheckCutoutFade();
    CheckFrustumPredicate();
    CheckBlendAddressWorldAndSky();
    if (failures == 0)
        std::cout << "omega_render_mesh_draw_list_tests: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
