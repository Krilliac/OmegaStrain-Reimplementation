#include "omega/runtime/animated_actor_mesh.h"

#include "omega/asset/cooked_asset_container.h"
#include "omega/asset/model_ir_validate.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace
{
using omega::asset::CookedAnimationClipIR;
using omega::asset::CookedAssetChunk;
using omega::asset::CookedAssetPackage;
using omega::asset::DeserializeCookedPackage;
using omega::asset::Float3IR;
using omega::asset::SerializeCookedPackage;
using omega::asset::ValidateModelIR;
using omega::runtime::AnimatedActorErrorCode;
using omega::runtime::AnimatedActorErrorCodeName;
using omega::runtime::AnimationClip;
using omega::runtime::AnimationClipErrorCode;
using omega::runtime::BuildDiagnosticAimClip;
using omega::runtime::BuildDiagnosticCrouchClip;
using omega::runtime::BuildDiagnosticHumanoidActor;
using omega::runtime::BuildDiagnosticIdleClip;
using omega::runtime::BuildDiagnosticWalkClip;
using omega::runtime::ConvertCookedAnimationClipToRuntime;
using omega::runtime::ConvertRuntimeAnimationClipToCooked;
using omega::runtime::DiagnosticActorAsset;
using omega::runtime::EvaluateAnimatedActorMesh;
using omega::runtime::EvaluateAnimatedActorPose;
using omega::runtime::EvaluateBlendedAnimatedActorMesh;
using omega::runtime::EvaluateTacticalActorMesh;
using omega::runtime::kDiagnosticHumanoidJointCount;
using omega::runtime::SampleAnimationClip;
using omega::runtime::SkeletonTrsPose;
using omega::runtime::SkinnedMeshFrame;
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

[[nodiscard]] float MaxVertexDelta(const SkinnedMeshFrame& a, const SkinnedMeshFrame& b) noexcept
{
    if (a.positions.size() != b.positions.size())
        return -1.0F;
    float max_d = 0.0F;
    for (std::size_t i = 0U; i < a.positions.size(); ++i)
    {
        const float dx = a.positions[i].x - b.positions[i].x;
        const float dy = a.positions[i].y - b.positions[i].y;
        const float dz = a.positions[i].z - b.positions[i].z;
        const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d > max_d)
            max_d = d;
    }
    return max_d;
}

