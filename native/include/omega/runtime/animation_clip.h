#pragma once

#include "omega/asset/cooked_asset_container.h"
#include "omega/asset/geometry_ir.h"
#include "omega/asset/model_ir.h"

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace omega::runtime
{
// M4 Project-Owned Deterministic Skeletal Animation Evaluator.
//
// Evaluates project-authored TRS keyframe animation clips against canonical asset::SkeletonIR,
// producing local joint poses (TRS or Matrix4x4IR via asset::PoseIR) suitable for direct input
// into EvaluatePose() and ComposeSkinningMatrices()/SkinVertexPosition(). Asserts no retail
// animation clip grammar, keyframe compression, tick rate, or blending behavior.

inline constexpr std::uint32_t kMaxAnimationTracks = asset::kMaximumSkeletonJoints;
inline constexpr std::uint32_t kMaxAnimationKeyframesPerTrack = asset::kMaximumClipKeyframes;
inline constexpr float kMaxAnimationDurationSeconds = 3600.0F;
inline constexpr float kMaxQuaternionNormDeviation = 1.0e-3F;

// Unit quaternion (x, y, z, w) representing a 3D rotation; identity is (0, 0, 0, 1).
struct Quaternion final
{
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
    float w = 1.0F;

    [[nodiscard]] friend constexpr bool operator==(
        const Quaternion&, const Quaternion&) noexcept = default;
};

struct JointTrsTransform final
{
    asset::Float3IR translation{};
    Quaternion rotation{};
    asset::Float3IR scale{.x = 1.0F, .y = 1.0F, .z = 1.0F};

    [[nodiscard]] friend constexpr bool operator==(
        const JointTrsTransform&, const JointTrsTransform&) noexcept = default;
};

struct AnimationKeyframe final
{
    float time_seconds = 0.0F;
    JointTrsTransform transform{};

    [[nodiscard]] friend constexpr bool operator==(
        const AnimationKeyframe&, const AnimationKeyframe&) noexcept = default;
};

struct AnimationJointTrack final
{
    std::uint32_t joint_index = 0U;
    std::vector<AnimationKeyframe> keyframes;

    [[nodiscard]] bool operator==(const AnimationJointTrack&) const = default;
};

struct AnimationClip final
{
    std::string name;
    float duration_seconds = 0.0F;
    std::vector<AnimationJointTrack> tracks;

    [[nodiscard]] bool operator==(const AnimationClip&) const = default;
};

// One sampled/blended local pose in TRS space (one entry per skeleton joint, in skeleton order).
struct SkeletonTrsPose final
{
    std::vector<JointTrsTransform> joint_transforms;

    [[nodiscard]] bool operator==(const SkeletonTrsPose&) const = default;
};

enum class AnimationClipErrorCode : std::uint8_t
{
    InvalidSkeleton = 0U,
    InvalidDuration,
    InvalidTrack,
    DuplicateJointTrack,
    EmptyKeyframes,
    NonMonotonicTimestamp,
    TimestampOutOfRange,
    NonFiniteValue,
    NonUnitQuaternion,
    LimitExceeded,
    InvalidTime,
    InvalidBlendAlpha,
    PoseSizeMismatch,
    AllocationFailed,
};

struct AnimationClipError final
{
    AnimationClipErrorCode code = AnimationClipErrorCode::InvalidTrack;
    std::string message;

    [[nodiscard]] bool operator==(const AnimationClipError&) const = default;
};

template <typename Value>
using AnimationClipResult = std::expected<Value, AnimationClipError>;

[[nodiscard]] std::string_view AnimationClipErrorCodeName(
    AnimationClipErrorCode code) noexcept;

// [any thread; reentrant] Validates that `clip` has finite non-negative bounded duration, valid
// unique joint track indices within `skeleton.joints`, non-empty strictly increasing timestamps
// in [0, duration_seconds], finite translations/scales, and unit-length quaternions.
[[nodiscard]] AnimationClipResult<void> ValidateAnimationClip(
    const AnimationClip& clip, const asset::SkeletonIR& skeleton) noexcept;

// [any thread; reentrant] Shortest-arc SLERP between two unit quaternions with hemisphere flip
// (dot < 0) and small-angle NLERP fallback. `alpha` must be finite in [0, 1].
[[nodiscard]] AnimationClipResult<Quaternion> SlerpQuaternion(
    Quaternion a, Quaternion b, float alpha) noexcept;

// [any thread; reentrant] Converts a validated TRS transform to row-major column-vector
// Matrix4x4IR (T * R * S), matching omega::runtime::EvaluatePose conventions.
[[nodiscard]] AnimationClipResult<asset::Matrix4x4IR> TrsToMatrix4x4(
    const JointTrsTransform& transform) noexcept;

// [any thread; reentrant] Converts a SkeletonTrsPose into canonical asset::PoseIR suitable for
// omega::runtime::EvaluatePose.
[[nodiscard]] AnimationClipResult<asset::PoseIR> ToPoseIR(
    const SkeletonTrsPose& pose) noexcept;

// [any thread; reentrant] Samples `clip` against `skeleton` at `time_seconds`.
// - Re-validates `clip` against `skeleton` and rejects non-finite `time_seconds`.
// - If `looping` is true and duration > 0, wraps time into [0, duration_seconds) via floor mod.
// - If `looping` is false, clamps time into [0, duration_seconds].
// - Unanimated joints retain identity TRS (translation=0, rotation=identity, scale=1) when
//   sampling TRS, or the skeleton's local_bind_transform when converting directly via
//   SampleAnimationClipPoseIR.
[[nodiscard]] AnimationClipResult<SkeletonTrsPose> SampleAnimationClip(
    const AnimationClip& clip, const asset::SkeletonIR& skeleton, float time_seconds,
    bool looping) noexcept;

// [any thread; reentrant] Convenience helper that samples `clip` and returns canonical
// asset::PoseIR where animated joints use TrsToMatrix4x4 and unanimated joints preserve
// `skeleton.joints[i].local_bind_transform`.
[[nodiscard]] AnimationClipResult<asset::PoseIR> SampleAnimationClipPoseIR(
    const AnimationClip& clip, const asset::SkeletonIR& skeleton, float time_seconds,
    bool looping) noexcept;

// [any thread; reentrant] Blends two same-sized SkeletonTrsPoses by `alpha` in [0, 1] using
// linear interpolation for translation/scale and shortest-arc SLERP for rotation. Fails closed
// on size mismatch, out-of-range/non-finite alpha, or non-finite/non-unit joint inputs.
[[nodiscard]] AnimationClipResult<SkeletonTrsPose> BlendSkeletonPoses(
    const SkeletonTrsPose& pose_a, const SkeletonTrsPose& pose_b, float alpha) noexcept;

// [any thread; reentrant] Converts a cooked OOCOOK01 CookedAnimationClipIR into a validated
// runtime AnimationClip bound to `skeleton`. Fails closed on invalid skeleton, joint_count
// mismatch against `skeleton.joints.size()`, out-of-bounds or duplicate tracks, empty or
// non-strictly-increasing timestamps, non-finite values, non-unit quaternions, or ceiling
// violations.
[[nodiscard]] AnimationClipResult<AnimationClip> ConvertCookedAnimationClipToRuntime(
    const asset::CookedAnimationClipIR& cooked, const asset::SkeletonIR& skeleton) noexcept;

// [any thread; reentrant] Converts a runtime AnimationClip into a project-owned
// CookedAnimationClipIR ready for deterministic OOCOOK01 serialization via SerializeCookedPackage.
// When `joint_count` is 0, infers `max(track.joint_index) + 1` (or 0 if `clip.tracks` is empty);
// when `joint_count` is non-zero, validates every track's `joint_index < joint_count`. Fails
// closed on invalid duration, invalid/duplicate tracks, empty or non-strictly-increasing
// timestamps, non-finite values, non-unit quaternions, or string/track/keyframe ceiling overflow.
[[nodiscard]] AnimationClipResult<asset::CookedAnimationClipIR> ConvertRuntimeAnimationClipToCooked(
    const AnimationClip& clip, std::string_view clip_name, bool looping,
    std::uint32_t joint_count = 0U) noexcept;
} // namespace omega::runtime
