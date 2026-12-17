#include "omega/runtime/animated_actor_mesh.h"

#include "omega/asset/model_ir_validate.h"
#include "omega/runtime/model_pose_evaluation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace omega::runtime
{
namespace
{
using asset::Float3IR;
using asset::JointIR;
using asset::Matrix4x4IR;
using asset::ModelIR;
using asset::PoseIR;
using asset::SkeletonIR;
using asset::SkinInfluenceIR;

[[nodiscard]] AnimatedActorError MakeActorError(
    const AnimatedActorErrorCode code, const std::string_view message) noexcept
{
    try
    {
        return AnimatedActorError{
            .code = code,
            .message = std::string(message),
        };
    }
    catch (...)
    {
        return AnimatedActorError{
            .code = code,
            .message = {},
        };
    }
}

[[nodiscard]] AnimationClipError MakeClipError(
    const AnimationClipErrorCode code, const std::string_view message) noexcept
{
    try
    {
        return AnimationClipError{
            .code = code,
            .message = std::string(message),
        };
    }
    catch (...)
    {
        return AnimationClipError{
            .code = code,
            .message = {},
        };
    }
}

[[nodiscard]] constexpr std::uint32_t JointId(const DiagnosticHumanoidJoint j) noexcept
{
    return static_cast<std::uint32_t>(j);
}

[[nodiscard]] bool IsFiniteVec3(const Float3IR& v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] Matrix4x4IR TranslationMatrix(const Float3IR& t) noexcept
{
    return Matrix4x4IR{
        .row_major = {
            1.0F, 0.0F, 0.0F, t.x,
            0.0F, 1.0F, 0.0F, t.y,
            0.0F, 0.0F, 1.0F, t.z,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
}

[[nodiscard]] Quaternion QuatAxisX(const float radians) noexcept
{
    const float half = radians * 0.5F;
    return Quaternion{.x = std::sin(half), .y = 0.0F, .z = 0.0F, .w = std::cos(half)};
}

[[nodiscard]] Quaternion QuatAxisZ(const float radians) noexcept
{
    const float half = radians * 0.5F;
    return Quaternion{.x = 0.0F, .y = 0.0F, .z = std::sin(half), .w = std::cos(half)};
}

[[nodiscard]] SkinInfluenceIR RigidInfluence(const std::uint32_t joint) noexcept
{
    return SkinInfluenceIR{
        .joint_indices = {joint, 0U, 0U, 0U},
        .weights = {1.0F, 0.0F, 0.0F, 0.0F},
        .used_influences = 1U,
    };
}

[[nodiscard]] SkinInfluenceIR BlendedInfluence(const std::uint32_t primary,
    const float primary_weight, const std::uint32_t secondary,
    const float secondary_weight) noexcept
{
    return SkinInfluenceIR{
        .joint_indices = {primary, secondary, 0U, 0U},
        .weights = {primary_weight, secondary_weight, 0.0F, 0.0F},
        .used_influences = 2U,
    };
}

// Appends a 24-vertex (6-face, 12-triangle) box with crisp per-face box UVs and smooth
// top/bottom joint blending (top vertices receive `top_inf`, bottom vertices receive `bot_inf`).
void AppendLimbBox(ModelIR& model, std::vector<std::array<float, 2>>& uvs, const Float3IR& min_p,
    const Float3IR& max_p, const SkinInfluenceIR& bottom_inf, const SkinInfluenceIR& top_inf)
{
    const float x0 = min_p.x;
    const float y0 = min_p.y;
    const float z0 = min_p.z;
    const float x1 = max_p.x;
    const float y1 = max_p.y;
    const float z1 = max_p.z;

    const auto add_quad = [&](const Float3IR& p0, const Float3IR& p1, const Float3IR& p2,
                              const Float3IR& p3, const SkinInfluenceIR& i0,
                              const SkinInfluenceIR& i1, const SkinInfluenceIR& i2,
                              const SkinInfluenceIR& i3) {
        const std::uint32_t base = static_cast<std::uint32_t>(model.mesh.positions.size());
        model.mesh.positions.push_back(p0);
        model.mesh.positions.push_back(p1);
        model.mesh.positions.push_back(p2);
        model.mesh.positions.push_back(p3);
        uvs.push_back({0.0F, 0.0F});
        uvs.push_back({1.0F, 0.0F});
        uvs.push_back({1.0F, 1.0F});
        uvs.push_back({0.0F, 1.0F});
        model.skin_influences->push_back(i0);
        model.skin_influences->push_back(i1);
        model.skin_influences->push_back(i2);
        model.skin_influences->push_back(i3);
        model.mesh.triangle_indices.push_back(base + 0U);
        model.mesh.triangle_indices.push_back(base + 1U);
        model.mesh.triangle_indices.push_back(base + 2U);
        model.mesh.triangle_indices.push_back(base + 0U);
        model.mesh.triangle_indices.push_back(base + 2U);
        model.mesh.triangle_indices.push_back(base + 3U);
    };

    // -Y front, +Y back, -X left, +X right, -Z bottom, +Z top.
    add_quad({x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}, bottom_inf, bottom_inf,
        top_inf, top_inf);
    add_quad({x1, y1, z0}, {x0, y1, z0}, {x0, y1, z1}, {x1, y1, z1}, bottom_inf, bottom_inf,
        top_inf, top_inf);
    add_quad({x0, y1, z0}, {x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, bottom_inf, bottom_inf,
        top_inf, top_inf);
    add_quad({x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}, {x1, y0, z1}, bottom_inf, bottom_inf,
        top_inf, top_inf);
    add_quad({x0, y1, z0}, {x1, y1, z0}, {x1, y0, z0}, {x0, y0, z0}, bottom_inf, bottom_inf,
        bottom_inf, bottom_inf);
    add_quad({x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}, top_inf, top_inf, top_inf,
        top_inf);
}

// Local bind offsets for each of the 11 joints in Z-up space (total height ~1.78 units).
constexpr std::array<Float3IR, kDiagnosticHumanoidJointCount> kJointBindLocalOffsets{{
    {0.00F, 0.00F, 0.92F},  // 0: pelvis (root)
    {0.00F, 0.00F, 0.22F},  // 1: torso (child of pelvis -> z=1.14)
    {0.00F, 0.00F, 0.42F},  // 2: head (child of torso -> z=1.56)
    {-0.26F, 0.00F, 0.34F}, // 3: arm_l (child of torso -> x=-0.26, z=1.48)
    {0.00F, 0.00F, -0.30F}, // 4: forearm_l (child of arm_l -> z=1.18)
    {0.26F, 0.00F, 0.34F},  // 5: arm_r (child of torso -> x=+0.26, z=1.48)
    {0.00F, 0.00F, -0.30F}, // 6: forearm_r (child of arm_r -> z=1.18)
    {-0.12F, 0.00F, -0.06F},// 7: thigh_l (child of pelvis -> x=-0.12, z=0.86)
    {0.00F, 0.00F, -0.42F}, // 8: shin_l (child of thigh_l -> z=0.44)
    {0.12F, 0.00F, -0.06F}, // 9: thigh_r (child of pelvis -> x=+0.12, z=0.86)
    {0.00F, 0.00F, -0.42F}, // 10: shin_r (child of thigh_r -> z=0.44)
}};

[[nodiscard]] bool ValidateDiagnosticHumanoidSkeleton(const SkeletonIR& skeleton) noexcept
{
    return skeleton.joints.size() == kDiagnosticHumanoidJointCount &&
           asset::ValidateSkeletonIR(skeleton).has_value();
}

[[nodiscard]] AnimatedActorResult<void> ValidateActorAsset(
    const DiagnosticActorAsset& actor) noexcept
{
    if (!actor.model.skeleton.has_value() || !actor.model.skin_influences.has_value())
    {
        return std::unexpected(MakeActorError(AnimatedActorErrorCode::InvalidActor,
            "diagnostic actor requires skeleton and skin influences"));
    }
    if (actor.model.mesh.positions.empty() || actor.model.mesh.triangle_indices.empty() ||
        actor.uvs.size() != actor.model.mesh.positions.size() ||
        actor.inverse_bind_transforms.size() != actor.model.skeleton->joints.size())
    {
        return std::unexpected(MakeActorError(AnimatedActorErrorCode::InvalidActor,
            "diagnostic actor mesh, UV, or inverse-bind sizes are inconsistent"));
    }
    if (!asset::ValidateModelIR(actor.model).has_value())
    {
        return std::unexpected(MakeActorError(AnimatedActorErrorCode::InvalidActor,
            "diagnostic actor ModelIR failed validation"));
    }
    for (const std::array<float, 2>& uv : actor.uvs)
    {
        if (!std::isfinite(uv[0]) || !std::isfinite(uv[1]))
        {
            return std::unexpected(MakeActorError(AnimatedActorErrorCode::InvalidActor,
                "diagnostic actor contains non-finite UV"));
        }
    }
    return {};
}

[[nodiscard]] AnimatedActorResult<SkinnedMeshFrame> SkinPoseIntoFrame(
    const DiagnosticActorAsset& actor, const PoseIR& local_pose) noexcept
{
    try
    {
        const auto global_pose = EvaluatePose(*actor.model.skeleton, local_pose);
        if (!global_pose)
        {
            return std::unexpected(MakeActorError(AnimatedActorErrorCode::PoseEvaluationFailed,
                "failed to evaluate global skeleton pose"));
        }

        const std::size_t joint_count = actor.model.skeleton->joints.size();
        std::array<Matrix4x4IR, asset::kMaximumSkeletonJoints> skin_storage{};
        const std::span<Matrix4x4IR> skin_mats(skin_storage.data(), joint_count);
        const auto composed = ComposeSkinningMatrices(
            global_pose->joint_global_transforms, actor.inverse_bind_transforms, skin_mats);
        if (!composed)
        {
            return std::unexpected(MakeActorError(AnimatedActorErrorCode::SkinningFailed,
                "failed to compose skinning matrix palette"));
        }

        const auto& bind_positions = actor.model.mesh.positions;
        const auto& influences = *actor.model.skin_influences;

        SkinnedMeshFrame frame;
        frame.positions.reserve(bind_positions.size());
        frame.uvs = actor.uvs;
        frame.indices = actor.model.mesh.triangle_indices;

        Float3IR bmin{};
        Float3IR bmax{};
        for (std::size_t i = 0U; i < bind_positions.size(); ++i)
        {
            const Float3IR skinned =
                SkinVertexPosition(bind_positions[i], skin_mats, influences[i]);
            if (!IsFiniteVec3(skinned))
            {
                return std::unexpected(MakeActorError(AnimatedActorErrorCode::NonFiniteOutput,
                    "skinned vertex coordinate is not finite"));
            }
            if (i == 0U)
            {
                bmin = skinned;
                bmax = skinned;
            }
            else
            {
                bmin.x = std::min(bmin.x, skinned.x);
                bmin.y = std::min(bmin.y, skinned.y);
                bmin.z = std::min(bmin.z, skinned.z);
                bmax.x = std::max(bmax.x, skinned.x);
                bmax.y = std::max(bmax.y, skinned.y);
                bmax.z = std::max(bmax.z, skinned.z);
            }
            frame.positions.push_back(skinned);
        }
        frame.bounds_min = bmin;
        frame.bounds_max = bmax;
        return frame;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeActorError(AnimatedActorErrorCode::AllocationFailed,
            "skinned mesh frame allocation failed"));
    }
}

[[nodiscard]] bool IsValidBlendWeight(const float weight) noexcept
{
    return std::isfinite(weight) && weight >= 0.0F && weight <= 1.0F;
}

[[nodiscard]] AnimatedActorResult<SkinnedMeshFrame> EvaluateValidatedActorPose(
    const DiagnosticActorAsset& actor, const SkeletonTrsPose& pose) noexcept
{
    if (pose.joint_transforms.size() != actor.model.skeleton->joints.size())
    {
        return std::unexpected(MakeActorError(AnimatedActorErrorCode::PoseEvaluationFailed,
            "skeleton TRS pose joint count does not match actor skeleton"));
    }
    const auto local_pose = ToPoseIR(pose);
    if (!local_pose)
    {
        const AnimatedActorErrorCode code =
            local_pose.error().code == AnimationClipErrorCode::AllocationFailed
                ? AnimatedActorErrorCode::AllocationFailed
                : AnimatedActorErrorCode::PoseEvaluationFailed;
        return std::unexpected(
            MakeActorError(code, "failed to convert TRS pose into PoseIR"));
    }
    return SkinPoseIntoFrame(actor, *local_pose);
}
} // namespace

std::string_view AnimatedActorErrorCodeName(const AnimatedActorErrorCode code) noexcept
{
    switch (code)
    {
    case AnimatedActorErrorCode::InvalidActor:
        return "invalid-actor";
    case AnimatedActorErrorCode::AnimationFailed:
        return "animation-failed";
    case AnimatedActorErrorCode::PoseEvaluationFailed:
        return "pose-evaluation-failed";
    case AnimatedActorErrorCode::SkinningFailed:
        return "skinning-failed";
    case AnimatedActorErrorCode::NonFiniteOutput:
        return "non-finite-output";
    case AnimatedActorErrorCode::AllocationFailed:
        return "allocation-failed";
    }
    return "unknown";
}

AnimatedActorResult<DiagnosticActorAsset> BuildDiagnosticHumanoidActor() noexcept
{
    try
    {
        SkeletonIR skeleton;
        skeleton.joints.reserve(kDiagnosticHumanoidJointCount);

        auto add_joint = [&](const char* name, const std::optional<std::uint32_t> parent,
                             const DiagnosticHumanoidJoint j) {
            skeleton.joints.push_back(JointIR{
                .name = name,
                .parent_index = parent,
                .local_bind_transform = TranslationMatrix(kJointBindLocalOffsets[JointId(j)]),
            });
        };

        add_joint("pelvis", std::nullopt, DiagnosticHumanoidJoint::Pelvis);
        add_joint("torso", JointId(DiagnosticHumanoidJoint::Pelvis), DiagnosticHumanoidJoint::Torso);
        add_joint("head", JointId(DiagnosticHumanoidJoint::Torso), DiagnosticHumanoidJoint::Head);
        add_joint("arm_l", JointId(DiagnosticHumanoidJoint::Torso), DiagnosticHumanoidJoint::ArmL);
        add_joint(
            "forearm_l", JointId(DiagnosticHumanoidJoint::ArmL), DiagnosticHumanoidJoint::ForearmL);
        add_joint("arm_r", JointId(DiagnosticHumanoidJoint::Torso), DiagnosticHumanoidJoint::ArmR);
        add_joint(
            "forearm_r", JointId(DiagnosticHumanoidJoint::ArmR), DiagnosticHumanoidJoint::ForearmR);
        add_joint(
            "thigh_l", JointId(DiagnosticHumanoidJoint::Pelvis), DiagnosticHumanoidJoint::ThighL);
        add_joint(
            "shin_l", JointId(DiagnosticHumanoidJoint::ThighL), DiagnosticHumanoidJoint::ShinL);
        add_joint(
            "thigh_r", JointId(DiagnosticHumanoidJoint::Pelvis), DiagnosticHumanoidJoint::ThighR);
        add_joint(
            "shin_r", JointId(DiagnosticHumanoidJoint::ThighR), DiagnosticHumanoidJoint::ShinR);

        const auto bind_global = EvaluateBindPose(skeleton);
        if (!bind_global)
        {
            return std::unexpected(MakeActorError(AnimatedActorErrorCode::PoseEvaluationFailed,
                "failed to evaluate humanoid bind pose"));
        }

        // Pure-translation bind matrices invert by negating the translation column.
        std::vector<Matrix4x4IR> inverse_bind;
        inverse_bind.reserve(kDiagnosticHumanoidJointCount);
        for (const Matrix4x4IR& m : bind_global->joint_global_transforms)
        {
            inverse_bind.push_back(TranslationMatrix(
                Float3IR{.x = -m.row_major[3], .y = -m.row_major[7], .z = -m.row_major[11]}));
        }

        ModelIR model;
        model.skeleton = std::move(skeleton);
        model.skin_influences = std::vector<SkinInfluenceIR>{};
        std::vector<std::array<float, 2>> uvs;

        const auto j_pelvis = JointId(DiagnosticHumanoidJoint::Pelvis);
        const auto j_torso = JointId(DiagnosticHumanoidJoint::Torso);
        const auto j_head = JointId(DiagnosticHumanoidJoint::Head);
        const auto j_arm_l = JointId(DiagnosticHumanoidJoint::ArmL);
        const auto j_fore_l = JointId(DiagnosticHumanoidJoint::ForearmL);
        const auto j_arm_r = JointId(DiagnosticHumanoidJoint::ArmR);
        const auto j_fore_r = JointId(DiagnosticHumanoidJoint::ForearmR);
        const auto j_thigh_l = JointId(DiagnosticHumanoidJoint::ThighL);
        const auto j_shin_l = JointId(DiagnosticHumanoidJoint::ShinL);
        const auto j_thigh_r = JointId(DiagnosticHumanoidJoint::ThighR);
        const auto j_shin_r = JointId(DiagnosticHumanoidJoint::ShinR);

        // Pelvis, torso (blended seam at waist), head.
        AppendLimbBox(model, uvs, {-0.18F, -0.11F, 0.84F}, {0.18F, 0.11F, 1.04F},
            RigidInfluence(j_pelvis), BlendedInfluence(j_pelvis, 0.7F, j_torso, 0.3F));
        AppendLimbBox(model, uvs, {-0.20F, -0.12F, 1.04F}, {0.20F, 0.12F, 1.52F},
            BlendedInfluence(j_torso, 0.75F, j_pelvis, 0.25F), RigidInfluence(j_torso));
        AppendLimbBox(model, uvs, {-0.11F, -0.11F, 1.54F}, {0.11F, 0.11F, 1.78F},
            BlendedInfluence(j_head, 0.8F, j_torso, 0.2F), RigidInfluence(j_head));

        // Left & right arms (blended shoulder/elbow transitions).
        AppendLimbBox(model, uvs, {-0.32F, -0.06F, 1.18F}, {-0.20F, 0.06F, 1.48F},
            BlendedInfluence(j_arm_l, 0.75F, j_fore_l, 0.25F),
            BlendedInfluence(j_arm_l, 0.8F, j_torso, 0.2F));
        AppendLimbBox(model, uvs, {-0.31F, -0.05F, 0.88F}, {-0.21F, 0.05F, 1.18F},
            RigidInfluence(j_fore_l), BlendedInfluence(j_fore_l, 0.75F, j_arm_l, 0.25F));
        AppendLimbBox(model, uvs, {0.20F, -0.06F, 1.18F}, {0.32F, 0.06F, 1.48F},
            BlendedInfluence(j_arm_r, 0.75F, j_fore_r, 0.25F),
            BlendedInfluence(j_arm_r, 0.8F, j_torso, 0.2F));
        AppendLimbBox(model, uvs, {0.21F, -0.05F, 0.88F}, {0.31F, 0.05F, 1.18F},
            RigidInfluence(j_fore_r), BlendedInfluence(j_fore_r, 0.75F, j_arm_r, 0.25F));

        // Left & right legs (blended hip/knee transitions).
        AppendLimbBox(model, uvs, {-0.18F, -0.08F, 0.44F}, {-0.06F, 0.08F, 0.86F},
            BlendedInfluence(j_thigh_l, 0.75F, j_shin_l, 0.25F),
            BlendedInfluence(j_thigh_l, 0.8F, j_pelvis, 0.2F));
        AppendLimbBox(model, uvs, {-0.17F, -0.07F, 0.00F}, {-0.07F, 0.07F, 0.44F},
            RigidInfluence(j_shin_l), BlendedInfluence(j_shin_l, 0.75F, j_thigh_l, 0.25F));
        AppendLimbBox(model, uvs, {0.06F, -0.08F, 0.44F}, {0.18F, 0.08F, 0.86F},
            BlendedInfluence(j_thigh_r, 0.75F, j_shin_r, 0.25F),
            BlendedInfluence(j_thigh_r, 0.8F, j_pelvis, 0.2F));
        AppendLimbBox(model, uvs, {0.07F, -0.07F, 0.00F}, {0.17F, 0.07F, 0.44F},
            RigidInfluence(j_shin_r), BlendedInfluence(j_shin_r, 0.75F, j_thigh_r, 0.25F));

        DiagnosticActorAsset asset{
            .model = std::move(model),
            .uvs = std::move(uvs),
            .inverse_bind_transforms = std::move(inverse_bind),
        };
        if (const auto valid = ValidateActorAsset(asset); !valid)
            return std::unexpected(valid.error());
        return asset;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeActorError(AnimatedActorErrorCode::AllocationFailed,
            "diagnostic humanoid allocation failed"));
    }
}

AnimationClipResult<AnimationClip> BuildDiagnosticIdleClip(const SkeletonIR& skeleton) noexcept
{
    if (!ValidateDiagnosticHumanoidSkeleton(skeleton))
    {
        return std::unexpected(MakeClipError(AnimationClipErrorCode::InvalidSkeleton,
            "idle clip requires the 11-joint diagnostic humanoid skeleton"));
    }
    try
    {
        AnimationClip clip;
        clip.name = "diagnostic_idle";
        clip.duration_seconds = 2.0F;

        auto make_track = [&](const DiagnosticHumanoidJoint j,
                              const std::array<AnimationKeyframe, 3U>& keys) {
            AnimationJointTrack track{.joint_index = JointId(j)};
            track.keyframes.assign(keys.begin(), keys.end());
            clip.tracks.push_back(std::move(track));
        };

        // Subtle torso breathing bob and slight head yaw scan; all other joints hold bind offset.
        const Float3IR torso_base = kJointBindLocalOffsets[JointId(DiagnosticHumanoidJoint::Torso)];
        make_track(DiagnosticHumanoidJoint::Torso, {{
            {.time_seconds = 0.0F, .transform = {.translation = torso_base}},
            {.time_seconds = 1.0F,
                .transform = {.translation = {torso_base.x, torso_base.y, torso_base.z + 0.025F}}},
            {.time_seconds = 2.0F, .transform = {.translation = torso_base}},
        }});

        const Float3IR head_base = kJointBindLocalOffsets[JointId(DiagnosticHumanoidJoint::Head)];
        make_track(DiagnosticHumanoidJoint::Head, {{
            {.time_seconds = 0.0F, .transform = {.translation = head_base, .rotation = QuatAxisZ(0.0F)}},
            {.time_seconds = 1.0F,
                .transform = {.translation = head_base, .rotation = QuatAxisZ(0.12F)}},
            {.time_seconds = 2.0F, .transform = {.translation = head_base, .rotation = QuatAxisZ(0.0F)}},
        }});

        for (const DiagnosticHumanoidJoint j : {DiagnosticHumanoidJoint::Pelvis,
                 DiagnosticHumanoidJoint::ArmL, DiagnosticHumanoidJoint::ForearmL,
                 DiagnosticHumanoidJoint::ArmR, DiagnosticHumanoidJoint::ForearmR,
                 DiagnosticHumanoidJoint::ThighL, DiagnosticHumanoidJoint::ShinL,
                 DiagnosticHumanoidJoint::ThighR, DiagnosticHumanoidJoint::ShinR})
        {
            const Float3IR base = kJointBindLocalOffsets[JointId(j)];
            make_track(j, {{
                {.time_seconds = 0.0F, .transform = {.translation = base}},
                {.time_seconds = 1.0F, .transform = {.translation = base}},
                {.time_seconds = 2.0F, .transform = {.translation = base}},
            }});
        }

        if (const auto valid = ValidateAnimationClip(clip, skeleton); !valid)
            return std::unexpected(valid.error());
        return clip;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeClipError(
            AnimationClipErrorCode::AllocationFailed, "idle clip allocation failed"));
    }
}

AnimationClipResult<AnimationClip> BuildDiagnosticWalkClip(const SkeletonIR& skeleton) noexcept
{
    if (!ValidateDiagnosticHumanoidSkeleton(skeleton))
    {
        return std::unexpected(MakeClipError(AnimationClipErrorCode::InvalidSkeleton,
            "walk clip requires the 11-joint diagnostic humanoid skeleton"));
    }
    try
    {
        AnimationClip clip;
        clip.name = "diagnostic_walk";
        clip.duration_seconds = 1.0F;

        auto make_swing = [&](const DiagnosticHumanoidJoint j, const float a0, const float a1,
                              const float a2, const float a3) {
            const Float3IR base = kJointBindLocalOffsets[JointId(j)];
            AnimationJointTrack track{.joint_index = JointId(j)};
            track.keyframes = {
                {.time_seconds = 0.00F, .transform = {.translation = base, .rotation = QuatAxisX(a0)}},
                {.time_seconds = 0.25F, .transform = {.translation = base, .rotation = QuatAxisX(a1)}},
                {.time_seconds = 0.50F, .transform = {.translation = base, .rotation = QuatAxisX(a2)}},
                {.time_seconds = 0.75F, .transform = {.translation = base, .rotation = QuatAxisX(a3)}},
                {.time_seconds = 1.00F, .transform = {.translation = base, .rotation = QuatAxisX(a0)}},
            };
            clip.tracks.push_back(std::move(track));
        };

        // Pelvis bob (2 cycles per stride).
        {
            const Float3IR p = kJointBindLocalOffsets[JointId(DiagnosticHumanoidJoint::Pelvis)];
            AnimationJointTrack track{.joint_index = JointId(DiagnosticHumanoidJoint::Pelvis)};
            track.keyframes = {
                {.time_seconds = 0.00F, .transform = {.translation = p}},
                {.time_seconds = 0.25F, .transform = {.translation = {p.x, p.y, p.z + 0.04F}}},
                {.time_seconds = 0.50F, .transform = {.translation = p}},
                {.time_seconds = 0.75F, .transform = {.translation = {p.x, p.y, p.z + 0.04F}}},
                {.time_seconds = 1.00F, .transform = {.translation = p}},
            };
            clip.tracks.push_back(std::move(track));
        }

        // Torso & head hold steady forward posture.
        make_swing(DiagnosticHumanoidJoint::Torso, 0.05F, 0.05F, 0.05F, 0.05F);
        make_swing(DiagnosticHumanoidJoint::Head, -0.04F, -0.04F, -0.04F, -0.04F);

        // Opposite-phase arm and leg swings.
        make_swing(DiagnosticHumanoidJoint::ThighL, 0.0F, 0.45F, 0.0F, -0.45F);
        make_swing(DiagnosticHumanoidJoint::ShinL, 0.0F, -0.35F, 0.0F, -0.10F);
        make_swing(DiagnosticHumanoidJoint::ThighR, 0.0F, -0.45F, 0.0F, 0.45F);
        make_swing(DiagnosticHumanoidJoint::ShinR, 0.0F, -0.10F, 0.0F, -0.35F);

        make_swing(DiagnosticHumanoidJoint::ArmL, 0.0F, -0.35F, 0.0F, 0.35F);
        make_swing(DiagnosticHumanoidJoint::ForearmL, 0.15F, 0.05F, 0.15F, 0.30F);
        make_swing(DiagnosticHumanoidJoint::ArmR, 0.0F, 0.35F, 0.0F, -0.35F);
        make_swing(DiagnosticHumanoidJoint::ForearmR, 0.15F, 0.30F, 0.15F, 0.05F);

        if (const auto valid = ValidateAnimationClip(clip, skeleton); !valid)
            return std::unexpected(valid.error());
        return clip;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeClipError(
            AnimationClipErrorCode::AllocationFailed, "walk clip allocation failed"));
    }
}

