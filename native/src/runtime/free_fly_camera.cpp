#include "omega/runtime/free_fly_camera.h"

#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <system_error>

namespace omega::runtime
{
namespace
{
constexpr float kPitchLimit = 1.55334F; // ~89 degrees, keeps the view from flipping
constexpr double kPi = 3.14159265358979323846;
constexpr float kMaximumFieldOfView = 3.1415925F; // strictly below pi
constexpr std::size_t kMaximumPoseSpecBytes = 256U;
constexpr std::size_t kMaximumScriptSpecBytes = 4096U;

[[nodiscard]] asset::Float3IR Cross(
    const asset::Float3IR& a, const asset::Float3IR& b) noexcept
{
    return asset::Float3IR{
        .x = a.y * b.z - a.z * b.y,
        .y = a.z * b.x - a.x * b.z,
        .z = a.x * b.y - a.y * b.x,
    };
}

[[nodiscard]] float Dot(const asset::Float3IR& a, const asset::Float3IR& b) noexcept
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

// Unit vector, or the fixed +Z fallback for a zero or non-finite input. Components are scaled
// by the largest magnitude first so huge finite vectors keep their direction instead of
// overflowing the squared length.
[[nodiscard]] asset::Float3IR Normalize(const asset::Float3IR& v) noexcept
{
    const float largest = std::fmax(std::fabs(v.x), std::fmax(std::fabs(v.y), std::fabs(v.z)));
    if (!(largest > 0.0F) || !std::isfinite(largest))
        return asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F};
    const asset::Float3IR scaled{.x = v.x / largest, .y = v.y / largest, .z = v.z / largest};
    const float length = std::sqrt(Dot(scaled, scaled));
    if (!(length > 0.0F) || !std::isfinite(length))
        return asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F};
    return asset::Float3IR{
        .x = scaled.x / length, .y = scaled.y / length, .z = scaled.z / length};
}

[[nodiscard]] bool Finite(const float value) noexcept { return std::isfinite(value); }

[[nodiscard]] bool Finite(const asset::Float3IR& v) noexcept
{
    return Finite(v.x) && Finite(v.y) && Finite(v.z);
}

[[nodiscard]] std::optional<asset::Matrix4x4IR> FiniteMatrix(
    const asset::Matrix4x4IR& matrix) noexcept
{
    for (const float value : matrix.row_major)
    {
        if (!Finite(value))
            return std::nullopt;
    }
    return matrix;
}

// Wraps a finite angle into [-pi, pi]. The wrap is exact for the representable range.
[[nodiscard]] float WrapAngle(const float angle) noexcept
{
    return static_cast<float>(std::remainder(static_cast<double>(angle), 2.0 * kPi));
}
} // namespace

bool IsFinitePose(const FreeFlyPose& pose) noexcept
{
    return Finite(pose.position) && Finite(pose.yaw) && Finite(pose.pitch);
}

asset::Float3IR FreeFlyForward(const FreeFlyPose& pose) noexcept
{
    if (!Finite(pose.yaw) || !Finite(pose.pitch))
        return asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F};
    const float cos_pitch = std::cos(pose.pitch);
    // Left-handed, +Z forward at yaw=0/pitch=0.
    return Normalize(asset::Float3IR{
        .x = std::sin(pose.yaw) * cos_pitch,
        .y = std::sin(pose.pitch),
        .z = std::cos(pose.yaw) * cos_pitch,
    });
}

asset::Float3IR FreeFlyRight(const FreeFlyPose& pose) noexcept
{
    // Left-handed basis: right = worldUp x forward. The fallback forward (+Z) gives +X.
    const asset::Float3IR right = Cross(asset::Float3IR{.x = 0.0F, .y = 1.0F, .z = 0.0F},
        FreeFlyForward(pose));
    // At the pitch limit the cross product stays well away from zero; a straight-up forward
    // (outside the clamped range) falls back to +X instead of the generic +Z fallback.
    if (!(Dot(right, right) > 0.0F))
        return asset::Float3IR{.x = 1.0F, .y = 0.0F, .z = 0.0F};
    return Normalize(right);
}

