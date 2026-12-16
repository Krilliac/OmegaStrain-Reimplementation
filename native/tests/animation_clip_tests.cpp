#include "omega/runtime/animation_clip.h"

#include "omega/asset/model_ir.h"
#include "omega/runtime/model_pose_evaluation.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string_view>
#include <vector>

namespace
{
using omega::asset::Float3IR;
using omega::asset::JointIR;
using omega::asset::kIdentityMatrix4x4IR;
using omega::asset::Matrix4x4IR;
using omega::asset::SkeletonIR;
using omega::asset::SkinInfluenceIR;
using omega::runtime::AnimationClip;
using omega::runtime::AnimationClipErrorCode;
using omega::runtime::AnimationClipErrorCodeName;
using omega::runtime::AnimationJointTrack;
using omega::runtime::AnimationKeyframe;
using omega::runtime::BlendSkeletonPoses;
using omega::runtime::ComposeSkinningMatrices;
using omega::runtime::EvaluatePose;
using omega::runtime::JointTrsTransform;
using omega::runtime::Quaternion;
using omega::runtime::SampleAnimationClip;
using omega::runtime::SampleAnimationClipPoseIR;
using omega::runtime::SkeletonTrsPose;
using omega::runtime::SkinVertexPosition;
using omega::runtime::SlerpQuaternion;
using omega::runtime::ToPoseIR;
using omega::runtime::TrsToMatrix4x4;
using omega::runtime::ValidateAnimationClip;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] bool Near(const float a, const float b, const float eps = 1e-4F) noexcept
{
    return std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= eps;
}

[[nodiscard]] Quaternion QuatAxisZ(const float radians) noexcept
{
    const float half = radians * 0.5F;
    return Quaternion{.x = 0.0F, .y = 0.0F, .z = std::sin(half), .w = std::cos(half)};
}

[[nodiscard]] SkeletonIR MakeTwoJointSkeleton()
{
    SkeletonIR skeleton;
    skeleton.joints = {
        JointIR{.name = "root", .parent_index = std::nullopt, .local_bind_transform = kIdentityMatrix4x4IR},
        JointIR{
            .name = "arm",
            .parent_index = 0U,
            .local_bind_transform =
                Matrix4x4IR{
                    .row_major = {
                        1.0F, 0.0F, 0.0F, 2.0F,
                        0.0F, 1.0F, 0.0F, 0.0F,
                        0.0F, 0.0F, 1.0F, 0.0F,
                        0.0F, 0.0F, 0.0F, 1.0F,
                    },
                },
        },
    };
    return skeleton;
}

void TestSlerpShortestArcAndSmallAngle()
{
    constexpr float kPi = 3.14159265358979323846F;
    const Quaternion id{};
    const Quaternion rot90 = QuatAxisZ(kPi * 0.5F);
    // Antiparallel hemisphere representation of rot90 (-q represents the exact same rotation).
    const Quaternion neg_rot90{.x = -rot90.x, .y = -rot90.y, .z = -rot90.z, .w = -rot90.w};

    const auto mid_pos = SlerpQuaternion(id, rot90, 0.5F);
    const auto mid_neg = SlerpQuaternion(id, neg_rot90, 0.5F);
    Check(mid_pos.has_value() && mid_neg.has_value(), "slerp succeeds on both hemispheres");
    if (mid_pos && mid_neg)
    {
        const Quaternion rot45 = QuatAxisZ(kPi * 0.25F);
        Check(Near(mid_pos->z, rot45.z) && Near(mid_pos->w, rot45.w),
            "slerp midpoint of 0..90 deg is 45 deg");
        Check(Near(mid_neg->z, rot45.z) && Near(mid_neg->w, rot45.w),
            "hemisphere flip takes shortest arc to 45 deg instead of 225 deg");
    }

    // Small-angle NLERP fallback stays unit length and finite.
    const Quaternion tiny = QuatAxisZ(1e-4F);
    const auto small = SlerpQuaternion(id, tiny, 0.5F);
    Check(small.has_value(), "small-angle NLERP fallback succeeds");
    if (small)
    {
        const float norm = std::sqrt(
            small->x * small->x + small->y * small->y + small->z * small->z + small->w * small->w);
        Check(Near(norm, 1.0F) && Near(small->z, std::sin(2.5e-5F)),
            "small-angle NLERP result is unit length and accurate");
    }

    // Reject non-unit quaternion and out-of-range alpha.
    Check(!SlerpQuaternion(Quaternion{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 2.0F}, id, 0.5F)
               .has_value(),
        "non-unit quaternion rejected");
    Check(!SlerpQuaternion(id, rot90, -0.1F).has_value(), "negative alpha rejected");
    Check(!SlerpQuaternion(id, rot90, 1.1F).has_value(), "alpha > 1 rejected");
    Check(!SlerpQuaternion(id, rot90, std::numeric_limits<float>::quiet_NaN()).has_value(),
        "NaN alpha rejected");
}