AnimationClipResult<AnimationClip> BuildDiagnosticCrouchClip(const SkeletonIR& skeleton) noexcept
{
    if (!ValidateDiagnosticHumanoidSkeleton(skeleton))
    {
        return std::unexpected(MakeClipError(AnimationClipErrorCode::InvalidSkeleton,
            "crouch clip requires the 11-joint diagnostic humanoid skeleton"));
    }
    try
    {
        AnimationClip clip;
        clip.name = "diagnostic_crouch";
        clip.duration_seconds = 2.0F;

        auto make_pose_track = [&](const DiagnosticHumanoidJoint j, const float angle_start,
                                   const float angle_mid) {
            const Float3IR base = kJointBindLocalOffsets[JointId(j)];
            AnimationJointTrack track{.joint_index = JointId(j)};
            track.keyframes = {
                {.time_seconds = 0.0F,
                    .transform = {.translation = base, .rotation = QuatAxisX(angle_start)}},
                {.time_seconds = 1.0F,
                    .transform = {.translation = base, .rotation = QuatAxisX(angle_mid)}},
                {.time_seconds = 2.0F,
                    .transform = {.translation = base, .rotation = QuatAxisX(angle_start)}},
            };
            clip.tracks.push_back(std::move(track));
        };

        // Lowered pelvis (~0.28 units below standing bind height) with subtle breathing settle.
        {
            const Float3IR p = kJointBindLocalOffsets[JointId(DiagnosticHumanoidJoint::Pelvis)];
            AnimationJointTrack track{.joint_index = JointId(DiagnosticHumanoidJoint::Pelvis)};
            track.keyframes = {
                {.time_seconds = 0.0F, .transform = {.translation = {p.x, p.y, p.z - 0.28F}}},
                {.time_seconds = 1.0F, .transform = {.translation = {p.x, p.y, p.z - 0.295F}}},
                {.time_seconds = 2.0F, .transform = {.translation = {p.x, p.y, p.z - 0.28F}}},
            };
            clip.tracks.push_back(std::move(track));
        }

        // Forward crouch hunch on torso; counter-pitched head keeps gaze level toward -Y front.
        make_pose_track(DiagnosticHumanoidJoint::Torso, 0.36F, 0.39F);
        make_pose_track(DiagnosticHumanoidJoint::Head, -0.32F, -0.34F);

        // Compact tucked arms for low silhouette.
        make_pose_track(DiagnosticHumanoidJoint::ArmL, -0.45F, -0.48F);
        make_pose_track(DiagnosticHumanoidJoint::ForearmL, -0.65F, -0.62F);
        make_pose_track(DiagnosticHumanoidJoint::ArmR, -0.45F, -0.48F);
        make_pose_track(DiagnosticHumanoidJoint::ForearmR, -0.65F, -0.62F);

        // Bent knees: thighs pitch forward (-Y), shins fold back beneath pelvis near z=0.
        make_pose_track(DiagnosticHumanoidJoint::ThighL, -0.85F, -0.88F);
        make_pose_track(DiagnosticHumanoidJoint::ShinL, 1.45F, 1.49F);
        make_pose_track(DiagnosticHumanoidJoint::ThighR, -0.85F, -0.88F);
        make_pose_track(DiagnosticHumanoidJoint::ShinR, 1.45F, 1.49F);

        if (const auto valid = ValidateAnimationClip(clip, skeleton); !valid)
            return std::unexpected(valid.error());
        return clip;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeClipError(
            AnimationClipErrorCode::AllocationFailed, "crouch clip allocation failed"));
    }
}