FreeFlyPose AdvanceFreeFly(
    const FreeFlyPose pose, const FreeFlyInput& input, const float move_speed) noexcept
{
    if (!IsFinitePose(pose))
        return pose;

    FreeFlyPose next = pose;
    if (Finite(input.yaw_delta))
        next.yaw += input.yaw_delta;
    if (Finite(input.pitch_delta))
        next.pitch += input.pitch_delta;
    if (!Finite(next.yaw) || !Finite(next.pitch))
        return pose;
    next.yaw = WrapAngle(next.yaw);
    if (next.pitch > kPitchLimit)
        next.pitch = kPitchLimit;
    if (next.pitch < -kPitchLimit)
        next.pitch = -kPitchLimit;

    const asset::Float3IR forward = FreeFlyForward(next);
    const asset::Float3IR right = FreeFlyRight(next);
    const float f = Finite(input.forward) ? input.forward : 0.0F;
    const float s = Finite(input.strafe) ? input.strafe : 0.0F;
    const float v = Finite(input.vertical) ? input.vertical : 0.0F;
    const float speed = Finite(move_speed) ? move_speed : 0.0F;

    next.position.x += (forward.x * f + right.x * s) * speed;
    next.position.y += (forward.y * f + right.y * s + v) * speed;
    next.position.z += (forward.z * f + right.z * s) * speed;
    if (!IsFinitePose(next))
        return pose;
    return next;
}

