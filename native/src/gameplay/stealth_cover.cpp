#include "omega/gameplay/stealth_cover.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>

namespace omega::gameplay
{
namespace
{
using asset::Float3IR;

inline constexpr double kLowCoverHeightMeters = 1.20;
inline constexpr double kHighCoverHeightMeters = 2.20;
inline constexpr double kCoverBaseToleranceMeters = 0.05;
inline constexpr double kMinSegmentLengthSq = 1.0e-8;
inline constexpr double kMinNormalLengthSq = 1.0e-8;
inline constexpr double kBouncePushOutEpsilon = 1.0e-3;
inline constexpr std::uint32_t kMaxSubBouncesPerStep = 4U;

struct Vec3D final
{
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

[[nodiscard]] bool IsFiniteVec3(const Float3IR& v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] bool IsFiniteVec3D(const Vec3D& v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] Vec3D ToD(const Float3IR& v) noexcept
{
    return Vec3D{static_cast<double>(v.x), static_cast<double>(v.y), static_cast<double>(v.z)};
}

[[nodiscard]] Float3IR ToF(const Vec3D& v) noexcept
{
    return Float3IR{static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}

[[nodiscard]] Vec3D Add(const Vec3D& a, const Vec3D& b) noexcept
{
    return Vec3D{a.x + b.x, a.y + b.y, a.z + b.z};
}

[[nodiscard]] Vec3D Sub(const Vec3D& a, const Vec3D& b) noexcept
{
    return Vec3D{a.x - b.x, a.y - b.y, a.z - b.z};
}

[[nodiscard]] Vec3D Scale(const Vec3D& v, const double s) noexcept
{
    return Vec3D{v.x * s, v.y * s, v.z * s};
}

[[nodiscard]] double Dot(const Vec3D& a, const Vec3D& b) noexcept
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

[[nodiscard]] Vec3D Cross(const Vec3D& a, const Vec3D& b) noexcept
{
    return Vec3D{
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x,
    };
}

[[nodiscard]] double LengthSq(const Vec3D& v) noexcept
{
    return Dot(v, v);
}

[[nodiscard]] std::optional<Vec3D> NormalizeHorizontal(const Float3IR& v) noexcept
{
    if (!IsFiniteVec3(v))
        return std::nullopt;
    const double nx = static_cast<double>(v.x);
    const double ny = static_cast<double>(v.y);
    const double len_sq = nx * nx + ny * ny;
    if (!(len_sq > kMinNormalLengthSq) || !std::isfinite(len_sq))
        return std::nullopt;
    const double inv_len = 1.0 / std::sqrt(len_sq);
    return Vec3D{nx * inv_len, ny * inv_len, 0.0};
}

[[nodiscard]] bool IsValidCoverSegment(const CoverSegment& seg, Vec3D& out_unit_normal) noexcept
{
    if (!IsValidCoverHeight(seg.height) || !IsFiniteVec3(seg.start) || !IsFiniteVec3(seg.end))
        return false;
    const Vec3D ab = Sub(ToD(seg.end), ToD(seg.start));
    const double ab_xy_sq = ab.x * ab.x + ab.y * ab.y;
    if (!(ab_xy_sq > kMinSegmentLengthSq) || !std::isfinite(ab_xy_sq))
        return false;
    const auto normal = NormalizeHorizontal(seg.outward_normal);
    if (!normal.has_value())
        return false;
    out_unit_normal = *normal;
    return true;
}

[[nodiscard]] std::optional<SpatialRaycastHit> RaycastTrianglesBruteForce(
    const Float3IR& origin,
    const Float3IR& unit_dir,
    const float max_distance,
    const std::span<const CollisionTriangle> triangles) noexcept
{
    if (triangles.empty() || !IsFiniteVec3(origin) || !IsFiniteVec3(unit_dir) ||
        !std::isfinite(max_distance) || max_distance < 0.0F)
    {
        return std::nullopt;
    }

    const Vec3D ro = ToD(origin);
    const Vec3D rd = ToD(unit_dir);
    double best_t = static_cast<double>(max_distance);
    std::optional<SpatialRaycastHit> best;

    constexpr double kDetEps = 1.0e-12;
    constexpr double kBaryEps = 1.0e-6;

    for (std::size_t idx = 0U; idx < triangles.size(); ++idx)
    {
        const CollisionTriangle& tri = triangles[idx];
        if (!IsFiniteVec3(tri.a) || !IsFiniteVec3(tri.b) || !IsFiniteVec3(tri.c))
            continue;

        const Vec3D a = ToD(tri.a);
        const Vec3D e1 = Sub(ToD(tri.b), a);
        const Vec3D e2 = Sub(ToD(tri.c), a);

        const Vec3D face_n = Cross(e1, e2);
        const double area2_sq = LengthSq(face_n);
        if (!(area2_sq > 1.0e-20) || !std::isfinite(area2_sq))
            continue;

        const Vec3D pvec = Cross(rd, e2);
        const double det = Dot(e1, pvec);
        if (std::fabs(det) < kDetEps)
            continue;

        const double inv_det = 1.0 / det;
        const Vec3D tvec = Sub(ro, a);
        const double u = Dot(tvec, pvec) * inv_det;
        if (u < -kBaryEps || u > 1.0 + kBaryEps)
            continue;

        const Vec3D qvec = Cross(tvec, e1);
        const double v = Dot(rd, qvec) * inv_det;
        if (v < -kBaryEps || (u + v) > 1.0 + kBaryEps)
            continue;

        const double t = Dot(e2, qvec) * inv_det;
        if (!std::isfinite(t) || t < 0.0 || t > best_t)
            continue;

        const bool strictly_nearer = !best.has_value() || t < best_t;
        if (!strictly_nearer)
            continue;

        const double inv_n_len = 1.0 / std::sqrt(area2_sq);
        Vec3D unit_n = Scale(face_n, inv_n_len);
        // Orient hit normal against the incoming ray direction (matching SpatialBvh::Raycast).
        if (Dot(unit_n, rd) > 0.0)
            unit_n = Scale(unit_n, -1.0);

        best_t = t;
        best = SpatialRaycastHit{
            .distance = static_cast<float>(t),
            .triangle_index = static_cast<std::uint32_t>(idx),
            .normal = ToF(unit_n),
        };
    }
    return best;
}

[[nodiscard]] std::optional<SpatialRaycastHit> SweepRay(
    const Float3IR& origin,
    const Float3IR& unit_dir,
    const float max_distance,
    const SpatialBvh* const bvh,
    const std::span<const CollisionTriangle> triangles) noexcept
{
    if (bvh != nullptr)
        return bvh->Raycast(origin, unit_dir, max_distance);
    return RaycastTrianglesBruteForce(origin, unit_dir, max_distance, triangles);
}
} // namespace

// ============================================================================
// AUDITORY STEALTH DETECTION
// ============================================================================
NoiseStimulusResult EvaluateNoiseStimulus(
    const Float3IR& listener_pos,
    const StealthNoiseEvent& event,
    const float occlusion_attenuation,
    const StealthNoiseParams& params) noexcept
{
    if (!IsValidStealthNoiseKind(event.kind) || !IsFiniteVec3(listener_pos) ||
        !IsFiniteVec3(event.position) || !std::isfinite(event.radius) || !(event.radius > 0.0F) ||
        !std::isfinite(event.intensity_scale) || event.intensity_scale < 0.0F ||
        !std::isfinite(occlusion_attenuation) || occlusion_attenuation < 0.0F ||
        occlusion_attenuation > 1.0F || !std::isfinite(params.investigation_threshold) ||
        !(params.investigation_threshold > 0.0F) || params.investigation_threshold > 1.0F ||
        !std::isfinite(params.falloff_exponent) || params.falloff_exponent < 0.5F ||
        params.falloff_exponent > 4.0F)
    {
        return NoiseStimulusResult{};
    }

    const Vec3D delta = Sub(ToD(event.position), ToD(listener_pos));
    const double dist_sq = LengthSq(delta);
    if (!std::isfinite(dist_sq))
        return NoiseStimulusResult{};

    const double dist = std::sqrt(dist_sq);
    const double radius = static_cast<double>(event.radius);
    if (dist >= radius)
    {
        return NoiseStimulusResult{
            .intensity = 0.0F,
            .triggers_investigation = false,
            .distance = static_cast<float>(std::min(dist, static_cast<double>(std::numeric_limits<float>::max()))),
        };
    }

    const double ratio = std::clamp(1.0 - (dist / radius), 0.0, 1.0);
    const double falloff = std::pow(ratio, static_cast<double>(params.falloff_exponent));
    const double base_loudness = static_cast<double>(DefaultNoiseBaseLoudness(event.kind));
    const double raw_intensity = base_loudness * static_cast<double>(event.intensity_scale) *
                                 falloff * static_cast<double>(occlusion_attenuation);
    const float intensity =
        static_cast<float>(std::clamp(std::isfinite(raw_intensity) ? raw_intensity : 0.0, 0.0, 1.0));

    return NoiseStimulusResult{
        .intensity = intensity,
        .triggers_investigation = intensity >= params.investigation_threshold,
        .distance = static_cast<float>(dist),
    };
}

// ============================================================================
// TACTICAL COVER SNAPPING & DIRECTIONAL OCCLUSION
// ============================================================================
std::optional<CoverSnapResult> EvaluateCoverSnap(
    const Float3IR& actor_pos,
    const float actor_radius,
    const std::span<const CoverSegment> segments,
    const float max_snap_distance) noexcept
{
    if (!IsFiniteVec3(actor_pos) || !std::isfinite(actor_radius) || !(actor_radius > 0.0F) ||
        !std::isfinite(max_snap_distance) || max_snap_distance < 0.0F || segments.empty())
    {
        return std::nullopt;
    }

    const Vec3D actor = ToD(actor_pos);
    const double max_dist = static_cast<double>(max_snap_distance);
    const double radius_d = static_cast<double>(actor_radius);

    std::optional<CoverSnapResult> best;
    double best_dist = std::numeric_limits<double>::infinity();

    for (std::size_t idx = 0U; idx < segments.size(); ++idx)
    {
        const CoverSegment& seg = segments[idx];
        Vec3D unit_normal{};
        if (!IsValidCoverSegment(seg, unit_normal))
            continue;

        const Vec3D a = ToD(seg.start);
        const Vec3D b = ToD(seg.end);
        const Vec3D ab = Sub(b, a);
        const double ab_len_sq = LengthSq(ab);
        if (!(ab_len_sq > kMinSegmentLengthSq) || !std::isfinite(ab_len_sq))
            continue;

        const double u = std::clamp(Dot(Sub(actor, a), ab) / ab_len_sq, 0.0, 1.0);
        const Vec3D closest = Add(a, Scale(ab, u));
        const Vec3D to_actor = Sub(actor, closest);

        // Actor must be on the front/protected side of the cover plane.
        const double signed_side = to_actor.x * unit_normal.x + to_actor.y * unit_normal.y;
        if (signed_side < -1.0e-4)
            continue;

        const double dist_sq = LengthSq(to_actor);
        if (!std::isfinite(dist_sq))
            continue;
        const double dist = std::sqrt(dist_sq);
        if (dist > max_dist)
            continue;

        if (!best.has_value() || dist < best_dist)
        {
            const Vec3D snap_pos = Add(closest, Scale(unit_normal, radius_d));
            if (!IsFiniteVec3D(snap_pos))
                continue;
            best_dist = dist;
            best = CoverSnapResult{
                .segment_index = static_cast<std::uint32_t>(idx),
                .segment_id = seg.id,
                .snap_position = ToF(snap_pos),
                .cover_normal = ToF(unit_normal),
                .height = seg.height,
                .distance_to_cover = static_cast<float>(dist),
            };
        }
    }

    return best;
}

bool IsFireBlockedByCover(
    const Float3IR& shooter_pos,
    const Float3IR& target_pos,
    const CoverSegment& cover,
    const bool target_crouched) noexcept
{
    Vec3D unit_normal{};
    if (!IsFiniteVec3(shooter_pos) || !IsFiniteVec3(target_pos) ||
        !IsValidCoverSegment(cover, unit_normal))
    {
        return false;
    }

    if (cover.height == CoverHeight::LowCover && !target_crouched)
        return false;

    const Vec3D s = ToD(shooter_pos);
    const Vec3D t = ToD(target_pos);
    const Vec3D a = ToD(cover.start);
    const Vec3D b = ToD(cover.end);

    // Target must lie on the protected side (+normal); shooter must lie on the
    // opposite side (-normal) so the fire ray crosses the cover plane.
    const double side_s = (s.x - a.x) * unit_normal.x + (s.y - a.y) * unit_normal.y;
    const double side_t = (t.x - a.x) * unit_normal.x + (t.y - a.y) * unit_normal.y;
    if (!(side_s < -1.0e-4) || side_t < -1.0e-4)
        return false;

    const double denom = side_t - side_s;
    if (!(denom > 1.0e-9) || !std::isfinite(denom))
        return false;

    const double hit_frac = -side_s / denom;
    if (hit_frac <= 0.0 || hit_frac > 1.0)
        return false;

    const Vec3D hit_pos = Add(s, Scale(Sub(t, s), hit_frac));
    const double abx = b.x - a.x;
    const double aby = b.y - a.y;
    const double ab_xy_sq = abx * abx + aby * aby;
    if (!(ab_xy_sq > kMinSegmentLengthSq))
        return false;

    const double seg_u = ((hit_pos.x - a.x) * abx + (hit_pos.y - a.y) * aby) / ab_xy_sq;
    if (seg_u < 0.0 || seg_u > 1.0)
        return false;

    const double cover_base_z = a.z + seg_u * (b.z - a.z);
    const double effective_height =
        cover.height == CoverHeight::HighCover ? kHighCoverHeightMeters : kLowCoverHeightMeters;
    const double z_low = cover_base_z - kCoverBaseToleranceMeters;
    const double z_high = cover_base_z + effective_height;

    return hit_pos.z >= z_low && hit_pos.z <= z_high;
}

// ============================================================================
// ZERO-HEAP BALLISTIC & THROWABLE PROJECTILE POOL
// ============================================================================
std::optional<ProjectileHandle> BallisticProjectilePool::Spawn(
    const ProjectileDesc& desc) noexcept
{
    if (!IsValidProjectileKind(desc.kind) || !IsFiniteVec3(desc.position) ||
        !IsFiniteVec3(desc.velocity) || !std::isfinite(desc.gravity) || desc.gravity < 0.0F ||
        !std::isfinite(desc.max_lifetime_seconds) || !(desc.max_lifetime_seconds > 0.0F) ||
        !std::isfinite(desc.fuse_seconds) || desc.fuse_seconds < 0.0F ||
        !std::isfinite(desc.restitution) || desc.restitution < 0.0F || desc.restitution > 1.0F ||
        desc.max_bounces > kMaxProjectileBouncesLimit || !std::isfinite(desc.splash_radius) ||
        desc.splash_radius < 0.0F || !std::isfinite(desc.damage) || desc.damage < 0.0F)
    {
        return std::nullopt;
    }

    if (desc.kind == ProjectileKind::Linear)
    {
        const double speed_sq = LengthSq(ToD(desc.velocity));
        if (!(speed_sq > 1.0e-12) || !std::isfinite(speed_sq))
            return std::nullopt;
    }

    for (std::size_t idx = 0U; idx < slots_.size(); ++idx)
    {
        Slot& slot = slots_[idx];
        if (slot.active)
            continue;

        const std::uint16_t next_gen =
            slot.generation == std::numeric_limits<std::uint16_t>::max()
                ? static_cast<std::uint16_t>(1U)
                : static_cast<std::uint16_t>(slot.generation + 1U);
        slot.active = true;
        slot.generation = next_gen;
        slot.kind = desc.kind;
        slot.position = desc.position;
        slot.velocity = desc.velocity;
        slot.gravity = desc.kind == ProjectileKind::ArcingThrowable ? desc.gravity : 0.0F;
        slot.age_seconds = 0.0F;
        slot.max_lifetime_seconds = desc.max_lifetime_seconds;
        slot.fuse_seconds = desc.fuse_seconds;
        slot.restitution = desc.restitution;
        slot.bounces_remaining = desc.max_bounces;
        slot.splash_radius = desc.splash_radius;
        slot.damage = desc.damage;
        slot.owner_id = desc.owner_id;
        ++active_count_;

        return ProjectileHandle{
            .slot = static_cast<std::uint16_t>(idx),
            .generation = next_gen,
        };
    }

    return std::nullopt;
}

bool BallisticProjectilePool::Despawn(const ProjectileHandle handle) noexcept
{
    if (handle.slot >= slots_.size() || handle.generation == 0U)
        return false;
    Slot& slot = slots_[handle.slot];
    if (!slot.active || slot.generation != handle.generation)
        return false;
    slot.active = false;
    --active_count_;
    return true;
}

bool BallisticProjectilePool::IsActive(const ProjectileHandle handle) const noexcept
{
    if (handle.slot >= slots_.size() || handle.generation == 0U)
        return false;
    const Slot& slot = slots_[handle.slot];
    return slot.active && slot.generation == handle.generation;
}

std::optional<Float3IR> BallisticProjectilePool::PositionOf(
    const ProjectileHandle handle) const noexcept
{
    if (!IsActive(handle))
        return std::nullopt;
    return slots_[handle.slot].position;
}

std::optional<Float3IR> BallisticProjectilePool::VelocityOf(
    const ProjectileHandle handle) const noexcept
{
    if (!IsActive(handle))
        return std::nullopt;
    return slots_[handle.slot].velocity;
}

void BallisticProjectilePool::Clear() noexcept
{
    for (Slot& slot : slots_)
        slot.active = false;
    active_count_ = 0U;
}

std::size_t BallisticProjectilePool::StepProjectiles(
    const float dt,
    const SpatialBvh* const bvh,
    const std::span<ProjectileEvent> out_events) noexcept
{
    return StepProjectilesImpl(dt, bvh, {}, out_events);
}

std::size_t BallisticProjectilePool::StepProjectiles(
    const float dt,
    const std::span<const CollisionTriangle> triangles,
    const std::span<ProjectileEvent> out_events) noexcept
{
    return StepProjectilesImpl(dt, nullptr, triangles, out_events);
}

std::size_t BallisticProjectilePool::StepProjectilesImpl(
    const float dt,
    const SpatialBvh* const bvh,
    const std::span<const CollisionTriangle> triangles,
    const std::span<ProjectileEvent> out_events) noexcept
{
    if (!std::isfinite(dt) || !(dt > 0.0F) || active_count_ == 0U)
        return 0U;

    std::size_t event_count = 0U;
    auto push_event = [&](const ProjectileEvent& ev) noexcept {
        if (event_count < out_events.size())
            out_events[event_count++] = ev;
    };

    for (std::size_t idx = 0U; idx < slots_.size(); ++idx)
    {
        Slot& slot = slots_[idx];
        if (!slot.active)
            continue;

        const ProjectileHandle handle{
            .slot = static_cast<std::uint16_t>(idx),
            .generation = slot.generation,
        };

        const double prev_age = static_cast<double>(slot.age_seconds);
        double remaining_dt = static_cast<double>(dt);
        bool fuse_triggers_this_step = false;
        bool lifetime_expires_this_step = false;
        const double time_to_lifetime =
            std::max(0.0, static_cast<double>(slot.max_lifetime_seconds) - prev_age);
        if (slot.fuse_seconds > 0.0F)
        {
            const double time_to_fuse =
                std::max(0.0, static_cast<double>(slot.fuse_seconds) - prev_age);
            if (time_to_fuse <= time_to_lifetime)
            {
                if (remaining_dt >= time_to_fuse)
                {
                    remaining_dt = time_to_fuse;
                    fuse_triggers_this_step = true;
                }
            }
            else if (remaining_dt >= time_to_lifetime)
            {
                remaining_dt = time_to_lifetime;
                lifetime_expires_this_step = true;
            }
        }
        else if (remaining_dt >= time_to_lifetime)
        {
            remaining_dt = time_to_lifetime;
            lifetime_expires_this_step = true;
        }

        Vec3D pos = ToD(slot.position);
        Vec3D vel = ToD(slot.velocity);
        const double gravity = static_cast<double>(slot.gravity);

        bool destroyed = false;
        std::uint32_t sub_iters = 0U;
        while (remaining_dt > 1.0e-9 && sub_iters < kMaxSubBouncesPerStep)
        {
            ++sub_iters;
            const Vec3D disp{
                vel.x * remaining_dt,
                vel.y * remaining_dt,
                vel.z * remaining_dt - 0.5 * gravity * remaining_dt * remaining_dt,
            };
            const Vec3D next_pos = Add(pos, disp);
            const Vec3D next_vel{vel.x, vel.y, vel.z - gravity * remaining_dt};

            const double dist_sq = LengthSq(disp);
            const double dist = std::isfinite(dist_sq)
                                    ? std::sqrt(dist_sq)
                                    : std::numeric_limits<double>::infinity();
            const float dist_f = static_cast<float>(dist);
            if (!IsFiniteVec3D(next_pos) || !IsFiniteVec3D(next_vel) ||
                !IsFiniteVec3(ToF(next_pos)) || !IsFiniteVec3(ToF(next_vel)) ||
                !std::isfinite(dist_f))
            {
                destroyed = true;
                slot.active = false;
                --active_count_;
                push_event(ProjectileEvent{
                    .kind = ProjectileEventKind::Expired,
                    .handle = handle,
                    .owner_id = slot.owner_id,
                    .position = ToF(pos),
                    .normal = Float3IR{0.0F, 0.0F, 0.0F},
                    .triangle_index = 0U,
                    .damage = 0.0F,
                    .splash_radius = 0.0F,
                });
                break;
            }

            if (dist_sq <= 1.0e-14)
            {
                pos = next_pos;
                vel = next_vel;
                remaining_dt = 0.0;
                break;
            }

            const Vec3D unit_dir = Scale(disp, 1.0 / dist);
            const auto hit = SweepRay(ToF(pos), ToF(unit_dir), dist_f, bvh, triangles);
            if (!hit.has_value())
            {
                pos = next_pos;
                vel = next_vel;
                remaining_dt = 0.0;
                break;
            }

            const double hit_dist = std::clamp(static_cast<double>(hit->distance), 0.0, dist);
            const double hit_frac = hit_dist / dist;
            const Vec3D hit_pos = Add(pos, Scale(unit_dir, hit_dist));
            const Vec3D hit_normal = ToD(hit->normal);

            if (slot.bounces_remaining > 0U)
            {
                --slot.bounces_remaining;
                const double elapsed_sub = remaining_dt * hit_frac;
                Vec3D vel_at_hit{vel.x, vel.y, vel.z - gravity * elapsed_sub};
                const double v_dot_n = Dot(vel_at_hit, hit_normal);
                if (v_dot_n < 0.0)
                {
                    const double factor = (1.0 + static_cast<double>(slot.restitution)) * v_dot_n;
                    vel_at_hit = Sub(vel_at_hit, Scale(hit_normal, factor));
                }
                const Vec3D bounced_pos = Add(hit_pos, Scale(hit_normal, kBouncePushOutEpsilon));
                if (!IsFiniteVec3(ToF(bounced_pos)) || !IsFiniteVec3(ToF(vel_at_hit)))
                {
                    destroyed = true;
                    slot.active = false;
                    --active_count_;
                    push_event(ProjectileEvent{
                        .kind = ProjectileEventKind::Expired,
                        .handle = handle,
                        .owner_id = slot.owner_id,
                        .position = ToF(pos),
                        .normal = Float3IR{0.0F, 0.0F, 0.0F},
                        .triangle_index = 0U,
                        .damage = 0.0F,
                        .splash_radius = 0.0F,
                    });
                    break;
                }
                pos = bounced_pos;
                vel = vel_at_hit;
                remaining_dt = remaining_dt * (1.0 - hit_frac);

                push_event(ProjectileEvent{
                    .kind = ProjectileEventKind::Bounce,
                    .handle = handle,
                    .owner_id = slot.owner_id,
                    .position = ToF(hit_pos),
                    .normal = hit->normal,
                    .triangle_index = hit->triangle_index,
                    .damage = 0.0F,
                    .splash_radius = 0.0F,
                });
            }
            else
            {
                pos = hit_pos;
                destroyed = true;
                slot.active = false;
                --active_count_;
                push_event(ProjectileEvent{
                    .kind = ProjectileEventKind::Impact,
                    .handle = handle,
                    .owner_id = slot.owner_id,
                    .position = ToF(hit_pos),
                    .normal = hit->normal,
                    .triangle_index = hit->triangle_index,
                    .damage = slot.damage,
                    .splash_radius = slot.splash_radius,
                });
                break;
            }
        }

        if (destroyed)
            continue;

        slot.position = ToF(pos);
        slot.velocity = ToF(vel);
        slot.age_seconds = static_cast<float>(prev_age + static_cast<double>(dt));

        if (fuse_triggers_this_step ||
            (slot.fuse_seconds > 0.0F && slot.age_seconds >= slot.fuse_seconds))
        {
            slot.active = false;
            --active_count_;
            push_event(ProjectileEvent{
                .kind = ProjectileEventKind::Detonated,
                .handle = handle,
                .owner_id = slot.owner_id,
                .position = slot.position,
                .normal = Float3IR{0.0F, 0.0F, 1.0F},
                .triangle_index = 0U,
                .damage = slot.damage,
                .splash_radius = slot.splash_radius,
            });
        }
        else if (lifetime_expires_this_step || slot.age_seconds >= slot.max_lifetime_seconds)
        {
            slot.active = false;
            --active_count_;
            push_event(ProjectileEvent{
                .kind = ProjectileEventKind::Expired,
                .handle = handle,
                .owner_id = slot.owner_id,
                .position = slot.position,
                .normal = Float3IR{0.0F, 0.0F, 0.0F},
                .triangle_index = 0U,
                .damage = 0.0F,
                .splash_radius = 0.0F,
            });
        }
    }

    return event_count;
}

std::size_t QuerySplashRadius(
    const Float3IR& center,
    const float radius,
    const std::span<const Float3IR> target_positions,
    const SpatialBvh* const occluder_bvh,
    const std::span<SplashHit> out_hits) noexcept
{
    if (!IsFiniteVec3(center) || !std::isfinite(radius) || !(radius > 0.0F) ||
        target_positions.empty() || out_hits.empty())
    {
        return 0U;
    }

    const Vec3D origin_d = ToD(center);
    const double radius_d = static_cast<double>(radius);
    const double radius_sq = radius_d * radius_d;

    std::size_t count = 0U;
    for (std::size_t idx = 0U; idx < target_positions.size(); ++idx)
    {
        const Float3IR& target = target_positions[idx];
        if (!IsFiniteVec3(target))
            continue;

        const Vec3D delta = Sub(ToD(target), origin_d);
        const double dist_sq = LengthSq(delta);
        if (!std::isfinite(dist_sq) || dist_sq > radius_sq)
            continue;

        const double dist = std::sqrt(dist_sq);
        if (occluder_bvh != nullptr && dist > 1.0e-3)
        {
            const Vec3D unit_dir = Scale(delta, 1.0 / dist);
            const float check_dist = static_cast<float>(std::max(0.0, dist - 1.0e-3));
            if (occluder_bvh->Raycast(center, ToF(unit_dir), check_dist).has_value())
                continue;
        }

        const float scale = static_cast<float>(std::clamp(1.0 - (dist / radius_d), 0.0, 1.0));
        const SplashHit candidate{
            .target_index = static_cast<std::uint32_t>(idx),
            .distance = static_cast<float>(dist),
            .damage_scale = scale,
        };

        // Insertion-sort in-place into caller's fixed buffer (zero heap allocations).
        auto is_better = [](const SplashHit& a, const SplashHit& b) noexcept {
            if (a.distance != b.distance)
                return a.distance < b.distance;
            return a.target_index < b.target_index;
        };

        if (count < out_hits.size())
        {
            std::size_t insert_pos = count;
            while (insert_pos > 0U && is_better(candidate, out_hits[insert_pos - 1U]))
            {
                out_hits[insert_pos] = out_hits[insert_pos - 1U];
                --insert_pos;
            }
            out_hits[insert_pos] = candidate;
            ++count;
        }
        else if (is_better(candidate, out_hits[count - 1U]))
        {
            std::size_t insert_pos = count - 1U;
            while (insert_pos > 0U && is_better(candidate, out_hits[insert_pos - 1U]))
            {
                out_hits[insert_pos] = out_hits[insert_pos - 1U];
                --insert_pos;
            }
            out_hits[insert_pos] = candidate;
        }
    }

    return count;
}
} // namespace omega::gameplay