AnimationClipResult<AnimationClip> BuildDiagnosticAimClip(const SkeletonIR& skeleton) noexcept
{
    if (!ValidateDiagnosticHumanoidSkeleton(skeleton))
    {
        return std::unexpected(MakeClipError(AnimationClipErrorCode::InvalidSkeleton,
            "aim clip requires the 11-joint diagnostic humanoid skeleton"));
    }
    try
    {
        AnimationClip clip;
        clip.name = "diagnostic_aim";
        clip.duration_seconds = 2.0F;

        auto make_pose_track = [&](const DiagnosticHumanoidJoint j, const float angle_start,
                                   const float angle_mid) {
            const Float3IR base = kJointBindLocalOffsets[JointId(j)];
            AnimationJointTrack track{.joint_index = JointId(j)};
            track.keyframes = {
                {.time_seconds = 0.0F,
                    .transform = {.translation = base, .rotation = QuatAxisX(angle_start)}},
                {.time_seconds = 1.0F,
                    .transform = {.translation = base, .rotation = QuatAxisX(angle_mid)}},
                {.time_seconds = 2.0F,
                    .transform = {.translation = base, .rotation = QuatAxisX(angle_start)}},
            };
            clip.tracks.push_back(std::move(track));
        };

        // Slight braced pelvis drop with controlled breathing stillness.
        {
            const Float3IR p = kJointBindLocalOffsets[JointId(DiagnosticHumanoidJoint::Pelvis)];
            AnimationJointTrack track{.joint_index = JointId(DiagnosticHumanoidJoint::Pelvis)};
            track.keyframes = {
                {.time_seconds = 0.0F, .transform = {.translation = {p.x, p.y, p.z - 0.04F}}},
                {.time_seconds = 1.0F, .transform = {.translation = {p.x, p.y, p.z - 0.05F}}},
                {.time_seconds = 2.0F, .transform = {.translation = {p.x, p.y, p.z - 0.04F}}},
            };
            clip.tracks.push_back(std::move(track));
        }

        // Slight forward braced torso and steady sighting head.
        make_pose_track(DiagnosticHumanoidJoint::Torso, 0.08F, 0.10F);
        make_pose_track(DiagnosticHumanoidJoint::Head, -0.07F, -0.09F);

        // Raised right arm/forearm aligned horizontally along -Y forward aim axis,
        // supported by raised left arm/forearm.
        make_pose_track(DiagnosticHumanoidJoint::ArmL, -1.00F, -1.02F);
        make_pose_track(DiagnosticHumanoidJoint::ForearmL, -0.55F, -0.54F);
        make_pose_track(DiagnosticHumanoidJoint::ArmR, -1.42F, -1.44F);
        make_pose_track(DiagnosticHumanoidJoint::ForearmR, -0.15F, -0.14F);

        // Athletic braced leg stance.
        make_pose_track(DiagnosticHumanoidJoint::ThighL, -0.22F, -0.24F);
        make_pose_track(DiagnosticHumanoidJoint::ShinL, 0.35F, 0.37F);
        make_pose_track(DiagnosticHumanoidJoint::ThighR, -0.18F, -0.20F);
        make_pose_track(DiagnosticHumanoidJoint::ShinR, 0.30F, 0.32F);

        if (const auto valid = ValidateAnimationClip(clip, skeleton); !valid)
            return std::unexpected(valid.error());
        return clip;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeClipError(
            AnimationClipErrorCode::AllocationFailed, "aim clip allocation failed"));
    }
}

