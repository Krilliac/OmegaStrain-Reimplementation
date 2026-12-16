#include "omega/runtime/free_fly_camera.h"

#include "omega/runtime/scene_transform.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <iostream>
#include <string_view>

namespace
{
int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

// Apply a row-major, column-vector matrix to a homogeneous point.
[[nodiscard]] std::array<float, 4> Apply(
    const omega::asset::Matrix4x4IR& matrix, const float x, const float y,
    const float z)
{
    const std::array<float, 4> point{x, y, z, 1.0F};
    std::array<float, 4> result{};
    for (std::size_t row = 0U; row < 4U; ++row)
    {
        float value = 0.0F;
        for (std::size_t col = 0U; col < 4U; ++col)
            value += matrix.row_major[row * 4U + col] * point[col];
        result[row] = value;
    }
    return result;
}

[[nodiscard]] bool Near(const float a, const float b, const float tolerance = 1e-4F)
{
    return std::fabs(a - b) <= tolerance;
}

void TestForwardProjectsToClipCentre()
{
    // Camera at origin looking down +Z; a point straight ahead must land on the
    // clip centre (x=y=0), with a normalised depth strictly inside (0,1).
    const omega::runtime::FreeFlyPose pose{};
    const auto view_opt = omega::runtime::FreeFlyViewMatrix(pose);
    Check(view_opt.has_value(), "view matrix builds for a finite pose");
    if (!view_opt)
        return;
    const auto view = *view_opt;
    const auto proj_opt = omega::runtime::PerspectiveProjection(
        1.0472F /* 60deg */, 16.0F / 9.0F, 1.0F, 1000.0F);
    Check(proj_opt.has_value(), "projection builds for sane parameters");
    if (!proj_opt)
        return;
    const auto proj = *proj_opt;
    const omega::asset::SceneCameraIR camera{.world_to_view = view, .view_to_clip = proj};
    const auto object_to_clip =
        omega::runtime::ComposeObjectToClip(camera, omega::asset::kIdentityMatrix4x4IR);
    Check(object_to_clip.has_value(), "object_to_clip composes");
    if (!object_to_clip)
        return;

    const auto clip = Apply(*object_to_clip, 0.0F, 0.0F, 50.0F);
    Check(clip[3] > 0.0F, "point ahead is in front of the camera (w>0)");
    const float ndc_x = clip[0] / clip[3];
    const float ndc_y = clip[1] / clip[3];
    const float ndc_z = clip[2] / clip[3];
    Check(Near(ndc_x, 0.0F) && Near(ndc_y, 0.0F),
        "a point straight ahead projects to the clip centre");
    Check(ndc_z > 0.0F && ndc_z < 1.0F,
        "a point between near and far has depth strictly inside (0,1)");
}

void TestDepthRangeEndpoints()
{
    const auto proj_opt = omega::runtime::PerspectiveProjection(1.0472F, 1.0F, 2.0F, 100.0F);
    Check(proj_opt.has_value(), "depth-range projection builds");
    if (!proj_opt)
        return;
    const auto proj = *proj_opt;
    const auto at_near = Apply(proj, 0.0F, 0.0F, 2.0F);
    const auto at_far = Apply(proj, 0.0F, 0.0F, 100.0F);
    Check(Near(at_near[2] / at_near[3], 0.0F), "near plane maps to depth 0");
    Check(Near(at_far[2] / at_far[3], 1.0F), "far plane maps to depth 1");
}

void TestOffAxisSign()
{
    // Looking down +Z, a point to the world +X should land on the +X side of the
    // clip (right), and +Y (world up) on the +Y side (up).
    const omega::runtime::FreeFlyPose pose{};
    const auto view_opt = omega::runtime::FreeFlyViewMatrix(pose);
    Check(view_opt.has_value(), "view matrix builds for a finite pose");
    if (!view_opt)
        return;
    const auto view = *view_opt;
    const auto proj_opt = omega::runtime::PerspectiveProjection(1.0472F, 1.0F, 1.0F, 1000.0F);
    Check(proj_opt.has_value(), "off-axis projection builds");
    if (!proj_opt)
        return;
    const auto proj = *proj_opt;
    const omega::asset::SceneCameraIR camera{.world_to_view = view, .view_to_clip = proj};
    const auto m =
        omega::runtime::ComposeObjectToClip(camera, omega::asset::kIdentityMatrix4x4IR);
    Check(m.has_value(), "off-axis compose");
    if (!m)
        return;
    const auto right_point = Apply(*m, 10.0F, 0.0F, 50.0F);
    const auto up_point = Apply(*m, 0.0F, 10.0F, 50.0F);
    Check(right_point[0] > 0.0F, "world +X projects to clip +X (right)");
    Check(up_point[1] > 0.0F, "world +Y projects to clip +Y (up)");
}

void TestAdvanceMovesAlongForward()
{
    omega::runtime::FreeFlyPose pose{};
    const auto moved =
        omega::runtime::AdvanceFreeFly(pose, {.forward = 1.0F}, 5.0F);
    // Forward at yaw=0 is +Z.
    Check(Near(moved.position.z, 5.0F) && Near(moved.position.x, 0.0F),
        "forward input moves along +Z at yaw 0");

    const auto strafed =
        omega::runtime::AdvanceFreeFly(pose, {.strafe = 1.0F}, 5.0F);
    Check(Near(strafed.position.x, 5.0F), "strafe-right moves along +X at yaw 0");

    const auto lifted =
        omega::runtime::AdvanceFreeFly(pose, {.vertical = 1.0F}, 3.0F);
    Check(Near(lifted.position.y, 3.0F), "vertical input moves along world up");
}

void TestPitchClamp()
{
    omega::runtime::FreeFlyPose pose{};
    const auto pitched =
        omega::runtime::AdvanceFreeFly(pose, {.pitch_delta = 10.0F}, 0.0F);
    Check(pitched.pitch < 1.5708F && pitched.pitch > 1.5F,
        "pitch clamps below +90 degrees");
}

void TestParse()
{
    const auto ok = omega::runtime::ParseFreeFlyPose("1.5,-2,3,0.5,-0.25");
    Check(ok.has_value(), "valid pose string parses");
    if (ok)
    {
        Check(Near(ok->position.x, 1.5F) && Near(ok->position.y, -2.0F) &&
                  Near(ok->position.z, 3.0F) && Near(ok->yaw, 0.5F) &&
                  Near(ok->pitch, -0.25F),
            "parsed pose fields match");
    }
    Check(!omega::runtime::ParseFreeFlyPose("1,2,3,4").has_value(),
        "too few fields rejected");
    Check(!omega::runtime::ParseFreeFlyPose("1,2,3,4,5,6").has_value(),
        "too many fields rejected");
    Check(!omega::runtime::ParseFreeFlyPose("1,2,x,4,5").has_value(),
        "non-numeric field rejected");
    Check(!omega::runtime::ParseFreeFlyPose("1,2,,4,5").has_value(),
        "empty field rejected");
}

void TestParseScript()
{
    const auto empty = omega::runtime::ParseFreeFlyScript("", 0.03F);
    Check(empty.forward == 0.0F && empty.strafe == 0.0F &&
              empty.vertical == 0.0F && empty.yaw_delta == 0.0F &&
              empty.pitch_delta == 0.0F,
        "empty script yields zero input");

    const auto fwd = omega::runtime::ParseFreeFlyScript("forward", 0.03F);
    Check(Near(fwd.forward, 1.0F), "forward token sets forward +1");

    const auto turn = omega::runtime::ParseFreeFlyScript("forward right", 0.05F);
    Check(Near(turn.forward, 1.0F) && Near(turn.yaw_delta, 0.05F),
        "forward+right drives and turns (yaw by look_step)");

    const auto combo = omega::runtime::ParseFreeFlyScript(
        "back,straferight,up,pitchup", 0.02F);
    Check(Near(combo.forward, -1.0F) && Near(combo.strafe, 1.0F) &&
              Near(combo.vertical, 1.0F) && Near(combo.pitch_delta, 0.02F),
        "comma-separated tokens accumulate across fields");

    const auto opposed = omega::runtime::ParseFreeFlyScript(
        "left right nonsense", 0.1F);
    Check(Near(opposed.yaw_delta, 0.0F) && opposed.forward == 0.0F,
        "opposed turns cancel and unknown tokens are ignored");
}
void TestLookAtViewMatrix()
{
    // Camera 10 units back along -Y, looking at the origin, world up = +Z.
    const auto m_opt = omega::runtime::LookAtViewMatrix(
        omega::asset::Float3IR{.x = 0.0F, .y = -10.0F, .z = 0.0F},
        omega::asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.0F},
        omega::asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F});
    Check(m_opt.has_value(), "look-at builds for finite inputs");
    if (!m_opt)
        return;
    const auto m = *m_opt;
    // forward = +Y, up-row = +Z, right-row = -X (left-handed right = up x forward).
    Check(Near(m.row_major[8], 0.0F) && Near(m.row_major[9], 1.0F) &&
              Near(m.row_major[10], 0.0F),
          "look-at forward row is +Y");
    Check(Near(m.row_major[4], 0.0F) && Near(m.row_major[6], 1.0F),
          "look-at up row is +Z (Z-up)");
    Check(Near(m.row_major[0], -1.0F), "look-at right row is -X");
    // The forward-row translation is -dot(forward, eye): the target (origin) sits
    // at view depth 10 in front of the camera, and the eye at depth 0.
    Check(Near(m.row_major[11], 10.0F), "look-at target is 10 units in front");
    Check(Near(m.row_major[3], 0.0F) && Near(m.row_major[7], 0.0F),
          "look-at centres the eye's right/up view coordinates");
}