void TestBuildActorAndClips()
{
    const auto actor_res = BuildDiagnosticHumanoidActor();
    Check(actor_res.has_value(), "BuildDiagnosticHumanoidActor succeeds");
    if (!actor_res)
        return;
    const DiagnosticActorAsset& actor = *actor_res;

    Check(ValidateModelIR(actor.model).has_value(),
        "diagnostic humanoid passes canonical ValidateModelIR");
    Check(actor.model.skeleton.has_value() &&
              actor.model.skeleton->joints.size() == kDiagnosticHumanoidJointCount,
        "diagnostic humanoid has exactly 11 joints");
    Check(actor.model.mesh.positions.size() == kDiagnosticHumanoidJointCount * 24U &&
              actor.model.mesh.triangle_indices.size() == kDiagnosticHumanoidJointCount * 36U &&
              actor.uvs.size() == actor.model.mesh.positions.size() &&
              actor.inverse_bind_transforms.size() == kDiagnosticHumanoidJointCount,
        "humanoid mesh, UVs, indices, and inverse bind arrays match exact 11-limb counts");

    const auto idle_res = BuildDiagnosticIdleClip(*actor.model.skeleton);
    const auto walk_res = BuildDiagnosticWalkClip(*actor.model.skeleton);
    Check(idle_res.has_value() && walk_res.has_value(),
        "BuildDiagnosticIdleClip and BuildDiagnosticWalkClip succeed");
    if (!idle_res || !walk_res)
        return;

    Check(ValidateAnimationClip(*idle_res, *actor.model.skeleton).has_value() &&
              ValidateAnimationClip(*walk_res, *actor.model.skeleton).has_value(),
        "both clips pass ValidateAnimationClip");

    // Idle at t=0 matches bind pose closely; walk at t=0.25 moves limbs visibly (> 0.10 units).
    const auto idle_t0 = EvaluateAnimatedActorMesh(actor, *idle_res, 0.0F, true);
    const auto idle_t1 = EvaluateAnimatedActorMesh(actor, *idle_res, 1.0F, true);
    const auto walk_t025 = EvaluateAnimatedActorMesh(actor, *walk_res, 0.25F, true);
    const auto walk_t075 = EvaluateAnimatedActorMesh(actor, *walk_res, 0.75F, true);
    Check(idle_t0.has_value() && idle_t1.has_value() && walk_t025.has_value() &&
              walk_t075.has_value(),
        "single-clip actor evaluation succeeds across idle and walk phases");
    if (!idle_t0 || !idle_t1 || !walk_t025 || !walk_t075)
        return;

    Check(idle_t0->positions.size() == actor.model.mesh.positions.size() &&
              idle_t0->uvs == actor.uvs && idle_t0->indices == actor.model.mesh.triangle_indices,
        "skinned frame preserves vertex/UV/index topology");

    // Idle t=0 is bind pose -> positions match bind_positions within 1e-4.
    float bind_err = 0.0F;
    for (std::size_t i = 0U; i < idle_t0->positions.size(); ++i)
    {
        const Float3IR& p = idle_t0->positions[i];
        const Float3IR& b = actor.model.mesh.positions[i];
        bind_err = std::fmax(
            bind_err, std::fmax(std::fabs(p.x - b.x),
                          std::fmax(std::fabs(p.y - b.y), std::fabs(p.z - b.z))));
    }
    Check(bind_err < 1e-4F, "idle at t=0 reproduces bind pose accurately");

    // Idle breathing/head turn moves vertices modestly; walk stride moves limbs substantially.
    const float idle_delta = MaxVertexDelta(*idle_t0, *idle_t1);
    const float walk_delta = MaxVertexDelta(*idle_t0, *walk_t025);
    const float walk_opp_delta = MaxVertexDelta(*walk_t025, *walk_t075);
    Check(idle_delta > 0.01F && idle_delta < 0.15F,
        "idle breathing/head motion produces measurable subtle vertex displacement");
    Check(walk_delta > 0.15F && walk_opp_delta > 0.25F,
        "walk cycle produces strong opposite-phase limb displacement");

    // Bounds match all skinned positions.
    bool bounds_valid = true;
    for (const Float3IR& p : walk_t025->positions)
    {
        if (p.x < walk_t025->bounds_min.x - 1e-5F || p.x > walk_t025->bounds_max.x + 1e-5F ||
            p.y < walk_t025->bounds_min.y - 1e-5F || p.y > walk_t025->bounds_max.y + 1e-5F ||
            p.z < walk_t025->bounds_min.z - 1e-5F || p.z > walk_t025->bounds_max.z + 1e-5F)
        {
            bounds_valid = false;
            break;
        }
    }
    Check(bounds_valid, "SkinnedMeshFrame bounds enclose every skinned vertex");

    // Blended evaluation: alpha=0 matches clip_a, alpha=1 matches clip_b, alpha=0.5 sits strictly between.
    const auto blend_0 =
        EvaluateBlendedAnimatedActorMesh(actor, *idle_res, 0.0F, *walk_res, 0.25F, 0.0F);
    const auto blend_half =
        EvaluateBlendedAnimatedActorMesh(actor, *idle_res, 0.0F, *walk_res, 0.25F, 0.5F);
    const auto blend_1 =
        EvaluateBlendedAnimatedActorMesh(actor, *idle_res, 0.0F, *walk_res, 0.25F, 1.0F);
    Check(blend_0.has_value() && blend_half.has_value() && blend_1.has_value(),
        "blended actor evaluation succeeds across alpha=0, 0.5, 1");
    if (blend_0 && blend_half && blend_1)
    {
        Check(MaxVertexDelta(*blend_0, *idle_t0) < 1e-4F, "blend alpha=0 matches clip_a");
        Check(MaxVertexDelta(*blend_1, *walk_t025) < 1e-4F, "blend alpha=1 matches clip_b");
        const float d_from_a = MaxVertexDelta(*blend_half, *idle_t0);
        const float d_from_b = MaxVertexDelta(*blend_half, *walk_t025);
        Check(d_from_a > 0.05F && d_from_b > 0.05F && d_from_a < walk_delta &&
                  d_from_b < walk_delta,
            "blend alpha=0.5 produces an intermediate skinned pose between idle and walk");
    }

    // Fail-closed rejections: NaN time, out-of-range alpha, corrupt actor asset, wrong skeleton.
    {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const auto bad_time = EvaluateAnimatedActorMesh(actor, *walk_res, nan, true);
        Check(!bad_time && bad_time.error().code == AnimatedActorErrorCode::AnimationFailed,
            "NaN time fails closed with AnimationFailed");

        const auto bad_alpha =
            EvaluateBlendedAnimatedActorMesh(actor, *idle_res, 0.0F, *walk_res, 0.25F, 1.5F);
        Check(!bad_alpha && bad_alpha.error().code == AnimatedActorErrorCode::AnimationFailed,
            "out-of-range blend alpha fails closed");

        DiagnosticActorAsset corrupt = actor;
        corrupt.uvs.pop_back();
        const auto bad_actor = EvaluateAnimatedActorMesh(corrupt, *idle_res, 0.0F, true);
        Check(!bad_actor && bad_actor.error().code == AnimatedActorErrorCode::InvalidActor,
            "mismatched actor UV count fails closed with InvalidActor");

        omega::asset::SkeletonIR empty_skel;
        Check(!BuildDiagnosticIdleClip(empty_skel).has_value() &&
                  !BuildDiagnosticWalkClip(empty_skel).has_value(),
            "clip builders reject non-humanoid skeleton");

        Check(AnimatedActorErrorCodeName(AnimatedActorErrorCode::SkinningFailed) ==
                  "skinning-failed",
            "error code diagnostic names are stable");
    }
}