AnimatedActorResult<SkinnedMeshFrame> EvaluateAnimatedActorMesh(
    const DiagnosticActorAsset& actor, const AnimationClip& clip, const float time_seconds,
    const bool looping) noexcept
{
    if (const auto valid = ValidateActorAsset(actor); !valid)
        return std::unexpected(valid.error());

    const auto local_pose =
        SampleAnimationClipPoseIR(clip, *actor.model.skeleton, time_seconds, looping);
    if (!local_pose)
    {
        return std::unexpected(MakeActorError(AnimatedActorErrorCode::AnimationFailed,
            "failed to sample animation clip for actor"));
    }
    return SkinPoseIntoFrame(actor, *local_pose);
}

AnimatedActorResult<SkinnedMeshFrame> EvaluateBlendedAnimatedActorMesh(
    const DiagnosticActorAsset& actor, const AnimationClip& clip_a, const float time_a,
    const AnimationClip& clip_b, const float time_b, const float blend_alpha,
    const bool looping_a, const bool looping_b) noexcept
{
    if (const auto valid = ValidateActorAsset(actor); !valid)
        return std::unexpected(valid.error());

    const auto pose_a = SampleAnimationClip(clip_a, *actor.model.skeleton, time_a, looping_a);
    if (!pose_a)
    {
        return std::unexpected(MakeActorError(AnimatedActorErrorCode::AnimationFailed,
            "failed to sample clip_a for blended actor evaluation"));
    }
    const auto pose_b = SampleAnimationClip(clip_b, *actor.model.skeleton, time_b, looping_b);
    if (!pose_b)
    {
        return std::unexpected(MakeActorError(AnimatedActorErrorCode::AnimationFailed,
            "failed to sample clip_b for blended actor evaluation"));
    }
    const auto blended = BlendSkeletonPoses(*pose_a, *pose_b, blend_alpha);
    if (!blended)
    {
        return std::unexpected(MakeActorError(AnimatedActorErrorCode::AnimationFailed,
            "failed to blend sampled actor poses"));
    }
    return EvaluateValidatedActorPose(actor, *blended);
}

