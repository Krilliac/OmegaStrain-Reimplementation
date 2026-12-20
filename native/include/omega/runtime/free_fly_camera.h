#pragma once

#include "omega/asset/geometry_ir.h"

#include <optional>
#include <string_view>

namespace omega::runtime
{
// A minimal, project-owned, input-driven free-fly camera for navigating the diagnostic 3D scene
// view. It is purely a developer navigation aid: it asserts no retail camera behavior, framing,
// field of view, or control scheme. Pure value math (no allocation, no state, no platform
// types): position + yaw/pitch produce a world_to_view matrix, and a perspective produces a
// view_to_clip matrix. Both are row-major, column-vector transforms consistent with
// runtime::ComposeObjectToClip and left-handed (view space +Z is forward, +Y is up, +X is
// right), with a Direct3D-style clip depth range [0, 1].
//
// Every matrix-producing function fails closed: it returns std::nullopt rather than a matrix
// containing a non-finite value or a silently substituted parameter.
struct FreeFlyPose
{
    asset::Float3IR position{};
    float yaw = 0.0F;   // radians about world +Y (0 => facing world +Z), wrapped to [-pi, pi]
    float pitch = 0.0F; // radians about the camera right axis (clamped)

    bool operator==(const FreeFlyPose&) const = default;
};

// Per-frame movement/look intent, already resolved from held input. Translation
// is in camera-local units (forward/right/up along the current basis); the look
// deltas are radians added to yaw/pitch.
struct FreeFlyInput
{
    float forward = 0.0F;  // +1 = toward the view direction, -1 = back
    float strafe = 0.0F;   // +1 = camera right, -1 = left
    float vertical = 0.0F; // +1 = world up, -1 = world down
    float yaw_delta = 0.0F;
    float pitch_delta = 0.0F;
};

// [any thread; reentrant] True when every pose component is finite.
[[nodiscard]] bool IsFinitePose(const FreeFlyPose& pose) noexcept;

// [any thread; reentrant] Camera-basis unit vectors for a finite pose (left-handed). A
// non-finite pose yields the fixed +Z / +X fallback basis, never NaN.
[[nodiscard]] asset::Float3IR FreeFlyForward(const FreeFlyPose& pose) noexcept;
[[nodiscard]] asset::Float3IR FreeFlyRight(const FreeFlyPose& pose) noexcept;

// [any thread; reentrant] Advances a pose by one input step. Translation moves along the
// (forward, right, world-up) basis scaled by move_speed; yaw is wrapped to [-pi, pi]; pitch is
// clamped to just under +/- 90 degrees so the view never flips. Non-finite input components are
// ignored (that component contributes nothing). A non-finite starting pose, or a step whose
// result would be non-finite (overflow), returns the starting pose unchanged.
[[nodiscard]] FreeFlyPose AdvanceFreeFly(
    FreeFlyPose pose, const FreeFlyInput& input, float move_speed) noexcept;

// [any thread; reentrant] world_to_view for the pose (a look transform). nullopt when the pose
// is non-finite or the resulting matrix would not be finite.
[[nodiscard]] std::optional<asset::Matrix4x4IR> FreeFlyViewMatrix(
    const FreeFlyPose& pose) noexcept;

// [any thread; reentrant] A world_to_view matrix looking from `eye` toward `target` with
// `world_up` as the up reference -- the same row-major, left-handed (+Z view forward),
// column-vector convention as FreeFlyViewMatrix, but with an explicit up axis. Degenerate
// directions (eye==target, up parallel to the view) fall back to a stable basis. nullopt when any
// input is non-finite or the resulting matrix would not be finite.
[[nodiscard]] std::optional<asset::Matrix4x4IR> LookAtViewMatrix(
    const asset::Float3IR& eye, const asset::Float3IR& target,
    const asset::Float3IR& world_up) noexcept;

// [any thread; reentrant] view_to_clip perspective (left-handed, clip depth [0,1]).
// aspect = width/height. Requires 0 < fov < pi, aspect > 0, 0 < near < far, all finite;
// otherwise (or if a matrix entry would not be finite) returns nullopt.
[[nodiscard]] std::optional<asset::Matrix4x4IR> PerspectiveProjection(
    float vertical_field_of_view_radians, float aspect_ratio, float near_plane,
    float far_plane) noexcept;

// [any thread; reentrant] Parses a headless camera-pose override of the form "x,y,z,yaw,pitch"
// (yaw/pitch in radians). Returns nullopt on any malformed or non-finite field, or a spec longer
// than 256 bytes. yaw is wrapped to [-pi, pi] and pitch must lie within the pose pitch limit.
[[nodiscard]] std::optional<FreeFlyPose> ParseFreeFlyPose(std::string_view spec) noexcept;

// [any thread; reentrant] Parses a headless per-frame movement script into a constant
// FreeFlyInput applied every frame. Tokens are separated by any of ", ;" and accumulate:
// forward/back, left/right (yaw turn), strafeleft/straferight, up/down, yawleft/yawright,
// pitchup/pitchdown. look_step (radians) scales the yaw/pitch tokens. Unknown tokens are
// ignored; an empty/whitespace spec, a spec longer than 4096 bytes, or a non-finite look_step
// yields a zero input for the affected fields.
[[nodiscard]] FreeFlyInput ParseFreeFlyScript(std::string_view spec, float look_step) noexcept;
} // namespace omega::runtime