bool AllFinite(const omega::asset::Matrix4x4IR& m)
{
    for (const float value : m.row_major)
    {
        if (!std::isfinite(value))
            return false;
    }
    return true;
}

void TestProjectionRejectsInvalidParameters()
{
    using omega::runtime::PerspectiveProjection;
    constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInf = std::numeric_limits<float>::infinity();
    Check(PerspectiveProjection(1.0F, 1.0F, 1.0F, 10.0F).has_value(), "sane parameters accepted");
    Check(!PerspectiveProjection(0.0F, 1.0F, 1.0F, 10.0F).has_value(), "zero fov rejected");
    Check(!PerspectiveProjection(-1.0F, 1.0F, 1.0F, 10.0F).has_value(), "negative fov rejected");
    Check(!PerspectiveProjection(3.1415927F, 1.0F, 1.0F, 10.0F).has_value(), "fov of pi rejected");
    Check(!PerspectiveProjection(4.0F, 1.0F, 1.0F, 10.0F).has_value(), "fov above pi rejected");
    Check(!PerspectiveProjection(kNaN, 1.0F, 1.0F, 10.0F).has_value(), "NaN fov rejected");
    Check(!PerspectiveProjection(1.0F, 0.0F, 1.0F, 10.0F).has_value(), "zero aspect rejected");
    Check(!PerspectiveProjection(1.0F, -1.0F, 1.0F, 10.0F).has_value(), "negative aspect rejected");
    Check(!PerspectiveProjection(1.0F, kInf, 1.0F, 10.0F).has_value(), "infinite aspect rejected");
    Check(!PerspectiveProjection(1.0F, 1.0F, 0.0F, 10.0F).has_value(), "zero near plane rejected");
    Check(!PerspectiveProjection(1.0F, 1.0F, -1.0F, 10.0F).has_value(), "negative near rejected");
    Check(!PerspectiveProjection(1.0F, 1.0F, 5.0F, 5.0F).has_value(), "zero-extent depth rejected");
    Check(!PerspectiveProjection(1.0F, 1.0F, 5.0F, 4.0F).has_value(), "inverted depth rejected");
    Check(!PerspectiveProjection(1.0F, 1.0F, 1.0F, kInf).has_value(), "infinite far rejected");
    Check(!PerspectiveProjection(1.0F, 1.0F, 1.0F, kNaN).has_value(), "NaN far rejected");
    Check(!PerspectiveProjection(1.0F, 1.0e-39F, 1.0F, 10.0F).has_value(),
        "an aspect whose reciprocal scale overflows is rejected");
}

