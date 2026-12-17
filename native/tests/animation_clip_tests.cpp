#include "omega/runtime/animation_clip.h"

#include "omega/asset/cooked_asset_container.h"
#include "omega/asset/model_ir.h"
#include "omega/runtime/model_pose_evaluation.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace
{
using omega::asset::CookedAnimationClipIR;
using omega::asset::CookedAssetChunk;
using omega::asset::CookedAssetPackage;
using omega::asset::CookedContainerLimits;
using omega::asset::DeserializeCookedPackage;
using omega::asset::Float3IR;
using omega::asset::JointIR;
using omega::asset::kIdentityMatrix4x4IR;
using omega::asset::Matrix4x4IR;
using omega::asset::SerializeCookedPackage;
using omega::asset::SkeletonIR;
using omega::asset::SkinInfluenceIR;
using omega::runtime::AnimationClip;
using omega::runtime::AnimationClipErrorCode;
using omega::runtime::AnimationClipErrorCodeName;
using omega::runtime::AnimationJointTrack;
using omega::runtime::AnimationKeyframe;
using omega::runtime::BlendSkeletonPoses;
using omega::runtime::ComposeSkinningMatrices;
using omega::runtime::ConvertCookedAnimationClipToRuntime;
using omega::runtime::ConvertRuntimeAnimationClipToCooked;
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

void TestCookedAnimationClipRoundTripAndRejections()
{
    constexpr float kPi = 3.14159265358979323846F;
    const SkeletonIR skel = MakeTwoJointSkeleton();

    AnimationClip clip{
        .name = "original_name",
        .duration_seconds = 2.0F,
        .tracks = {
            AnimationJointTrack{
                .joint_index = 0U,
                .keyframes = {
                    AnimationKeyframe{
                        .time_seconds = 0.0F,
                        .transform = {.translation = {0.0F, -0.5F, 1.0F},
                            .rotation = QuatAxisZ(0.0F),
                            .scale = {1.0F, 1.0F, 1.0F}},
                    },
                    AnimationKeyframe{
                        .time_seconds = 2.0F,
                        .transform = {.translation = {3.5F, 1.25F, 1.0F},
                            .rotation = QuatAxisZ(kPi * 0.25F),
                            .scale = {1.0F, 1.2F, 0.9F}},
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
                        .time_seconds = 1.0F,
                        .transform = {.translation = {2.0F, 0.25F, 0.0F},
                            .rotation = QuatAxisZ(kPi * 0.5F)},
                    },
                    AnimationKeyframe{
                        .time_seconds = 2.0F,
                        .transform = {.translation = {2.0F, 0.0F, 0.0F},
                            .rotation = QuatAxisZ(0.0F)},
                    },
                },
            },
        },
    };

    // 3-arg runtime -> cooked conversion infers joint_count = max(joint_index) + 1 = 2.
    const auto cooked_res = ConvertRuntimeAnimationClipToCooked(clip, "cooked_bridge_clip", true);
    Check(cooked_res.has_value(), "ConvertRuntimeAnimationClipToCooked succeeds");
    if (!cooked_res)
        return;

    Check(cooked_res->clip_name == "cooked_bridge_clip" && cooked_res->looping &&
              cooked_res->joint_count == 2U && cooked_res->duration_seconds == 2.0F &&
              cooked_res->tracks.size() == 2U,
        "converted CookedAnimationClipIR preserves metadata and joint count");

    // Round-trip through OOCOOK01 binary package serialization & deserialization.
    CookedAssetPackage pkg;
    pkg.chunks.push_back(CookedAssetChunk{
        .key = "anim/cooked_bridge",
        .payload = *cooked_res,
    });
    const auto wire_bytes = SerializeCookedPackage(pkg);
    Check(wire_bytes.has_value(), "SerializeCookedPackage accepts converted CookedAnimationClipIR");
    if (!wire_bytes)
        return;

    const auto decoded_pkg = DeserializeCookedPackage(*wire_bytes);
    Check(decoded_pkg.has_value() && decoded_pkg->chunks.size() == 1U,
        "DeserializeCookedPackage restores cooked animation package");
    if (!decoded_pkg || decoded_pkg->chunks.empty())
        return;

    const auto* decoded_cooked = std::get_if<CookedAnimationClipIR>(&decoded_pkg->chunks[0].payload);
    Check(decoded_cooked != nullptr && *decoded_cooked == *cooked_res,
        "deserialized CookedAnimationClipIR equals original converted IR");
    if (decoded_cooked == nullptr)
        return;

    const auto runtime_res = ConvertCookedAnimationClipToRuntime(*decoded_cooked, skel);
    Check(runtime_res.has_value(), "ConvertCookedAnimationClipToRuntime succeeds");
    if (!runtime_res)
        return;

    Check(runtime_res->name == "cooked_bridge_clip" &&
              runtime_res->duration_seconds == clip.duration_seconds &&
              runtime_res->tracks == clip.tracks,
        "cooked-to-runtime round-trip preserves clip tracks and keyframes identically");

    const auto orig_pose = SampleAnimationClipPoseIR(clip, skel, 1.35F, true);
    const auto rt_pose = SampleAnimationClipPoseIR(*runtime_res, skel, 1.35F, true);
    Check(orig_pose.has_value() && rt_pose.has_value() && *orig_pose == *rt_pose,
        "sampled PoseIR is bit-identical before and after OOCOOK01 round-trip");

    // Sparse-track clip: inferred joint_count=1 mismatches 2-joint skeleton, while explicit
    // joint_count=2 matches and round-trips cleanly.
    {
        AnimationClip sparse_clip = clip;
        sparse_clip.tracks.pop_back(); // only joint 0 animated
        const auto sparse_inferred =
            ConvertRuntimeAnimationClipToCooked(sparse_clip, "sparse_inferred", false);
        Check(sparse_inferred.has_value() && sparse_inferred->joint_count == 1U,
            "sparse clip 3-arg conversion infers joint_count=1");
        if (sparse_inferred)
        {
            const auto mismatch = ConvertCookedAnimationClipToRuntime(*sparse_inferred, skel);
            Check(!mismatch && mismatch.error().code == AnimationClipErrorCode::PoseSizeMismatch,
                "joint_count mismatch (1 vs 2) fails closed with PoseSizeMismatch");
        }

        const auto sparse_explicit =
            ConvertRuntimeAnimationClipToCooked(sparse_clip, "sparse_explicit", false, 2U);
        Check(sparse_explicit.has_value() && sparse_explicit->joint_count == 2U,
            "sparse clip explicit joint_count=2 succeeds");
        if (sparse_explicit)
        {
            const auto sparse_rt = ConvertCookedAnimationClipToRuntime(*sparse_explicit, skel);
            Check(sparse_rt.has_value() && sparse_rt->tracks == sparse_clip.tracks,
                "sparse clip with explicit joint_count=2 converts back cleanly");
        }
    }

    // Negative cooked -> runtime rejections.
    {
        CookedAnimationClipIR bad = *decoded_cooked;
        bad.joint_count = 3U;
        const auto res = ConvertCookedAnimationClipToRuntime(bad, skel);
        Check(!res && res.error().code == AnimationClipErrorCode::PoseSizeMismatch,
            "cooked clip with joint_count > skeleton rejected with PoseSizeMismatch");
    }
    {
        SkeletonIR empty_skel;
        const auto res = ConvertCookedAnimationClipToRuntime(*decoded_cooked, empty_skel);
        Check(!res && res.error().code == AnimationClipErrorCode::InvalidSkeleton,
            "empty skeleton rejected by ConvertCookedAnimationClipToRuntime");
    }
    {
        SkeletonIR cyclic_skel = skel;
        cyclic_skel.joints[0].parent_index = 1U;
        const auto res = ConvertCookedAnimationClipToRuntime(*decoded_cooked, cyclic_skel);
        Check(!res && res.error().code == AnimationClipErrorCode::InvalidSkeleton,
            "invalid skeleton hierarchy rejected by ConvertCookedAnimationClipToRuntime");
    }
    {
        CookedAnimationClipIR bad = *decoded_cooked;
        bad.tracks[0].keyframes[0].rotation_xyzw = {0.0F, 0.0F, 0.0F, 0.0F};
        const auto res = ConvertCookedAnimationClipToRuntime(bad, skel);
        Check(!res && res.error().code == AnimationClipErrorCode::NonUnitQuaternion,
            "zero quaternion in cooked clip rejected");
    }
    {
        CookedAnimationClipIR bad = *decoded_cooked;
        bad.tracks[0].keyframes[0].rotation_xyzw = {0.0F, 0.0F, 0.0F, 1.5F};
        const auto res = ConvertCookedAnimationClipToRuntime(bad, skel);
        Check(!res && res.error().code == AnimationClipErrorCode::NonUnitQuaternion,
            "non-unit quaternion in cooked clip rejected");
    }
    {
        CookedAnimationClipIR bad = *decoded_cooked;
        bad.tracks[0].keyframes[0].translation[1] = std::numeric_limits<float>::quiet_NaN();
        const auto res = ConvertCookedAnimationClipToRuntime(bad, skel);
        Check(!res && res.error().code == AnimationClipErrorCode::NonFiniteValue,
            "NaN translation in cooked clip rejected");
    }
    {
        CookedAnimationClipIR bad = *decoded_cooked;
        bad.tracks[0].keyframes[1].time_seconds = bad.tracks[0].keyframes[0].time_seconds;
        const auto res = ConvertCookedAnimationClipToRuntime(bad, skel);
        Check(!res && res.error().code == AnimationClipErrorCode::NonMonotonicTimestamp,
            "duplicate timestamps in cooked clip rejected by runtime strict monotonicity");
    }
    {
        CookedAnimationClipIR bad = *decoded_cooked;
        bad.tracks[0].keyframes[1].time_seconds = 3.0F;
        const auto res = ConvertCookedAnimationClipToRuntime(bad, skel);
        Check(!res && res.error().code == AnimationClipErrorCode::TimestampOutOfRange,
            "timestamp beyond duration in cooked clip rejected");
    }
    {
        CookedAnimationClipIR bad = *decoded_cooked;
        bad.tracks.push_back(bad.tracks[0]);
        const auto res = ConvertCookedAnimationClipToRuntime(bad, skel);
        Check(!res && res.error().code == AnimationClipErrorCode::DuplicateJointTrack,
            "duplicate joint track in cooked clip rejected");
    }
    {
        CookedAnimationClipIR bad = *decoded_cooked;
        bad.tracks[1].joint_index = 2U;
        const auto res = ConvertCookedAnimationClipToRuntime(bad, skel);
        Check(!res && res.error().code == AnimationClipErrorCode::InvalidTrack,
            "out-of-range joint index in cooked clip rejected");
    }
    {
        CookedAnimationClipIR bad = *decoded_cooked;
        bad.tracks[0].keyframes.clear();
        const auto res = ConvertCookedAnimationClipToRuntime(bad, skel);
        Check(!res && res.error().code == AnimationClipErrorCode::EmptyKeyframes,
            "empty keyframes in cooked clip rejected");
    }
    {
        CookedAnimationClipIR bad = *decoded_cooked;
        bad.duration_seconds = -1.0F;
        const auto res = ConvertCookedAnimationClipToRuntime(bad, skel);
        Check(!res && res.error().code == AnimationClipErrorCode::InvalidDuration,
            "negative duration in cooked clip rejected");
    }
    {
        CookedAnimationClipIR bad = *decoded_cooked;
        bad.clip_name.assign(CookedContainerLimits{}.maximum_string_bytes + 1U, 'a');
        const auto res = ConvertCookedAnimationClipToRuntime(bad, skel);
        Check(!res && res.error().code == AnimationClipErrorCode::LimitExceeded,
            "oversized clip_name in cooked clip rejected");
    }

    // Negative runtime -> cooked rejections.
    {
        const auto res = ConvertRuntimeAnimationClipToCooked(clip, "too_small_joints", true, 1U);
        Check(!res && res.error().code == AnimationClipErrorCode::InvalidTrack,
            "runtime track exceeding explicit joint_count rejected");
    }
    {
        AnimationClip bad = clip;
        bad.tracks.push_back(bad.tracks[0]);
        const auto res = ConvertRuntimeAnimationClipToCooked(bad, "dup", true);
        Check(!res && res.error().code == AnimationClipErrorCode::DuplicateJointTrack,
            "duplicate joint track rejected by ConvertRuntimeAnimationClipToCooked");
    }
    {
        AnimationClip bad = clip;
        bad.tracks[0].keyframes[0].transform.rotation = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 3.0F};
        const auto res = ConvertRuntimeAnimationClipToCooked(bad, "bad_quat", true);
        Check(!res && res.error().code == AnimationClipErrorCode::NonUnitQuaternion,
            "non-unit quaternion rejected by ConvertRuntimeAnimationClipToCooked");
    }
    {
        AnimationClip bad = clip;
        bad.tracks[0].keyframes[1].time_seconds = 0.0F;
        const auto res = ConvertRuntimeAnimationClipToCooked(bad, "bad_time", true);
        Check(!res && res.error().code == AnimationClipErrorCode::NonMonotonicTimestamp,
            "non-monotonic timestamp rejected by ConvertRuntimeAnimationClipToCooked");
    }
    {
        const std::string long_name(CookedContainerLimits{}.maximum_string_bytes + 1U, 'x');
        const auto res = ConvertRuntimeAnimationClipToCooked(clip, long_name, true);
        Check(!res && res.error().code == AnimationClipErrorCode::LimitExceeded,
            "oversized clip_name rejected by ConvertRuntimeAnimationClipToCooked");
    }
}
} // namespace

int main()
{
    TestSlerpShortestArcAndSmallAngle();
    TestValidationRejections();
    TestSampleBlendAndSkinningPipelineEndToEnd();
    TestCookedAnimationClipRoundTripAndRejections();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " animation clip test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_animation_clip_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