std::optional<asset::Matrix4x4IR> FreeFlyViewMatrix(const FreeFlyPose& pose) noexcept
{
    if (!IsFinitePose(pose))
        return std::nullopt;
    const asset::Float3IR forward = FreeFlyForward(pose);
    const asset::Float3IR right = FreeFlyRight(pose);
    const asset::Float3IR up = Cross(forward, right); // left-handed, unit-length

    // Row-major, column-vector world_to_view: rows are the basis, last column is
    // the translation -dot(basis, position). view = M * world_point.
    return FiniteMatrix(asset::Matrix4x4IR{
        .row_major = {
            right.x, right.y, right.z, -Dot(right, pose.position),
            up.x, up.y, up.z, -Dot(up, pose.position),
            forward.x, forward.y, forward.z, -Dot(forward, pose.position),
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    });
}

std::optional<asset::Matrix4x4IR> LookAtViewMatrix(const asset::Float3IR& eye,
    const asset::Float3IR& target, const asset::Float3IR& world_up) noexcept
{
    if (!Finite(eye) || !Finite(target) || !Finite(world_up))
        return std::nullopt;
    const asset::Float3IR direction{
        .x = target.x - eye.x,
        .y = target.y - eye.y,
        .z = target.z - eye.z,
    };
    if (!Finite(direction)) // the difference of two finite points overflowed
        return std::nullopt;
    const asset::Float3IR forward = Normalize(direction);
    const asset::Float3IR unit_world_up = Normalize(world_up);
    // Left-handed basis: right = unit_world_up x forward, up = forward x right.
    asset::Float3IR right = Cross(unit_world_up, forward);
    if (!(Dot(right, right) > 0.0F))
    {
        // world_up parallel to forward: pick an arbitrary perpendicular axis.
        right = Cross(asset::Float3IR{.x = 1.0F, .y = 0.0F, .z = 0.0F}, forward);
        if (!(Dot(right, right) > 0.0F))
            right = Cross(asset::Float3IR{.x = 0.0F, .y = 1.0F, .z = 0.0F}, forward);
    }
    right = Normalize(right);
    const asset::Float3IR up = Cross(forward, right);

    return FiniteMatrix(asset::Matrix4x4IR{
        .row_major = {
            right.x, right.y, right.z, -Dot(right, eye),
            up.x, up.y, up.z, -Dot(up, eye),
            forward.x, forward.y, forward.z, -Dot(forward, eye),
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    });
}

std::optional<asset::Matrix4x4IR> PerspectiveProjection(const float vertical_field_of_view_radians,
    const float aspect_ratio, const float near_plane, const float far_plane) noexcept
{
    if (!Finite(vertical_field_of_view_radians) || !(vertical_field_of_view_radians > 0.0F) ||
        !(vertical_field_of_view_radians < kMaximumFieldOfView) || !Finite(aspect_ratio) ||
        !(aspect_ratio > 0.0F) || !Finite(near_plane) || !(near_plane > 0.0F) ||
        !Finite(far_plane) || !(far_plane > near_plane))
    {
        return std::nullopt;
    }
    const float tan_half = std::tan(vertical_field_of_view_radians * 0.5F);
    if (!(tan_half > 0.0F) || !Finite(tan_half))
        return std::nullopt;
    const float f = 1.0F / tan_half;
    const float depth = far_plane - near_plane;
    if (!(depth > 0.0F) || !Finite(depth))
        return std::nullopt;
    const float z_scale = far_plane / depth;
    const float z_bias = -(far_plane * near_plane) / depth;

    // Row-major, column-vector, left-handed (+Z forward), clip depth [0,1].
    return FiniteMatrix(asset::Matrix4x4IR{
        .row_major = {
            f / aspect_ratio, 0.0F, 0.0F, 0.0F,
            0.0F, f, 0.0F, 0.0F,
            0.0F, 0.0F, z_scale, z_bias,
            0.0F, 0.0F, 1.0F, 0.0F,
        },
    });
}

std::optional<FreeFlyPose> ParseFreeFlyPose(const std::string_view spec) noexcept
{
    if (spec.size() > kMaximumPoseSpecBytes)
        return std::nullopt;
    std::array<float, 5> values{};
    std::size_t field = 0U;
    std::size_t cursor = 0U;
    while (field < values.size())
    {
        const std::size_t comma = spec.find(',', cursor);
        const std::string_view token = spec.substr(
            cursor, comma == std::string_view::npos ? std::string_view::npos
                                                    : comma - cursor);
        if (token.empty())
            return std::nullopt;
        float parsed = 0.0F;
        const char* const begin = token.data();
        const char* const end = begin + token.size();
        const auto result = std::from_chars(begin, end, parsed);
        if (result.ec != std::errc{} || result.ptr != end || !std::isfinite(parsed))
            return std::nullopt;
        values[field] = parsed;
        ++field;
        if (field == values.size())
        {
            // All fields read: any trailing comma means too many fields.
            if (comma != std::string_view::npos)
                return std::nullopt;
            break;
        }
        if (comma == std::string_view::npos)
            break;
        cursor = comma + 1U;
    }
    if (field != values.size())
        return std::nullopt;
    if (values[4] > kPitchLimit || values[4] < -kPitchLimit)
        return std::nullopt;

    return FreeFlyPose{
        .position = {.x = values[0], .y = values[1], .z = values[2]},
        .yaw = WrapAngle(values[3]),
        .pitch = values[4],
    };
}

FreeFlyInput ParseFreeFlyScript(const std::string_view spec, const float look_step) noexcept
{
    if (spec.size() > kMaximumScriptSpecBytes)
        return FreeFlyInput{};
    const float step = std::isfinite(look_step) ? look_step : 0.0F;
    FreeFlyInput input{};
    std::size_t cursor = 0U;
    while (cursor <= spec.size())
    {
        const std::size_t next = spec.find_first_of(", ;", cursor);
        const std::string_view token = spec.substr(
            cursor, next == std::string_view::npos ? std::string_view::npos
                                                   : next - cursor);
        if (!token.empty())
        {
            if (token == "forward")
                input.forward += 1.0F;
            else if (token == "back")
                input.forward -= 1.0F;
            // "left"/"right" are aliases for yaw turning; strafing has its own tokens.
            else if (token == "left" || token == "yawleft")
                input.yaw_delta -= step;
            else if (token == "right" || token == "yawright")
                input.yaw_delta += step;
            else if (token == "strafeleft")
                input.strafe -= 1.0F;
            else if (token == "straferight")
                input.strafe += 1.0F;
            else if (token == "up")
                input.vertical += 1.0F;
            else if (token == "down")
                input.vertical -= 1.0F;
            else if (token == "pitchup")
                input.pitch_delta += step;
            else if (token == "pitchdown")
                input.pitch_delta -= step;
            // Unknown tokens are ignored.
        }
        if (next == std::string_view::npos)
            break;
        cursor = next + 1U;
    }
    return input;
}
} // namespace omega::runtime
