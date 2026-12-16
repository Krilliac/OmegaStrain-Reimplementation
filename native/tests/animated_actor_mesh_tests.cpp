#include "omega/runtime/animated_actor_mesh.h"

#include "omega/asset/model_ir_validate.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string_view>

namespace
{
using omega::asset::Float3IR;
using omega::asset::ValidateModelIR;
using omega::runtime::AnimatedActorErrorCode;
using omega::runtime::AnimatedActorErrorCodeName;
using omega::runtime::BuildDiagnosticHumanoidActor;
using omega::runtime::BuildDiagnosticIdleClip;
using omega::runtime::BuildDiagnosticWalkClip;
using omega::runtime::DiagnosticActorAsset;
using omega::runtime::EvaluateAnimatedActorMesh;
using omega::runtime::EvaluateBlendedAnimatedActorMesh;
using omega::runtime::kDiagnosticHumanoidJointCount;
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

[[nodiscard]] bool Near(const float a, const float b, const float eps = 1e-4F) noexcept
{
    return std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= eps;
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
} // namespace

int main()
{
    TestBuildActorAndClips();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " animated actor mesh test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_animated_actor_mesh_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
