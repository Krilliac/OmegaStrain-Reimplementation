#include "camera_alpha.h"
#include "mounted_camera_geometry.h"
#include "mounted_cutout.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <span>
#include <string_view>
#include <vector>

namespace
{
using omega::app::CameraAlphaCovers;
using omega::app::MountedCameraGeometry;
using omega::asset::Float3IR;
int failures = 0;

void Check(bool condition, std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

struct Batch
{
    std::vector<Float3IR> positions;
    std::vector<std::array<float, 2>> uvs;
    std::vector<std::uint32_t> indices;
    std::size_t texture_slot{};
};

struct Surface
{
    struct Base
    {
        std::uint32_t width{}, height{};
        std::span<const std::uint8_t> rgba8_pixels;
    } base;
};

Batch Face(float z, std::size_t slot = 0U, float u = 0.25F)
{
    return {{{-2.0F, -2.0F, z}, {2.0F, -2.0F, z}, {0.0F, 2.0F, z}},
        {{u, 0.5F}, {u, 0.5F}, {u, 0.5F}}, {0U, 1U, 2U}, slot};
}

void CheckDistance(const MountedCameraGeometry& geometry, float expected,
    std::string_view message, Float3IR from = {}, Float3IR to = {0.0F, 0.0F, 10.0F})
{
    const auto distance = geometry.Distance(from, to);
    Check(distance && std::isfinite(*distance) && std::fabs(*distance - expected) <= 1e-5F,
        message);
}

void CutoutEdgeColor()
{
    using omega::app::PadMountedCutoutEdges;
    // Linear filtering halfway across this seam must retain the covered
    // color. The invisible pixel itself still fails the same alpha test.
    std::array<std::uint8_t, 20U> line{180, 100, 24, 255};
    PadMountedCutoutEdges(5U, 1U, line);
    const std::array<std::uint8_t, 20U> expected{
        180, 100, 24, 255, 180, 100, 24, 0, 0, 0, 0, 0, 0, 0, 0, 0, 180, 100, 24, 0};
    Check(line == expected, "repeat seam receives edge RGB once without changing alpha");
    PadMountedCutoutEdges(5U, 1U, line);
    Check(line == expected, "padding does not grow on a second pass");
    const std::array<std::uint8_t, 5U> alpha{line[3], line[7], line[11], line[15], line[19]};
    Check(CameraAlphaCovers(alpha, 5U, 1U, 0.0, 0.5) &&
              !CameraAlphaCovers(alpha, 5U, 1U, 0.9, 0.5),
        "the camera still sees through the transparent center beside a covered seam");

    // Four distinct texels in the smallest two-dimensional mip. Count
    // each donor once even though opposite neighbors wrap to the same texel.
    std::array<std::uint8_t, 16U> tiny{
        192, 0, 0, 128, 0, 0, 0, 0, 0, 0, 192, 64, 20, 5, 8, 0};
    PadMountedCutoutEdges(2U, 2U, tiny);
    Check(tiny == std::array<std::uint8_t, 16U>{
              192, 0, 0, 128, 128, 0, 64, 0, 0, 0, 192, 64, 20, 5, 8, 0},
        "alpha-weighted diagonal and direct colors preserve supplied transparent RGB");
    std::array<std::uint8_t, 8U> below_cut{255, 255, 255, 63, 0, 0, 0, 0};
    const auto original = below_cut;
    PadMountedCutoutEdges(1U, 2U, below_cut);
    Check(below_cut == original, "subthreshold RGB never becomes a donor");
    std::array<std::uint8_t, 8U> invalid{30, 60, 90, 255};
    const auto intact = invalid;
    PadMountedCutoutEdges(0U, 2U, invalid);
    PadMountedCutoutEdges(2U, 2U, invalid);
    PadMountedCutoutEdges(1U, 1U, invalid);
    PadMountedCutoutEdges(513U, 1U, invalid);
    Check(invalid == intact, "invalid extents and mismatched byte counts are untouched");
}

void AlphaCentersSeamsAndWrap()
{
    const std::array<std::uint8_t, 4> diagonal{255U, 0U, 0U, 255U};
    Check(CameraAlphaCovers(diagonal, 2U, 2U, 0.25, 0.25), "top-left texel center");
    Check(!CameraAlphaCovers(diagonal, 2U, 2U, 0.75, 0.25), "top-right transparent center");
    Check(!CameraAlphaCovers(diagonal, 2U, 2U, 0.25, 0.75), "bottom-left transparent center");
    Check(CameraAlphaCovers(diagonal, 2U, 2U, 0.75, 0.75), "bottom-right texel center");
    for (double coordinate : {-100.0, -1.0, 0.0, 1.0, 100.0})
    {
        Check(CameraAlphaCovers(diagonal, 2U, 2U, coordinate, 0.25), "horizontal repeat seam");
        Check(CameraAlphaCovers(diagonal, 2U, 2U, 0.25, coordinate), "vertical repeat seam");
    }
    Check(CameraAlphaCovers(diagonal, 2U, 2U, -0.75, 1.25), "negative and positive center wrap");
    Check(!CameraAlphaCovers(diagonal, 2U, 2U, -0.25, -0.75), "transparent wrapped center");
    Check(CameraAlphaCovers(diagonal, 2U, 2U,
        std::numeric_limits<double>::max(), -std::numeric_limits<double>::max()),
        "largest finite coordinates reduce before scaling");
    const std::array<std::uint8_t, 4> corner{255U, 0U, 0U, 0U};
    Check(CameraAlphaCovers(corner, 2U, 2U, 0.0, 0.0), "four-way seam averages to exactly 63.75");
    Check(CameraAlphaCovers(corner, 2U, 2U, -std::numeric_limits<double>::denorm_min(), 0.0),
        "tiny negative coordinate rounding to repeat seam stays in bounds");
}

void AlphaThresholdAndInvalidInputs()
{
    const std::array<std::uint8_t, 2> ramp{0U, 255U};
    // The quarter interpolation is exactly 255 / 4, the coverage boundary.
    Check(CameraAlphaCovers(ramp, 2U, 1U, 0.375, 0.5), "inclusive bilinear threshold");
    Check(!CameraAlphaCovers(ramp, 2U, 1U, std::nextafter(0.375, 0.0), 0.5),
        "one double step below threshold remains transparent");
    Check(CameraAlphaCovers(ramp, 2U, 1U, std::nextafter(0.375, 1.0), 0.5),
        "one double step above threshold covers");
    const std::array<std::uint8_t, 1> below{63U}, above{64U};
    Check(!CameraAlphaCovers(below, 1U, 1U, -25.5, 40.0), "one-pixel alpha 63 rejected");
    Check(CameraAlphaCovers(above, 1U, 1U, -25.5, 40.0), "one-pixel alpha 64 accepted");
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    for (double coordinate : {nan, inf, -inf})
    {
        Check(!CameraAlphaCovers(above, 1U, 1U, coordinate, 0.5), "nonfinite u rejected");
        Check(!CameraAlphaCovers(above, 1U, 1U, 0.5, coordinate), "nonfinite v rejected");
    }
    Check(!CameraAlphaCovers({}, 1U, 1U, 0.5, 0.5), "empty alpha span rejected");
    Check(!CameraAlphaCovers(ramp, 1U, 1U, 0.5, 0.5), "oversized alpha span rejected");
    Check(!CameraAlphaCovers(above, 2U, 1U, 0.5, 0.5), "short alpha span rejected");
    for (std::uint32_t invalid : {0U, 513U, std::numeric_limits<std::uint32_t>::max()})
    {
        Check(!CameraAlphaCovers(above, invalid, 1U, 0.5, 0.5), "invalid alpha width rejected");
        Check(!CameraAlphaCovers(above, 1U, invalid, 0.5, 0.5), "invalid alpha height rejected");
    }
    const std::vector<std::uint8_t> maximum(512U * 512U, 64U);
    Check(CameraAlphaCovers(maximum, 512U, 512U, 0.5, 0.5), "maximum alpha dimensions accepted");
}

void GeometryCoverageAndDistance()
{
    const std::array<std::uint8_t, 8> cutout{0U, 0U, 0U, 0U, 0U, 0U, 0U, 255U};
    const std::array<std::uint8_t, 4> solid{0U, 0U, 0U, 255U};
    const std::array<Surface, 2> surfaces{{{{2U, 1U, cutout}}, {{1U, 1U, solid}}}};
    std::array batches{Face(2.0F), Face(6.0F, 1U)};
    const auto gap = MountedCameraGeometry::Build(batches, surfaces, 2U);
    Check(!gap.empty(), "visual triangles produce a camera index");
    CheckDistance(gap, 6.0F, "transparent foreground continues to solid behind");
    CheckDistance(gap, 4.0F, "reverse segment hits solid first", {0.0F, 0.0F, 10.0F}, {});
    Check(!gap.Distance({}, {0.0F, 0.0F, 5.0F}), "solid beyond segment is excluded");
    batches = {Face(6.0F), Face(2.0F, 1U)};
    CheckDistance(MountedCameraGeometry::Build(batches, surfaces, 2U), 2.0F,
        "solid foreground wins over transparent background");
    batches = {Face(2.0F, 0U, 0.75F), Face(6.0F, 1U)};
    CheckDistance(MountedCameraGeometry::Build(batches, surfaces, 2U), 2.0F,
        "opaque texel in mixed cutout occludes");
    batches[0].uvs = {{0.25F, 0.5F}, {0.25F, 0.5F}, {0.75F, 0.5F}};
    CheckDistance(MountedCameraGeometry::Build(batches, surfaces, 2U), 2.0F,
        "barycentric UV interpolation reaches covered half-alpha texel blend");
    batches = {Face(2.0F), Face(6.0F)};
    Check(!MountedCameraGeometry::Build(batches, surfaces, 2U).Distance({}, {0.0F, 0.0F, 10.0F}),
        "all transparent faces leave the segment clear");
    for (std::size_t missing : std::array<std::size_t, 2>{2U, std::numeric_limits<std::size_t>::max()})
    {
        batches[0].texture_slot = missing;
        CheckDistance(MountedCameraGeometry::Build(batches, surfaces, 2U), 2.0F,
            "unresident texture slot uses solid neutral fallback");
    }
    Check(!gap.Distance({}, {}), "zero-length segment misses");
    Check(!gap.Distance({10.0F, 0.0F, 0.0F}, {10.0F, 0.0F, 10.0F}), "off-triangle ray misses");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    for (float value : {nan, inf, -inf})
    {
        Check(!gap.Distance({value, 0.0F, 0.0F}, {0.0F, 0.0F, 10.0F}), "nonfinite origin misses");
        Check(!gap.Distance({}, {0.0F, 0.0F, value}), "nonfinite endpoint misses");
        auto bad = std::array{Face(2.0F)};
        bad[0].uvs[0][0] = value;
        Check(!MountedCameraGeometry::Build(bad, surfaces, 2U).Distance({}, {0.0F, 0.0F, 10.0F}),
            "nonfinite cutout UV cannot cover a hit");
    }
    CheckDistance(gap, 1.0F, "distance measured from nonzero origin",
        {0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, 6.0F});
    const std::array fractional{Face(1.234375F, 1U)};
    CheckDistance(MountedCameraGeometry::Build(fractional, surfaces, 2U), 1.234375F,
        "fractional world distance keeps precision");
}

void GeometryInvalidInputsAndBounds()
{
    const std::array<std::uint8_t, 4> solid{0U, 0U, 0U, 255U};
    const std::array<Surface, 1> surfaces{{{{1U, 1U, solid}}}};
    const std::array batches{Face(2.0F)};
    const MountedCameraGeometry empty;
    Check(empty.empty() && !empty.Distance({}, {0.0F, 0.0F, 10.0F}), "default index requests fallback");
    Check(MountedCameraGeometry::Build(std::vector<Batch>{}, surfaces, 1U).empty(), "no batches fallback");
    Check(MountedCameraGeometry::Build(batches, surfaces, 0U).empty(), "zero resident fallback");
    Check(MountedCameraGeometry::Build(batches, surfaces, 2U).empty(), "resident exceeds surfaces fallback");
    std::vector<Surface> many(1025U, surfaces[0]);
    Check(!MountedCameraGeometry::Build(batches, many, 1024U).empty(), "maximum resident slots accepted");
    Check(MountedCameraGeometry::Build(batches, many, 1025U).empty(), "too many resident slots fallback");
    for (int mode = 0; mode < 5; ++mode)
    {
        auto bad = batches;
        if (mode == 0) bad[0].indices.clear();
        if (mode == 1) bad[0].indices.push_back(0U);
        if (mode == 2) bad[0].uvs.pop_back();
        if (mode == 3) bad[0].indices[2] = 3U;
        if (mode == 4) bad[0].indices[0] = std::numeric_limits<std::uint32_t>::max();
        Check(MountedCameraGeometry::Build(bad, surfaces, 1U).empty(), "invalid batch requests fallback");
    }
    for (float value : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()})
    {
        auto bad = batches;
        bad[0].positions[0].x = value;
        Check(MountedCameraGeometry::Build(bad, surfaces, 1U).empty(), "nonfinite geometry fallback");
    }
    for (int mode = 0; mode < 6; ++mode)
    {
        auto bad = surfaces;
        if (mode == 0) bad[0].base.width = 0U;
        if (mode == 1) bad[0].base.height = 0U;
        if (mode == 2) bad[0].base.width = 513U;
        if (mode == 3) bad[0].base.height = 513U;
        if (mode == 4) bad[0].base.rgba8_pixels = std::span(solid).first(3U);
        if (mode == 5) bad[0].base.width = 2U;
        Check(MountedCameraGeometry::Build(batches, bad, 1U).empty(), "invalid surface fallback");
    }
    auto too_many_faces = batches;
    too_many_faces[0].indices.resize((512U * 1024U + 1U) * 3U);
    Check(MountedCameraGeometry::Build(too_many_faces, surfaces, 1U).empty(), "triangle count bound fallback");

    // Reuse one source image: only the owned alpha copies consume the mask budget.
    std::vector<std::uint8_t> rgba(512U * 512U * 4U, 255U);
    rgba[3] = 0U;
    std::vector<Surface> masks(65U, Surface{{512U, 512U, rgba}});
    Check(!MountedCameraGeometry::Build(batches, masks, 64U).empty(), "exact 16 MiB alpha budget accepted");
    Check(MountedCameraGeometry::Build(batches, masks, 65U).empty(), "excess alpha budget fallback");
}

void VisualFollowArm()
{
    const std::array<std::uint8_t, 8> alpha{0U, 0U, 0U, 0U, 0U, 0U, 0U, 255U};
    const std::array<Surface, 1> surfaces{{{{2U, 1U, alpha}}}};
    const auto index = [&](const Batch& batch) {
        return MountedCameraGeometry::Build(std::array{batch}, surfaces, 1U);
    };
    const Float3IR target{}, body{0.0F, -0.5F, 0.0F}, eye{0.0F, 0.0F, 10.0F};
    auto solid = index(Face(8.0F, 0U, 0.75F));
    const auto corrected = solid.ShortenArm(target, body, eye);
    Check(corrected && *corrected == Float3IR{0.0F, 0.0F, 7.25F} &&
            !solid.Distance(body, *corrected) && !solid.Distance(target, *corrected),
        "a foreground visual obstruction shortens the arm without turning it");
    Check(!solid.ShortenArm(target, body, {0.0F, 0.0F, 5.0F}),
        "visual probing never extends a collision-shortened arm");
    Check(!index(Face(8.0F)).ShortenArm(target, body, eye),
        "a clear texel leaves the original camera in place");
    Check(!index(Face(2.0F, 0U, 0.75F)).ShortenArm(target, body, eye),
        "surfaces touching the actor cannot pull the eye inside the character");
    auto narrow = Face(8.0F, 0U, 0.75F);
    for (auto& point : narrow.positions)
        point.y *= 0.01F;
    const auto post = index(narrow);
    Check(post.Distance(target, eye) && !post.Distance(body, eye) &&
            !post.ShortenArm(target, body, eye),
        "a narrow post across only the focus point leaves the camera in place");
}

void OppositeShoulderClearance()
{
    using omega::app::TryOppositeShoulder;
    using omega::gameplay::BuildSpatialBvh;
    using omega::gameplay::CollisionTriangle;
    constexpr Float3IR body{0, 0, 0}, shoulder{-0.92F, -0.69F, 2.6F};
    constexpr Float3IR head{0, 0, 3.5F}, eye{-1.4F, -0.05F, 3.1F};
    constexpr Float3IR side{1, 0, 0};
    const CollisionTriangle wall{{-1.8F, -20, -10}, {-1.8F, 20, -10}, {-1.8F, 0, 20}};
    const CollisionTriangle rear{{-10, 2, -10}, {10, 2, -10}, {0, 2, 20}};
    const auto corner = BuildSpatialBvh(std::array{wall});
    const auto closed = BuildSpatialBvh(std::array{wall, rear});
    Check(corner && closed, "build side and rear camera obstructions");
    if (!corner || !closed)
        return;
    const auto candidate = [&](const auto& geometry, Float3IR normal,
                               const MountedCameraGeometry* visual = nullptr) {
        return TryOppositeShoulder(geometry, visual, body, shoulder, head, eye,
            normal, 0.6F, -0.8F, 0.5F);
    };
    const auto open = candidate(*corner, side);
    Check(open && open->x > -1.25F && open->z > shoulder.z &&
            std::fabs(-0.6F * open->x + 0.8F * open->y - 3.6F) < 0.001F &&
            candidate(*corner, side) == open,
        "downward view stays behind the player with side-wall clearance");
    Check(!candidate(*closed, side) && !candidate(*corner, {0, 0, -1}) &&
            !candidate(*corner, {0.6F, -0.8F, 0}),
        "rear obstruction, ceiling and head-on clamp preserve the close view");
    const std::array<std::uint8_t, 4> pixel{255, 255, 255, 255};
    const std::array<Surface, 1> surfaces{{{{1U, 1U, pixel}}}};
    const Batch face{{rear.a, rear.b, rear.c}, {{0, 0}, {0, 0}, {0, 0}}, {0, 1, 2}};
    const auto visual = MountedCameraGeometry::Build(std::array{face}, surfaces, 1U);
    Check(!visual.empty() && !candidate(*corner, side, &visual),
        "render-only obstacles also veto an opposite shoulder");

    using omega::app::ResolveSmoothedOppositeShoulder;
    constexpr float min_arm = 3.4F;
    // Pinched right-shoulder entry keeps the actor visible immediately (>= min_arm)
    // while advancing smoothly toward the full opposite shoulder across clear ticks.
    const auto entered = ResolveSmoothedOppositeShoulder(
        *corner, nullptr, body, shoulder, head, eye, side, 0.6F, -0.8F, 0.5F, min_arm, 0.0F, 0.25F);
    const float entered_arm = std::hypot(entered.eye.x - shoulder.x, entered.eye.y - shoulder.y);
    const auto settled = ResolveSmoothedOppositeShoulder(*corner, nullptr, body, shoulder, head,
        eye, side, 0.6F, -0.8F, 0.5F, min_arm, entered.blend, 0.25F);
    const auto immediate = ResolveSmoothedOppositeShoulder(
        *corner, nullptr, body, shoulder, head, eye, side, 0.6F, -0.8F, 0.5F, min_arm, 0.0F, 1.0F);
    Check(entered.blend > 0.0F && entered.blend < 1.0F && entered_arm >= min_arm &&
            settled.blend == 1.0F && settled.eye == *open &&
            immediate.blend == 1.0F && immediate.eye == *open,
        "tight side pinch enters smoothly outside suppression radius and settles on opposite shoulder");

    // Hysteresis holds the opposite shoulder while the right arm remains inside
    // the exit margin beside the side wall (preventing boundary chatter).
    const CollisionTriangle hysteresis_wall{{-3.5F, -20, -10}, {-3.5F, 20, -10}, {-3.5F, 0, 20}};
    const auto wide_corner = BuildSpatialBvh(std::array{hysteresis_wall});
    Check(wide_corner.has_value(), "build wider side wall for hysteresis check");
    if (wide_corner)
    {
        const Float3IR hysteresis_eye{
            shoulder.x - 0.6F * 3.6F, shoulder.y + 0.8F * 3.6F, shoulder.z + 1.8F};
        const auto held = ResolveSmoothedOppositeShoulder(*wide_corner, nullptr, body, shoulder,
            head, hysteresis_eye, side, 0.6F, -0.8F, 0.5F, min_arm, 1.0F, 0.25F);
        Check(held.blend == 1.0F && held.eye == *open,
            "hysteresis holds opposite shoulder within exit margin beside side wall");
        // Verify that a fresh entry at the same distance (prev=0) stays on the right shoulder.
        const auto fresh = ResolveSmoothedOppositeShoulder(*wide_corner, nullptr, body, shoulder,
            head, hysteresis_eye, side, 0.6F, -0.8F, 0.5F, min_arm, 0.0F, 0.25F);
        Check(fresh.blend == 0.0F && fresh.eye == hysteresis_eye,
            "hysteresis band does not trigger opposite shoulder from ordinary right view");
        // If wall_normal clears inside the hysteresis band, fall through to smooth return.
        const auto hyst_return = ResolveSmoothedOppositeShoulder(*wide_corner, nullptr, body,
            shoulder, head, hysteresis_eye, {}, 0.6F, -0.8F, 0.5F, min_arm, 1.0F, 0.25F);
        Check(std::fabs(hyst_return.blend - 0.75F) < 1e-5F && hyst_return.eye != hysteresis_eye &&
                hyst_return.eye != *open,
            "cleared side wall inside hysteresis band ramps smoothly back to right shoulder");
    }

    // Once the right shoulder opens past the hysteresis margin, the eye ramps
    // smoothly back across clear ticks toward the ordinary right-shoulder eye.
    const Float3IR open_right_eye{shoulder.x - 0.6F * 6.0F, shoulder.y + 0.8F * 6.0F, shoulder.z + 2.4F};
    const auto empty_wall = BuildSpatialBvh(std::array{CollisionTriangle{{50, -20, -10}, {50, 20, -10}, {50, 0, 20}}});
    Check(empty_wall.has_value(), "build distant non-blocking wall");
    if (empty_wall)
    {
        const auto step1 = ResolveSmoothedOppositeShoulder(
            *empty_wall, nullptr, body, shoulder, head, open_right_eye, {}, 0.6F, -0.8F, 0.5F, min_arm, 1.0F, 0.25F);
        const auto step2 = ResolveSmoothedOppositeShoulder(
            *empty_wall, nullptr, body, shoulder, head, open_right_eye, {}, 0.6F, -0.8F, 0.5F, min_arm, step1.blend, 0.25F);
        const auto step4 = ResolveSmoothedOppositeShoulder(
            *empty_wall, nullptr, body, shoulder, head, open_right_eye, {}, 0.6F, -0.8F, 0.5F, min_arm, 0.25F, 0.25F);
        Check(std::fabs(step1.blend - 0.75F) < 1e-5F && std::fabs(step2.blend - 0.50F) < 1e-5F &&
                step4.blend == 0.0F && step4.eye == open_right_eye &&
                step1.eye != open_right_eye && step1.eye != *open,
            "returning to open right shoulder ramps smoothly across ticks");

        // Revalidation vetoes a mid-return eye that would clip a visual obstacle,
        // snapping cleanly back to the verified right-shoulder eye.
        const auto vetoed_return = ResolveSmoothedOppositeShoulder(
            *empty_wall, &visual, body, shoulder, head, open_right_eye, {}, 0.6F, -0.8F, 0.5F, min_arm, 1.0F, 0.25F);
        Check(vetoed_return.blend == 0.0F && vetoed_return.eye == open_right_eye,
            "visual obstacle during return ramp snaps safely to right shoulder");
    }

    // Read-only zero-step evaluation must never advance blend from 0 or past
    // an intermediate blend, staying monotonic with a subsequent small step.
    const auto zero_from_rest = ResolveSmoothedOppositeShoulder(
        *corner, nullptr, body, shoulder, head, eye, side, 0.6F, -0.8F, 0.5F, min_arm, 0.0F, 0.0F);
    const auto zero_at_mid = ResolveSmoothedOppositeShoulder(*corner, nullptr, body, shoulder, head,
        eye, side, 0.6F, -0.8F, 0.5F, min_arm, entered.blend, 0.0F);
    const auto small_step = ResolveSmoothedOppositeShoulder(*corner, nullptr, body, shoulder, head,
        eye, side, 0.6F, -0.8F, 0.5F, min_arm, 0.0F, 0.1333F);
    Check(zero_from_rest.blend == 0.0F && zero_from_rest.eye == eye &&
            zero_at_mid.blend == entered.blend && zero_at_mid.eye == entered.eye &&
            zero_from_rest.blend <= small_step.blend,
        "zero-step evaluation stays read-only and monotonic with positive ticks");

    // NaN wall normal is rejected rather than passing fabs(z) <= 0.2F.
    const float nan_val = std::numeric_limits<float>::quiet_NaN();
    Check(!candidate(*corner, {1.0F, 0.0F, nan_val}), "nonfinite wall normal z is rejected");

    // Corner wall intersecting [base_eye, blended] while clear of body/shoulder/head
    // rays and 6-axis near-plane probes must still veto the return ramp.
    const Float3IR wide_base_eye{-5.72F, 5.71F, 6.6F};
    const std::array<CollisionTriangle, 2> corner_pillar{{
        {{-2.0F, 4.44F, -10.0F}, {-2.0F, 6.0F, -10.0F}, {-2.0F, 4.44F, 20.0F}},
        {{-2.0F, 6.0F, -10.0F}, {-2.0F, 6.0F, 20.0F}, {-2.0F, 4.44F, 20.0F}},
    }};
    const auto pillar_bvh = BuildSpatialBvh(corner_pillar);
    Check(pillar_bvh.has_value(), "build return-segment corner pillar");
    if (pillar_bvh)
    {
        const auto corner_veto = ResolveSmoothedOppositeShoulder(*pillar_bvh, nullptr, body,
            shoulder, head, wide_base_eye, {}, 0.6F, -0.8F, 0.5F, min_arm, 1.0F, 0.26F);
        Check(corner_veto.blend == 0.0F && corner_veto.eye == wide_base_eye,
            "corner wall crossing return segment [base_eye, blended] vetoes return ramp");
    }
}

void GeometryOwnsSources()
{
    MountedCameraGeometry geometry;
    {
        std::vector<std::uint8_t> pixels{0U, 0U, 0U, 0U, 0U, 0U, 0U, 255U};
        std::vector<Surface> surfaces{{{2U, 1U, pixels}}};
        std::vector<Batch> batches{Face(2.0F)};
        // At x = 0, barycentric u is .25 (transparent texel center).
        // At x = .5, u is .375 (the inclusive coverage threshold).
        batches[0].uvs = {{0.0F, 0.5F}, {1.0F, 0.5F}, {0.0F, 0.5F}};
        geometry = MountedCameraGeometry::Build(batches, surfaces, 1U);
        pixels[3] = 255U;
        pixels[7] = 0U;
        batches[0].positions.clear();
        batches[0].uvs.clear();
        batches[0].indices.clear();
    }
    Check(!geometry.empty(), "index survives released batch and image storage");
    Check(!geometry.Distance({}, {0.0F, 0.0F, 10.0F}), "owned transparent alpha survives source mutation");
    CheckDistance(geometry, 2.0F, "owned opaque alpha and geometry survive source release",
        {0.5F, 0.0F, 0.0F}, {0.5F, 0.0F, 10.0F});
}
void VisualRange()
{
    const std::array<std::uint8_t, 4> solid{0U, 0U, 0U, 255U};
    const std::array<Surface, 1> surfaces{{{{1U, 1U, solid}}}};
    const auto compact = MountedCameraGeometry::Build(std::array{Face(4.0F)}, surfaces, 1U);
    Check(!compact.empty() && compact.FarPlane({}, 400.0F) == 400.0F &&
              MountedCameraGeometry{}.FarPlane({500.0F, 0.0F, 0.0F}, 400.0F) == 400.0F,
        "small scenes and missing visual geometry retain the existing range");
    Check(compact.FarPlane({0.0F, 0.0F, 454.0F}, 400.0F) == 800.0F &&
              compact.FarPlane({0.0F, 0.0F, 904.0F}, 400.0F) == 1600.0F,
        "an inspection camera beyond the scene can still see the surface");
    Check(compact.FarPlane({0.0F, 0.0F, 404.0F}, 400.0F) == 800.0F &&
              compact.FarPlane({0.0F, 0.0F, 404.0F}, 1300.0F) == 1300.0F,
        "clip margin covers a boundary face and never shrinks a larger requested range");
    const auto far = MountedCameraGeometry::Build(
        std::array{Face(-350.0F), Face(350.0F)}, surfaces, 1U);
    Check(!far.empty() && far.FarPlane({}, 400.0F) == 800.0F &&
              far.FarPlane({-1.0F, 1.0F, 349.0F}, 400.0F) == 800.0F &&
              far.FarPlane({0.0F, 0.0F, -349.0F}, 400.0F) == 800.0F,
        "the visual diagonal keeps the depth range stable throughout a large level");
    Check(far.FarPlane({600.0F, 0.0F, 0.0F}, 400.0F) == 1600.0F,
        "diagonal coverage includes separation on more than one axis");
    const auto huge = std::numeric_limits<float>::max();
    Check(far.FarPlane({-huge, huge, -huge}, 400.0F) == 6400.0F &&
              far.FarPlane({0.0F, std::numeric_limits<float>::infinity(), 0.0F}, 400.0F) == 400.0F &&
              far.FarPlane({}, 0.0F) == 0.0F &&
              std::isnan(far.FarPlane({}, std::numeric_limits<float>::quiet_NaN())),
        "extreme finite distances are bounded and invalid projection inputs remain invalid");
}

void PortalBatchesExcluded()
{
    struct PortalBatch
    {
        std::vector<Float3IR> positions;
        std::vector<std::array<float, 2>> uvs;
        std::vector<std::uint32_t> indices;
        std::size_t texture_slot{};
        std::uint32_t portal_id{};
    };
    const std::array<std::uint8_t, 4> solid{0U, 0U, 0U, 255U};
    const std::array<Surface, 1> surfaces{{{{1U, 1U, solid}}}};
    const auto portal = Face(3.0F);
    const auto wall = Face(7.0F);
    const std::vector<PortalBatch> batches{
        {portal.positions, portal.uvs, portal.indices, 0U, 0x80000001U},
        {portal.positions, portal.uvs, {0U, 1U}, 0U, 77U},
        {wall.positions, wall.uvs, wall.indices, 0U, 0U},
    };
    const auto geometry = MountedCameraGeometry::Build(batches, surfaces, 1U);
    Check(!geometry.empty(), "static batch builds when portal and malformed portal batches are skipped");
    CheckDistance(geometry, 7.0F, "non-zero portal_id batch is excluded from camera geometry");
    const std::vector<PortalBatch> portal_only{
        {portal.positions, portal.uvs, portal.indices, 0U, 42U},
    };
    Check(MountedCameraGeometry::Build(portal_only, surfaces, 1U).empty(),
        "portal-only batch set yields empty camera geometry");
}

} // namespace

int main()
{
    CutoutEdgeColor();
    AlphaCentersSeamsAndWrap();
    AlphaThresholdAndInvalidInputs();
    GeometryCoverageAndDistance();
    GeometryInvalidInputsAndBounds();
    VisualFollowArm();
    OppositeShoulderClearance();
    GeometryOwnsSources();
    VisualRange();
    PortalBatchesExcluded();
    if (failures != 0)
        return EXIT_FAILURE;
    std::cout << "mounted camera tests passed\n";
    return EXIT_SUCCESS;
}