AnimatedActorResult<SkinnedMeshFrame> EvaluateAnimatedActorPose(
    const DiagnosticActorAsset& actor, const SkeletonTrsPose& pose) noexcept
{
    if (const auto valid = ValidateActorAsset(actor); !valid)
        return std::unexpected(valid.error());
    return EvaluateValidatedActorPose(actor, pose);
}

AnimatedActorResult<SkinnedMeshFrame> EvaluateTacticalActorMesh(
    const DiagnosticActorAsset& actor, const AnimationClip& idle_clip,
    const AnimationClip& walk_clip, const AnimationClip& crouch_clip,
    const AnimationClip& aim_clip, const float anim_time, const float walk_blend,
    const float crouch_blend, const float aim_blend) noexcept
{
    if (const auto valid = ValidateActorAsset(actor); !valid)
        return std::unexpected(valid.error());

    if (!std::isfinite(anim_time) || !IsValidBlendWeight(walk_blend) ||
        !IsValidBlendWeight(crouch_blend) || !IsValidBlendWeight(aim_blend))
    {
        return std::unexpected(MakeActorError(AnimatedActorErrorCode::AnimationFailed,
            "tactical evaluation requires finite anim_time and blend weights in [0, 1]"));
    }

    const SkeletonIR& skeleton = *actor.model.skeleton;
    const auto idle_pose = SampleAnimationClip(idle_clip, skeleton, anim_time, true);
    if (!idle_pose)
    {
        return std::unexpected(MakeActorError(AnimatedActorErrorCode::AnimationFailed,
            "failed to sample idle clip for tactical actor evaluation"));
    }
    const auto walk_pose = SampleAnimationClip(walk_clip, skeleton, anim_time, true);
    if (!walk_pose)
    {
        return std::unexpected(MakeActorError(AnimatedActorErrorCode::AnimationFailed,
            "failed to sample walk clip for tactical actor evaluation"));
    }

    auto current_pose = BlendSkeletonPoses(*idle_pose, *walk_pose, walk_blend);
    if (!current_pose)
    {
        return std::unexpected(MakeActorError(AnimatedActorErrorCode::AnimationFailed,
            "failed to blend idle and walk poses for tactical actor evaluation"));
    }

    if (crouch_blend > 0.0F)
    {
        const auto crouch_pose = SampleAnimationClip(crouch_clip, skeleton, anim_time, true);
        if (!crouch_pose)
        {
            return std::unexpected(MakeActorError(AnimatedActorErrorCode::AnimationFailed,
                "failed to sample crouch clip for tactical actor evaluation"));
        }
        current_pose = BlendSkeletonPoses(*current_pose, *crouch_pose, crouch_blend);
        if (!current_pose)
        {
            return std::unexpected(MakeActorError(AnimatedActorErrorCode::AnimationFailed,
                "failed to blend crouch pose for tactical actor evaluation"));
        }
    }

    if (aim_blend > 0.0F)
    {
        const auto aim_pose = SampleAnimationClip(aim_clip, skeleton, anim_time, true);
        if (!aim_pose)
        {
            return std::unexpected(MakeActorError(AnimatedActorErrorCode::AnimationFailed,
                "failed to sample aim clip for tactical actor evaluation"));
        }
        current_pose = BlendSkeletonPoses(*current_pose, *aim_pose, aim_blend);
        if (!current_pose)
        {
            return std::unexpected(MakeActorError(AnimatedActorErrorCode::AnimationFailed,
                "failed to blend aim pose for tactical actor evaluation"));
        }
    }

    return EvaluateValidatedActorPose(actor, *current_pose);
}
} // namespace omega::runtime