void TestValidationRejections()
{
    const SkeletonIR skel = MakeTwoJointSkeleton();
    AnimationClip valid{
        .name = "walk_synth",
        .duration_seconds = 1.0F,
        .tracks = {
            AnimationJointTrack{
                .joint_index = 0U,
                .keyframes = {
                    AnimationKeyframe{.time_seconds = 0.0F, .transform = {}},
                    AnimationKeyframe{.time_seconds = 1.0F, .transform = {}},
                },
            },
        },
    };
    Check(ValidateAnimationClip(valid, skel).has_value(), "valid clip passes validation");

    {
        SkeletonIR empty_skel;
        const auto res = ValidateAnimationClip(valid, empty_skel);
        Check(!res && res.error().code == AnimationClipErrorCode::InvalidSkeleton,
            "empty skeleton rejected");
    }
    {
        AnimationClip bad = valid;
        bad.duration_seconds = -0.5F;
        const auto res = ValidateAnimationClip(bad, skel);
        Check(!res && res.error().code == AnimationClipErrorCode::InvalidDuration,
            "negative duration rejected");
    }
    {
        AnimationClip bad = valid;
        bad.tracks[0].joint_index = 99U;
        const auto res = ValidateAnimationClip(bad, skel);
        Check(!res && res.error().code == AnimationClipErrorCode::InvalidTrack,
            "out-of-range track joint index rejected");
    }
    {
        AnimationClip bad = valid;
        bad.tracks.push_back(bad.tracks[0]);
        const auto res = ValidateAnimationClip(bad, skel);
        Check(!res && res.error().code == AnimationClipErrorCode::DuplicateJointTrack,
            "duplicate joint track rejected");
    }
    {
        AnimationClip bad = valid;
        bad.tracks[0].keyframes.clear();
        const auto res = ValidateAnimationClip(bad, skel);
        Check(!res && res.error().code == AnimationClipErrorCode::EmptyKeyframes,
            "empty keyframes rejected");
    }
    {
        AnimationClip bad = valid;
        bad.tracks[0].keyframes[1].time_seconds = 0.0F;
        const auto res = ValidateAnimationClip(bad, skel);
        Check(!res && res.error().code == AnimationClipErrorCode::NonMonotonicTimestamp,
            "non-strictly-increasing timestamps rejected");
    }
    {
        AnimationClip bad = valid;
        bad.tracks[0].keyframes[1].time_seconds = 1.5F;
        const auto res = ValidateAnimationClip(bad, skel);
        Check(!res && res.error().code == AnimationClipErrorCode::TimestampOutOfRange,
            "timestamp beyond duration rejected");
    }
    {
        AnimationClip bad = valid;
        bad.tracks[0].keyframes[0].transform.translation.x =
            std::numeric_limits<float>::quiet_NaN();
        const auto res = ValidateAnimationClip(bad, skel);
        Check(!res && res.error().code == AnimationClipErrorCode::NonFiniteValue,
            "NaN translation rejected");
    }
    {
        AnimationClip bad = valid;
        bad.tracks[0].keyframes[0].transform.rotation = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 0.0F};
        const auto res = ValidateAnimationClip(bad, skel);
        Check(!res && res.error().code == AnimationClipErrorCode::NonUnitQuaternion,
            "zero quaternion rejected");
    }
    Check(AnimationClipErrorCodeName(AnimationClipErrorCode::NonUnitQuaternion) ==
              "non-unit-quaternion",
        "error code diagnostic names are stable");
}