void TestCrouchAimAndCookedPackageRoundTrip()
{
    const auto actor_res = BuildDiagnosticHumanoidActor();
    Check(actor_res.has_value(), "BuildDiagnosticHumanoidActor succeeds for crouch/aim tests");
    if (!actor_res)
        return;
    const DiagnosticActorAsset& actor = *actor_res;
    const auto& skeleton = *actor.model.skeleton;

    const auto idle_res = BuildDiagnosticIdleClip(skeleton);
    const auto walk_res = BuildDiagnosticWalkClip(skeleton);
    const auto crouch_res = BuildDiagnosticCrouchClip(skeleton);
    const auto aim_res = BuildDiagnosticAimClip(skeleton);
    Check(idle_res.has_value() && walk_res.has_value() && crouch_res.has_value() &&
              aim_res.has_value(),
        "BuildDiagnosticIdle/Walk/Crouch/AimClip all succeed");
    if (!idle_res || !walk_res || !crouch_res || !aim_res)
        return;

    Check(ValidateAnimationClip(*crouch_res, skeleton).has_value() &&
              ValidateAnimationClip(*aim_res, skeleton).has_value(),
        "crouch and aim clips pass ValidateAnimationClip");
    Check(crouch_res->tracks.size() == kDiagnosticHumanoidJointCount &&
              aim_res->tracks.size() == kDiagnosticHumanoidJointCount,
        "crouch and aim clips animate all 11 diagnostic humanoid joints");

    const auto idle_t0 = EvaluateAnimatedActorMesh(actor, *idle_res, 0.0F, true);
    const auto crouch_t0 = EvaluateAnimatedActorMesh(actor, *crouch_res, 0.0F, true);
    const auto crouch_t1 = EvaluateAnimatedActorMesh(actor, *crouch_res, 1.0F, true);
    const auto aim_t0 = EvaluateAnimatedActorMesh(actor, *aim_res, 0.0F, true);
    const auto aim_t1 = EvaluateAnimatedActorMesh(actor, *aim_res, 1.0F, true);
    Check(idle_t0.has_value() && crouch_t0.has_value() && crouch_t1.has_value() &&
              aim_t0.has_value() && aim_t1.has_value(),
        "evaluating idle, crouch, and aim frames succeeds");
    if (!idle_t0 || !crouch_t0 || !crouch_t1 || !aim_t0 || !aim_t1)
        return;

    // Crouch vertical-height bounds: standing head top (~1.78) drops meaningfully (> 0.20 units)
    // while feet remain anchored near ground (z ~ 0).
    Check(crouch_t0->bounds_max.z < idle_t0->bounds_max.z - 0.20F &&
              crouch_t1->bounds_max.z < idle_t0->bounds_max.z - 0.20F,
        "crouch clip lowers actor bounds_max.z by more than 0.20 units relative to idle");
    Check(crouch_t0->bounds_min.z > -0.20F && crouch_t0->bounds_min.z < 0.20F,
        "crouch clip keeps lower bounds anchored near ground plane");
    const float crouch_breath = MaxVertexDelta(*crouch_t0, *crouch_t1);
    Check(crouch_breath > 0.005F && crouch_breath < 0.15F,
        "crouch clip exhibits subtle breathing motion");

    // Half-blend between idle and crouch sits strictly between crouch and standing height.
    const auto crouch_blend =
        EvaluateBlendedAnimatedActorMesh(actor, *idle_res, 0.0F, *crouch_res, 0.0F, 0.5F);
    Check(crouch_blend.has_value() &&
              crouch_blend->bounds_max.z > crouch_t0->bounds_max.z + 0.05F &&
              crouch_blend->bounds_max.z < idle_t0->bounds_max.z - 0.05F,
        "50% idle-to-crouch blend produces an intermediate vertical silhouette");

    // Aim stance: ForearmR (limb box index 6, vertices [144..168)) lifts up toward shoulder height
    // (+Z) and extends clearly forward along the -Y front axis.
    constexpr std::size_t kForearmRStart = 6U * 24U;
    constexpr std::size_t kForearmRCount = 24U;
    float idle_forearm_r_y = 0.0F;
    float idle_forearm_r_z = 0.0F;
    float aim_forearm_r_y = 0.0F;
    float aim_forearm_r_z = 0.0F;
    for (std::size_t i = kForearmRStart; i < kForearmRStart + kForearmRCount; ++i)
    {
        idle_forearm_r_y += idle_t0->positions[i].y;
        idle_forearm_r_z += idle_t0->positions[i].z;
        aim_forearm_r_y += aim_t0->positions[i].y;
        aim_forearm_r_z += aim_t0->positions[i].z;
    }
    idle_forearm_r_y /= static_cast<float>(kForearmRCount);
    idle_forearm_r_z /= static_cast<float>(kForearmRCount);
    aim_forearm_r_y /= static_cast<float>(kForearmRCount);
    aim_forearm_r_z /= static_cast<float>(kForearmRCount);
    Check(aim_forearm_r_z > idle_forearm_r_z + 0.25F,
        "aim clip raises right forearm cleanly toward shoulder height (+Z)");
    Check(aim_forearm_r_y < idle_forearm_r_y - 0.30F,
        "aim clip extends right forearm forward along the -Y aim axis");
    Check(aim_t0->bounds_min.y < idle_t0->bounds_min.y - 0.30F,
        "aim clip extends forward actor AABB along -Y");
    const float aim_sway = MaxVertexDelta(*aim_t0, *aim_t1);
    Check(aim_sway > 0.003F && aim_sway < 0.10F,
        "aim clip exhibits subtle breathing sway");

    // Negative skeleton rejection for crouch and aim builders.
    {
        omega::asset::SkeletonIR empty_skel;
        const auto bad_crouch = BuildDiagnosticCrouchClip(empty_skel);
        const auto bad_aim = BuildDiagnosticAimClip(empty_skel);
        Check(!bad_crouch && bad_crouch.error().code == AnimationClipErrorCode::InvalidSkeleton &&
                  !bad_aim && bad_aim.error().code == AnimationClipErrorCode::InvalidSkeleton,
            "crouch and aim builders reject non-humanoid skeleton");
    }

    // End-to-end round-trip: Runtime Clip -> ConvertRuntimeAnimationClipToCooked ->
    // SerializeCookedPackage -> DeserializeCookedPackage -> ConvertCookedAnimationClipToRuntime ->
    // EvaluateAnimatedActorMesh, asserting bit-identical SkinnedMeshFrame for all 4 clips.
    const std::array<std::pair<std::string_view, const AnimationClip*>, 4U> clip_table{{
        {"anim/diagnostic_idle", &*idle_res},
        {"anim/diagnostic_walk", &*walk_res},
        {"anim/diagnostic_crouch", &*crouch_res},
        {"anim/diagnostic_aim", &*aim_res},
    }};

    CookedAssetPackage pkg;
    for (const auto& [asset_key, clip_ptr] : clip_table)
    {
        const auto cooked = ConvertRuntimeAnimationClipToCooked(*clip_ptr, clip_ptr->name, true);
        Check(cooked.has_value() && cooked->joint_count == kDiagnosticHumanoidJointCount,
            "diagnostic clip converts to CookedAnimationClipIR with 11 joints");
        if (!cooked)
            return;
        pkg.chunks.push_back(CookedAssetChunk{
            .key = std::string(asset_key),
            .payload = *cooked,
        });
    }

    const auto serialized = SerializeCookedPackage(pkg);
    Check(serialized.has_value(), "SerializeCookedPackage succeeds for all 4 diagnostic clips");
    if (!serialized)
        return;

    const auto deserialized = DeserializeCookedPackage(*serialized);
    Check(deserialized.has_value() && deserialized->chunks.size() == clip_table.size(),
        "DeserializeCookedPackage restores all 4 diagnostic clips");
    if (!deserialized)
        return;

    for (const auto& [asset_key, orig_clip] : clip_table)
    {
        const CookedAnimationClipIR* decoded_cooked = nullptr;
        for (const CookedAssetChunk& chunk : deserialized->chunks)
        {
            if (chunk.key == asset_key)
            {
                decoded_cooked = std::get_if<CookedAnimationClipIR>(&chunk.payload);
                break;
            }
        }
        Check(decoded_cooked != nullptr, "found deserialized cooked animation chunk by key");
        if (decoded_cooked == nullptr)
            continue;

        const auto rt_clip = ConvertCookedAnimationClipToRuntime(*decoded_cooked, skeleton);
        Check(rt_clip.has_value(), "ConvertCookedAnimationClipToRuntime succeeds for actor clip");
        if (!rt_clip)
            continue;

        for (const float sample_t : {0.0F, 0.25F, 0.75F, 1.35F})
        {
            const auto orig_frame = EvaluateAnimatedActorMesh(actor, *orig_clip, sample_t, true);
            const auto rt_frame = EvaluateAnimatedActorMesh(actor, *rt_clip, sample_t, true);
            Check(orig_frame.has_value() && rt_frame.has_value() && *orig_frame == *rt_frame,
                "round-tripped cooked clip produces bit-identical SkinnedMeshFrame");
        }
    }

    // Joint-count mismatch between cooked clip and diagnostic humanoid skeleton fails closed.
    if (const auto* any_cooked =
            std::get_if<CookedAnimationClipIR>(&deserialized->chunks[0].payload);
        any_cooked != nullptr)
    {
        CookedAnimationClipIR mismatched = *any_cooked;
        mismatched.tracks.pop_back();
        mismatched.joint_count = kDiagnosticHumanoidJointCount - 1U;
        const auto res = ConvertCookedAnimationClipToRuntime(mismatched, skeleton);
        Check(!res && res.error().code == AnimationClipErrorCode::PoseSizeMismatch,
            "cooked clip with 10 joints fails closed against 11-joint diagnostic skeleton");
    }
}

