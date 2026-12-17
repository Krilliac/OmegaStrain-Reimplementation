#pragma once

#include "omega/asset/geometry_ir.h"
#include "omega/asset/model_ir.h"
#include "omega/runtime/animation_clip.h"

#include <array>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace omega::runtime
{
// M4 Project-Owned Rigged Diagnostic Humanoid Actor & Skinned Frame Evaluator.
//
// Builds a clean-room, project-authored 11-joint humanoid ModelIR (validated via ValidateModelIR)
// with per-vertex skin influences, box-projected UVs, inverse-bind matrices, and procedural
// idle/walk AnimationClips. Evaluates single-clip and blended poses through the canonical
// AnimationClip -> EvaluatePose -> ComposeSkinningMatrices -> SkinVertexPosition pipeline into an
// owned SkinnedMeshFrame. Zero retail mesh, skeleton, animation, or proportion parity is claimed.

inline constexpr std::uint32_t kDiagnosticHumanoidJointCount = 11U;

enum class DiagnosticHumanoidJoint : std::uint32_t
{
    Pelvis = 0U,
    Torso = 1U,
    Head = 2U,
    ArmL = 3U,
    ForearmL = 4U,
    ArmR = 5U,
    ForearmR = 6U,
    ThighL = 7U,
    ShinL = 8U,
    ThighR = 9U,
    ShinR = 10U,
};

struct DiagnosticActorAsset final
{
    asset::ModelIR model;
    // Box-projected UVs parallel to model.mesh.positions.
    std::vector<std::array<float, 2>> uvs;
    // Inverse of each joint's bind-pose global matrix, parallel to model.skeleton->joints.
    std::vector<asset::Matrix4x4IR> inverse_bind_transforms;

    [[nodiscard]] bool operator==(const DiagnosticActorAsset&) const = default;
};

struct SkinnedMeshFrame final
{
    std::vector<asset::Float3IR> positions;
    std::vector<std::array<float, 2>> uvs;
    std::vector<std::uint32_t> indices;
    asset::Float3IR bounds_min{};
    asset::Float3IR bounds_max{};

    [[nodiscard]] bool operator==(const SkinnedMeshFrame&) const = default;
};

enum class AnimatedActorErrorCode : std::uint8_t
{
    InvalidActor = 0U,
    AnimationFailed,
    PoseEvaluationFailed,
    SkinningFailed,
    NonFiniteOutput,
    AllocationFailed,
};

struct AnimatedActorError final
{
    AnimatedActorErrorCode code = AnimatedActorErrorCode::InvalidActor;
    std::string message;

    [[nodiscard]] bool operator==(const AnimatedActorError&) const = default;
};

template <typename Value>
using AnimatedActorResult = std::expected<Value, AnimatedActorError>;

[[nodiscard]] std::string_view AnimatedActorErrorCodeName(AnimatedActorErrorCode code) noexcept;

// [any thread; reentrant] Constructs a validated, project-authored 11-joint Z-up humanoid actor
// with smooth blended shoulder/hip/knee/elbow seam weights, box-projected UVs, and exact inverse
// bind transforms.
[[nodiscard]] AnimatedActorResult<DiagnosticActorAsset> BuildDiagnosticHumanoidActor() noexcept;

// [any thread; reentrant] Builds a validated looping procedural idle clip (gentle breathing torso
// and subtle head/arm motion) matching the diagnostic humanoid skeleton.
[[nodiscard]] AnimationClipResult<AnimationClip> BuildDiagnosticIdleClip(
    const asset::SkeletonIR& skeleton) noexcept;

// [any thread; reentrant] Builds a validated looping procedural walk cycle (opposite-phase thigh,
// shin, arm, forearm swings and slight pelvis bob) matching the diagnostic humanoid skeleton.
[[nodiscard]] AnimationClipResult<AnimationClip> BuildDiagnosticWalkClip(
    const asset::SkeletonIR& skeleton) noexcept;

// [any thread; reentrant] Builds a validated looping procedural crouch clip (lowered pelvis,
// forward-tilted torso, bent knees/shins with subtle breathing motion) matching the diagnostic
// humanoid skeleton.
[[nodiscard]] AnimationClipResult<AnimationClip> BuildDiagnosticCrouchClip(
    const asset::SkeletonIR& skeleton) noexcept;

// [any thread; reentrant] Builds a validated looping procedural tactical aim stance clip (raised
// right arm/forearm along the forward aim axis, supporting left arm, slight braced stance and
// subtle breathing sway) matching the diagnostic humanoid skeleton.
[[nodiscard]] AnimationClipResult<AnimationClip> BuildDiagnosticAimClip(
    const asset::SkeletonIR& skeleton) noexcept;

// [any thread; reentrant] Evaluates a single animation clip onto `actor`, running
// SampleAnimationClipPoseIR -> EvaluatePose -> ComposeSkinningMatrices -> SkinVertexPosition
// and returning an owned, finite, bounds-checked SkinnedMeshFrame.
[[nodiscard]] AnimatedActorResult<SkinnedMeshFrame> EvaluateAnimatedActorMesh(
    const DiagnosticActorAsset& actor, const AnimationClip& clip, float time_seconds,
    bool looping = true) noexcept;

// [any thread; reentrant] Evaluates and blends two clips using BlendSkeletonPoses (alpha in
// [0, 1]), then runs EvaluatePose -> ComposeSkinningMatrices -> SkinVertexPosition into an owned,
// finite, bounds-checked SkinnedMeshFrame.
[[nodiscard]] AnimatedActorResult<SkinnedMeshFrame> EvaluateBlendedAnimatedActorMesh(
    const DiagnosticActorAsset& actor, const AnimationClip& clip_a, float time_a,
    const AnimationClip& clip_b, float time_b, float blend_alpha, bool looping_a = true,
    bool looping_b = true) noexcept;

// [any thread; reentrant] Evaluates a pre-blended local TRS pose onto `actor`, validating actor
// invariants and exact joint count against `actor.model.skeleton->joints.size()`, converting
// `pose` via ToPoseIR, and running EvaluatePose -> ComposeSkinningMatrices -> SkinVertexPosition
// into an owned, finite, bounds-checked SkinnedMeshFrame.
[[nodiscard]] AnimatedActorResult<SkinnedMeshFrame> EvaluateAnimatedActorPose(
    const DiagnosticActorAsset& actor, const SkeletonTrsPose& pose) noexcept;

// [any thread; reentrant] Evaluates a multi-layer tactical pose onto `actor`: validates finite
// `anim_time` and all blend weights in [0, 1], samples looping Idle and Walk clips, blends
// locomotion via BlendSkeletonPoses(idle, walk, walk_blend), optionally blends Crouch when
// `crouch_blend > 0`, optionally blends Aim when `aim_blend > 0`, and evaluates via
// EvaluateAnimatedActorPose into an owned, finite, bounds-checked SkinnedMeshFrame.
[[nodiscard]] AnimatedActorResult<SkinnedMeshFrame> EvaluateTacticalActorMesh(
    const DiagnosticActorAsset& actor, const AnimationClip& idle_clip,
    const AnimationClip& walk_clip, const AnimationClip& crouch_clip,
    const AnimationClip& aim_clip, float anim_time, float walk_blend,
    float crouch_blend, float aim_blend) noexcept;
} // namespace omega::runtime