void TestSampleBlendAndSkinningPipelineEndToEnd()
{
    constexpr float kPi = 3.14159265358979323846F;
    const SkeletonIR skel = MakeTwoJointSkeleton();

    // Clip A: root translates (0->4 along X) over 2s; arm rotates 0->90 deg around Z at local (2,0,0).
    AnimationClip clip_a{
        .name = "clip_a",
        .duration_seconds = 2.0F,
        .tracks = {
            AnimationJointTrack{
                .joint_index = 0U,
                .keyframes = {
                    AnimationKeyframe{
                        .time_seconds = 0.0F,
                        .transform = {.translation = {0.0F, 0.0F, 0.0F}},
                    },
                    AnimationKeyframe{
                        .time_seconds = 2.0F,
                        .transform = {.translation = {4.0F, 0.0F, 0.0F}},
                    },
                },
            },
            AnimationJointTrack{
                .joint_index = 1U,
                .keyframes = {
                    AnimationKeyframe{
                        .time_seconds = 0.0F,
                        .transform = {.translation = {2.0F, 0.0F, 0.0F},
                            .rotation = QuatAxisZ(0.0F)},
                    },
                    AnimationKeyframe{
                        .time_seconds = 2.0F,
                        .transform = {.translation = {2.0F, 0.0F, 0.0F},
                            .rotation = QuatAxisZ(kPi * 0.5F)},
                    },
                },
            },
        },
    };

    // Clamped vs looping sampling.
    const auto clamped_end = SampleAnimationClip(clip_a, skel, 5.0F, false);
    const auto looped_mid = SampleAnimationClip(clip_a, skel, 3.0F, true); // 3.0 % 2.0 == 1.0
    const auto looped_neg = SampleAnimationClip(clip_a, skel, -1.0F, true); // wraps to 1.0
    Check(clamped_end.has_value() && looped_mid.has_value() && looped_neg.has_value(),
        "clamped and looping clip sampling succeed");
    if (clamped_end && looped_mid && looped_neg)
    {
        Check(Near(clamped_end->joint_transforms[0].translation.x, 4.0F),
            "clamped sampling beyond duration holds final keyframe");
        Check(Near(looped_mid->joint_transforms[0].translation.x, 2.0F),
            "looping sampling wraps t=3.0 onto t=1.0");
        Check(Near(looped_neg->joint_transforms[0].translation.x, 2.0F),
            "looping sampling wraps negative time t=-1.0 onto t=1.0");
    }

    // Pose blending between t=0 and t=2 at alpha=0.5 matches sampled t=1.
    const auto pose_start = SampleAnimationClip(clip_a, skel, 0.0F, false);
    const auto pose_end = SampleAnimationClip(clip_a, skel, 2.0F, false);
    Check(pose_start.has_value() && pose_end.has_value(), "endpoint samples succeed");
    if (pose_start && pose_end)
    {
        const auto blended = BlendSkeletonPoses(*pose_start, *pose_end, 0.5F);
        Check(blended.has_value(), "BlendSkeletonPoses succeeds");
        if (blended && looped_mid)
        {
            Check(Near(blended->joint_transforms[0].translation.x,
                      looped_mid->joint_transforms[0].translation.x) &&
                      Near(blended->joint_transforms[1].rotation.z,
                          looped_mid->joint_transforms[1].rotation.z),
                "50% pose blend matches midpoint clip sample");
        }
        // Reject size mismatch and invalid alpha.
        SkeletonTrsPose short_pose;
        short_pose.joint_transforms.push_back(JointTrsTransform{});
        Check(!BlendSkeletonPoses(*pose_start, short_pose, 0.5F).has_value(),
            "BlendSkeletonPoses rejects mismatched joint count");
        Check(!BlendSkeletonPoses(*pose_start, *pose_end, 1.5F).has_value(),
            "BlendSkeletonPoses rejects alpha > 1");
    }

    // End-to-end feed into EvaluatePose -> ComposeSkinningMatrices -> SkinVertexPosition.
    // At t=2.0: root is at (4,0,0); arm is at local (2,0,0) rotated +90 deg around Z ->
    // global arm origin is (6,0,0) with X-axis pointing along +Y.
    // Inverse bind of joint 1 is translation(-2, 0, 0).
    // A bind-pose vertex at (3, 0, 0) (which is +1 along joint 1's local X) skinned 100% to
    // joint 1 must land at (6, 1, 0)!
    const auto pose_ir = SampleAnimationClipPoseIR(clip_a, skel, 2.0F, false);
    Check(pose_ir.has_value(), "SampleAnimationClipPoseIR succeeds");
    if (pose_ir)
    {
        const auto global_pose = EvaluatePose(skel, *pose_ir);
        Check(global_pose.has_value(), "EvaluatePose accepts sampled PoseIR cleanly");
        if (global_pose)
        {
            const std::array<Matrix4x4IR, 2U> inv_bind{
                kIdentityMatrix4x4IR,
                Matrix4x4IR{
                    .row_major = {
                        1.0F, 0.0F, 0.0F, -2.0F,
                        0.0F, 1.0F, 0.0F, 0.0F,
                        0.0F, 0.0F, 1.0F, 0.0F,
                        0.0F, 0.0F, 0.0F, 1.0F,
                    },
                },
            };
            std::array<Matrix4x4IR, 2U> skin_mats{};
            const auto composed = ComposeSkinningMatrices(
                global_pose->joint_global_transforms, inv_bind, skin_mats);
            Check(composed.has_value(), "ComposeSkinningMatrices succeeds on evaluated pose");
            if (composed)
            {
                const SkinInfluenceIR inf{
                    .joint_indices = {1U, 0U, 0U, 0U},
                    .weights = {1.0F, 0.0F, 0.0F, 0.0F},
                    .used_influences = 1U,
                };
                const Float3IR skinned =
                    SkinVertexPosition(Float3IR{.x = 3.0F, .y = 0.0F, .z = 0.0F}, skin_mats, inf);
                Check(Near(skinned.x, 6.0F) && Near(skinned.y, 1.0F) && Near(skinned.z, 0.0F),
                    "end-to-end sampled -> evaluated -> skinned vertex lands at (6, 1, 0)");
            }
        }
    }

    // Verify ToPoseIR agrees with SampleAnimationClipPoseIR when all joints are animated.
    if (pose_end)
    {
        const auto via_trs = ToPoseIR(*pose_end);
        Check(via_trs.has_value() && pose_ir.has_value() && *via_trs == *pose_ir,
            "ToPoseIR matches SampleAnimationClipPoseIR when all joints are animated");
    }

    // Non-finite sample time fails closed.
    Check(!SampleAnimationClip(clip_a, skel, std::numeric_limits<float>::infinity(), true)
               .has_value(),
        "infinite sample time rejected");

    // Tiny negative looping time that rounds to duration in float must wrap to
    // 0.0 (first keyframe), not end keyframe (duration).
    {
        const auto tiny_neg = SampleAnimationClip(clip_a, skel, -1.0e-20F, true);
        const auto at_zero = SampleAnimationClip(clip_a, skel, 0.0F, true);
        Check(tiny_neg.has_value() && at_zero.has_value() &&
                  Near(tiny_neg->joint_transforms[0].translation.x,
                      at_zero->joint_transforms[0].translation.x),
            "tiny negative looping time wraps cleanly to 0.0 instead of duration");
    }

    // Non-finite local_bind_transform on an unanimated joint fails closed.
    {
        auto bad_skel = skel;
        bad_skel.joints[1].local_bind_transform.row_major[0] =
            std::numeric_limits<float>::quiet_NaN();
        AnimationClip single_track_clip = clip_a;
        single_track_clip.tracks.pop_back();
        const auto res = SampleAnimationClipPoseIR(single_track_clip, bad_skel, 0.5F, false);
        Check(!res && res.error().code == AnimationClipErrorCode::InvalidSkeleton,
            "non-finite unanimated joint bind transform rejected fail-closed");
    }
}
} // namespace

int main()
{
    TestSlerpShortestArcAndSmallAngle();
    TestValidationRejections();
    TestSampleBlendAndSkinningPipelineEndToEnd();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " animation clip test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_animation_clip_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