void TestViewMatricesRejectNonFiniteInputs()
{
    using omega::asset::Float3IR;
    constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInf = std::numeric_limits<float>::infinity();
    omega::runtime::FreeFlyPose bad{};
    bad.position.x = kNaN;
    Check(!omega::runtime::FreeFlyViewMatrix(bad).has_value(), "NaN position rejected");
    bad = {};
    bad.yaw = kInf;
    Check(!omega::runtime::FreeFlyViewMatrix(bad).has_value(), "infinite yaw rejected");
    bad = {};
    bad.pitch = kNaN;
    Check(!omega::runtime::FreeFlyViewMatrix(bad).has_value(), "NaN pitch rejected");
    const Float3IR zero{};
    const Float3IR up{.x = 0.0F, .y = 0.0F, .z = 1.0F};
    Check(!omega::runtime::LookAtViewMatrix(Float3IR{.x = kNaN}, zero, up).has_value(),
        "NaN eye rejected");
    Check(!omega::runtime::LookAtViewMatrix(zero, Float3IR{.y = kInf}, up).has_value(),
        "infinite target rejected");
    Check(!omega::runtime::LookAtViewMatrix(zero, up, Float3IR{.x = kNaN}).has_value(),
        "NaN up rejected");
    // The difference of two huge finite points overflows and must be rejected, not replaced by
    // a fallback direction.
    Check(!omega::runtime::LookAtViewMatrix(Float3IR{.x = 3.0e38F, .y = 3.0e38F, .z = 3.0e38F},
              Float3IR{.x = -3.0e38F, .y = -3.0e38F, .z = -3.0e38F}, up)
               .has_value(),
        "a look direction that overflows is rejected");
    // A huge but representable direction keeps its true heading rather than the fallback.
    const auto far_look = omega::runtime::LookAtViewMatrix(
        Float3IR{.x = 1.0e30F, .y = 0.0F, .z = 0.0F}, zero, up);
    Check(far_look.has_value() && Near(far_look->row_major[8], -1.0F) &&
              Near(far_look->row_major[9], 0.0F) && Near(far_look->row_major[10], 0.0F),
        "a huge look distance keeps its direction");

    // Degenerate but finite look-at inputs stay finite and orthonormal-ish.
    const auto same = omega::runtime::LookAtViewMatrix(zero, zero, up);
    Check(same.has_value() && AllFinite(*same), "eye == target falls back to a finite basis");
    const auto parallel = omega::runtime::LookAtViewMatrix(zero, up, up);
    Check(parallel.has_value() && AllFinite(*parallel),
        "up parallel to the view falls back to a finite basis");
    const auto zero_up = omega::runtime::LookAtViewMatrix(zero, Float3IR{.x = 1.0F}, zero);
    Check(zero_up.has_value() && AllFinite(*zero_up), "a zero up vector falls back finitely");
}