void TestEvaluatePoseAndTacticalActorMesh()
{
    const auto actor_res = BuildDiagnosticHumanoidActor();
    Check(actor_res.has_value(), "BuildDiagnosticHumanoidActor succeeds for tactical pose tests");
    if (!actor_res)
        return;
    const DiagnosticActorAsset& actor = *actor_res;
    const auto& skeleton = *actor.model.skeleton;

    const auto idle_res = BuildDiagnosticIdleClip(skeleton);
    const auto walk_res = BuildDiagnosticWalkClip(skeleton);
    const auto crouch_res = BuildDiagnosticCrouchClip(skeleton);
    const auto aim_res = BuildDiagnosticAimClip(skeleton);
    Check(idle_res.has_value() && walk_res.has_value() && crouch_res.has_value() &&
              aim_res.has_value(),
        "tactical pose tests build idle, walk, crouch, and aim clips");
    if (!idle_res || !walk_res || !crouch_res || !aim_res)
        return;

    // EvaluateAnimatedActorPose reproduces single-clip evaluation and computes valid bounds.
    constexpr float kSampleTime = 0.25F;
    const auto sampled_walk = SampleAnimationClip(*walk_res, skeleton, kSampleTime, true);
    const auto direct_walk = EvaluateAnimatedActorMesh(actor, *walk_res, kSampleTime, true);
    Check(sampled_walk.has_value() && direct_walk.has_value(),
        "sampling and direct evaluation of walk clip succeed");
    if (sampled_walk && direct_walk)
    {
        const auto pose_frame = EvaluateAnimatedActorPose(actor, *sampled_walk);
        Check(pose_frame.has_value() && MaxVertexDelta(*pose_frame, *direct_walk) < 1e-4F,
            "EvaluateAnimatedActorPose matches EvaluateAnimatedActorMesh for sampled TRS pose");

        // Fail-closed rejections for EvaluateAnimatedActorPose.
        SkeletonTrsPose wrong_size = *sampled_walk;
        wrong_size.joint_transforms.pop_back();
        const auto bad_size = EvaluateAnimatedActorPose(actor, wrong_size);
        Check(!bad_size && bad_size.error().code == AnimatedActorErrorCode::PoseEvaluationFailed,
            "EvaluateAnimatedActorPose rejects joint-count mismatch fail-closed");

        SkeletonTrsPose non_finite = *sampled_walk;
        non_finite.joint_transforms[0U].translation.z = std::numeric_limits<float>::quiet_NaN();
        const auto bad_finite = EvaluateAnimatedActorPose(actor, non_finite);
        Check(!bad_finite &&
                  bad_finite.error().code == AnimatedActorErrorCode::PoseEvaluationFailed,
            "EvaluateAnimatedActorPose rejects non-finite joint translation fail-closed");

        SkeletonTrsPose non_unit = *sampled_walk;
        non_unit.joint_transforms[0U].rotation = {0.0F, 0.0F, 0.0F, 0.0F};
        const auto bad_quat = EvaluateAnimatedActorPose(actor, non_unit);
        Check(!bad_quat && bad_quat.error().code == AnimatedActorErrorCode::PoseEvaluationFailed,
            "EvaluateAnimatedActorPose rejects zero/non-unit quaternion fail-closed");

        DiagnosticActorAsset corrupt = actor;
        corrupt.inverse_bind_transforms.pop_back();
        const auto bad_actor = EvaluateAnimatedActorPose(corrupt, *sampled_walk);
        Check(!bad_actor && bad_actor.error().code == AnimatedActorErrorCode::InvalidActor,
            "EvaluateAnimatedActorPose rejects corrupt actor asset fail-closed");
    }

    // EvaluateTacticalActorMesh produces distinct vertex positions for pure idle, walk, crouch,
    // aim, and crouch+aim stances, and matches individual clips at pure endpoints.
    const auto pure_idle = EvaluateTacticalActorMesh(
        actor, *idle_res, *walk_res, *crouch_res, *aim_res, kSampleTime, 0.0F, 0.0F, 0.0F);
    const auto pure_walk = EvaluateTacticalActorMesh(
        actor, *idle_res, *walk_res, *crouch_res, *aim_res, kSampleTime, 1.0F, 0.0F, 0.0F);
    const auto pure_crouch = EvaluateTacticalActorMesh(
        actor, *idle_res, *walk_res, *crouch_res, *aim_res, kSampleTime, 0.0F, 1.0F, 0.0F);
    const auto pure_aim = EvaluateTacticalActorMesh(
        actor, *idle_res, *walk_res, *crouch_res, *aim_res, kSampleTime, 0.0F, 0.0F, 1.0F);
    const auto crouch_aim = EvaluateTacticalActorMesh(
        actor, *idle_res, *walk_res, *crouch_res, *aim_res, kSampleTime, 0.0F, 1.0F, 0.5F);
    Check(pure_idle.has_value() && pure_walk.has_value() && pure_crouch.has_value() &&
              pure_aim.has_value() && crouch_aim.has_value(),
        "EvaluateTacticalActorMesh succeeds across idle, walk, crouch, aim, and crouch+aim");

    if (pure_idle && pure_walk && pure_crouch && pure_aim && crouch_aim)
    {
        const auto ref_idle = EvaluateAnimatedActorMesh(actor, *idle_res, kSampleTime, true);
        const auto ref_crouch = EvaluateAnimatedActorMesh(actor, *crouch_res, kSampleTime, true);
        const auto ref_aim = EvaluateAnimatedActorMesh(actor, *aim_res, kSampleTime, true);
        Check(ref_idle && MaxVertexDelta(*pure_idle, *ref_idle) < 1e-4F,
            "tactical (0,0,0) matches pure idle clip");
        Check(direct_walk && MaxVertexDelta(*pure_walk, *direct_walk) < 1e-4F,
            "tactical (1,0,0) matches pure walk clip");
        Check(ref_crouch && MaxVertexDelta(*pure_crouch, *ref_crouch) < 1e-4F,
            "tactical (0,1,0) matches pure crouch clip");
        Check(ref_aim && MaxVertexDelta(*pure_aim, *ref_aim) < 1e-4F,
            "tactical (0,0,1) matches pure aim clip");

        // All 10 pairs among the 5 tactical poses must be clearly distinct.
        const std::array<const SkinnedMeshFrame*, 5U> stances{
            &*pure_idle, &*pure_walk, &*pure_crouch, &*pure_aim, &*crouch_aim};
        bool all_distinct = true;
        for (std::size_t i = 0U; i < stances.size(); ++i)
        {
            for (std::size_t j = i + 1U; j < stances.size(); ++j)
            {
                if (!(MaxVertexDelta(*stances[i], *stances[j]) > 0.05F))
                    all_distinct = false;
            }
        }
        Check(all_distinct,
            "pure idle, walk, crouch, aim, and crouch+aim all produce distinct vertex positions");
        Check(crouch_aim->bounds_max.z > pure_crouch->bounds_max.z + 0.05F &&
                  crouch_aim->bounds_max.z < pure_aim->bounds_max.z - 0.05F,
            "crouch+aim vertical silhouette sits strictly between pure crouch and pure aim");
    }

    // Fail-closed rejections: NaN/inf anim_time and NaN/out-of-range blend weights.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const auto expect_anim_fail = [&](const float t, const float wb, const float cb, const float ab,
                                      const std::string_view label) {
        const auto res = EvaluateTacticalActorMesh(
            actor, *idle_res, *walk_res, *crouch_res, *aim_res, t, wb, cb, ab);
        Check(!res && res.error().code == AnimatedActorErrorCode::AnimationFailed, label);
    };
    expect_anim_fail(nan, 0.0F, 0.0F, 0.0F, "EvaluateTacticalActorMesh rejects NaN anim_time");
    expect_anim_fail(inf, 0.0F, 0.0F, 0.0F, "EvaluateTacticalActorMesh rejects +inf anim_time");
    expect_anim_fail(0.0F, nan, 0.0F, 0.0F, "EvaluateTacticalActorMesh rejects NaN walk_blend");
    expect_anim_fail(0.0F, 0.0F, nan, 0.0F, "EvaluateTacticalActorMesh rejects NaN crouch_blend");
    expect_anim_fail(0.0F, 0.0F, 0.0F, nan, "EvaluateTacticalActorMesh rejects NaN aim_blend");
    expect_anim_fail(
        0.0F, -0.01F, 0.0F, 0.0F, "EvaluateTacticalActorMesh rejects negative walk_blend");
    expect_anim_fail(
        0.0F, 0.0F, -0.01F, 0.0F, "EvaluateTacticalActorMesh rejects negative crouch_blend");
    expect_anim_fail(
        0.0F, 0.0F, 0.0F, -0.01F, "EvaluateTacticalActorMesh rejects negative aim_blend");
    expect_anim_fail(
        0.0F, 1.01F, 0.0F, 0.0F, "EvaluateTacticalActorMesh rejects >1 walk_blend");
    expect_anim_fail(
        0.0F, 0.0F, 1.01F, 0.0F, "EvaluateTacticalActorMesh rejects >1 crouch_blend");
    expect_anim_fail(
        0.0F, 0.0F, 0.0F, 1.01F, "EvaluateTacticalActorMesh rejects >1 aim_blend");

    DiagnosticActorAsset corrupt = actor;
    corrupt.uvs.pop_back();
    const auto bad_actor = EvaluateTacticalActorMesh(
        corrupt, *idle_res, *walk_res, *crouch_res, *aim_res, 0.0F, 0.0F, 0.0F, 0.0F);
    Check(!bad_actor && bad_actor.error().code == AnimatedActorErrorCode::InvalidActor,
        "EvaluateTacticalActorMesh rejects corrupt actor asset fail-closed");
}
} // namespace

int main()
{
    TestBuildActorAndClips();
    TestCrouchAimAndCookedPackageRoundTrip();
    TestEvaluatePoseAndTacticalActorMesh();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " animated actor mesh test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_animated_actor_mesh_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