void TestAdvanceIsFinitePreserving()
{
    constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInf = std::numeric_limits<float>::infinity();
    omega::runtime::FreeFlyPose pose{};
    pose.position = {.x = 1.0F, .y = 2.0F, .z = 3.0F};

    const auto nan_input = omega::runtime::AdvanceFreeFly(
        pose, {.forward = kNaN, .strafe = kInf, .vertical = kNaN, .yaw_delta = kNaN,
                  .pitch_delta = kInf},
        kNaN);
    Check(nan_input == pose, "all-non-finite input and speed leave the pose unchanged");

    omega::runtime::FreeFlyPose bad = pose;
    bad.yaw = kNaN;
    Check(omega::runtime::AdvanceFreeFly(bad, {.forward = 1.0F}, 1.0F).position == bad.position,
        "a non-finite starting pose is returned untouched");

    omega::runtime::FreeFlyPose far_pose{};
    far_pose.position.z = 3.0e38F;
    const auto overflow =
        omega::runtime::AdvanceFreeFly(far_pose, {.forward = 1.0F}, 3.0e38F);
    Check(overflow == far_pose, "a step that would overflow the position is rejected");

    const auto yaw_overflow = omega::runtime::AdvanceFreeFly(
        omega::runtime::FreeFlyPose{.position = {}, .yaw = 3.0e38F, .pitch = 0.0F},
        {.yaw_delta = 3.0e38F}, 0.0F);
    Check(std::isfinite(yaw_overflow.yaw) && std::isfinite(yaw_overflow.pitch),
        "an overflowing yaw sum never produces a non-finite pose");

    const auto wrapped = omega::runtime::AdvanceFreeFly(
        omega::runtime::FreeFlyPose{.position = {}, .yaw = 3.0F, .pitch = 0.0F},
        {.yaw_delta = 1.0F}, 0.0F);
    Check(wrapped.yaw >= -3.1416F && wrapped.yaw <= 3.1416F && Near(wrapped.yaw, 4.0F - 6.2831853F),
        "yaw wraps into [-pi, pi]");

    const auto negative_pitch =
        omega::runtime::AdvanceFreeFly(omega::runtime::FreeFlyPose{}, {.pitch_delta = -10.0F}, 0.0F);
    Check(negative_pitch.pitch > -1.5708F && negative_pitch.pitch < -1.5F,
        "pitch clamps above -90 degrees");

    // At the pitch limit the camera basis stays finite, unit-length, and orthogonal.
    const omega::runtime::FreeFlyPose steep{.position = {}, .yaw = 0.7F, .pitch = 1.55334F};
    const auto fwd = omega::runtime::FreeFlyForward(steep);
    const auto right = omega::runtime::FreeFlyRight(steep);
    Check(Near(fwd.x * fwd.x + fwd.y * fwd.y + fwd.z * fwd.z, 1.0F) &&
              Near(right.x * right.x + right.y * right.y + right.z * right.z, 1.0F) &&
              Near(fwd.x * right.x + fwd.y * right.y + fwd.z * right.z, 0.0F),
        "forward/right stay orthonormal at the pitch limit");
    const auto steep_view = omega::runtime::FreeFlyViewMatrix(steep);
    Check(steep_view.has_value() && AllFinite(*steep_view), "view matrix is finite at the pitch limit");
}

void TestParseRejectsNonFiniteAndOversized()
{
    Check(!omega::runtime::ParseFreeFlyPose("nan,0,0,0,0").has_value(), "NaN field rejected");
    Check(!omega::runtime::ParseFreeFlyPose("0,inf,0,0,0").has_value(), "inf field rejected");
    Check(!omega::runtime::ParseFreeFlyPose("1e999,0,0,0,0").has_value(),
        "an out-of-range field rejected");
    Check(!omega::runtime::ParseFreeFlyPose("0,0,0,0,1.6").has_value(),
        "a pitch beyond the limit is rejected, not silently clamped");
    Check(!omega::runtime::ParseFreeFlyPose("0,0,0,0,-1.6").has_value(),
        "a pitch below the negative limit is rejected");
    Check(!omega::runtime::ParseFreeFlyPose("1,2,3,4,5,").has_value(), "trailing comma rejected");
    Check(!omega::runtime::ParseFreeFlyPose("").has_value(), "empty spec rejected");
    Check(!omega::runtime::ParseFreeFlyPose(std::string(257U, '1')).has_value(),
        "an oversized spec is rejected before parsing");
    const auto wrapped = omega::runtime::ParseFreeFlyPose("0,0,0,7,0");
    Check(wrapped.has_value() && wrapped->yaw >= -3.1416F && wrapped->yaw <= 3.1416F,
        "a parsed yaw is wrapped into [-pi, pi]");

    const auto huge = omega::runtime::ParseFreeFlyScript(std::string(4097U, 'x'), 0.1F);
    Check(huge.forward == 0.0F && huge.yaw_delta == 0.0F, "an oversized script yields zero input");
    const auto nan_step = omega::runtime::ParseFreeFlyScript(
        "right pitchup forward", std::numeric_limits<float>::quiet_NaN());
    Check(nan_step.yaw_delta == 0.0F && nan_step.pitch_delta == 0.0F && Near(nan_step.forward, 1.0F),
        "a non-finite look step zeroes only the look tokens");
    const auto repeated = omega::runtime::ParseFreeFlyScript("forward forward forward", 0.1F);
    Check(Near(repeated.forward, 3.0F), "repeated tokens accumulate");
}
} // namespace

int main()
{
    TestForwardProjectsToClipCentre();
    TestDepthRangeEndpoints();
    TestOffAxisSign();
    TestAdvanceMovesAlongForward();
    TestPitchClamp();
    TestParse();
    TestParseScript();
    TestLookAtViewMatrix();
    TestProjectionRejectsInvalidParameters();
    TestViewMatricesRejectNonFiniteInputs();
    TestAdvanceIsFinitePreserving();
    TestParseRejectsNonFiniteAndOversized();
    if (g_failures != 0)
    {
        std::cerr << g_failures << " free-fly camera test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "free-fly camera tests passed\n";
    return EXIT_SUCCESS;
}
