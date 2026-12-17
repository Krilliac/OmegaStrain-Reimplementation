#pragma once

#include "omega/asset/geometry_ir.h"
#include "omega/gameplay/character_controller.h"
#include "omega/gameplay/spatial_bvh.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace omega::gameplay
{
// M4/M5 Project-Owned Tactical Stealth Audio, Directional Cover Snapping, and
// Zero-Heap Ballistic / Throwable Projectile Simulation.
//
// Pure value/fixed-buffer simulation primitives using project-chosen constants.
// Asserts no retail AI hearing radii, cover tables, weapon ballistics, or damage
// parity. Strictly platform-neutral, stdlib-only, and allocation-free on step.

// ============================================================================
// AUDITORY STEALTH DETECTION
// ============================================================================
enum class StealthNoiseKind : std::uint8_t
{
    Footstep = 0U,
    Sprint,
    UnsuppressedShot,
    SuppressedShot,
    Impact,
    Distraction,
};

[[nodiscard]] constexpr bool IsValidStealthNoiseKind(const StealthNoiseKind kind) noexcept
{
    switch (kind)
    {
    case StealthNoiseKind::Footstep:
    case StealthNoiseKind::Sprint:
    case StealthNoiseKind::UnsuppressedShot:
    case StealthNoiseKind::SuppressedShot:
    case StealthNoiseKind::Impact:
    case StealthNoiseKind::Distraction:
        return true;
    }
    return false;
}

[[nodiscard]] constexpr float DefaultNoiseRadius(const StealthNoiseKind kind) noexcept
{
    switch (kind)
    {
    case StealthNoiseKind::Footstep:
        return 6.0F;
    case StealthNoiseKind::Sprint:
        return 14.0F;
    case StealthNoiseKind::UnsuppressedShot:
        return 36.0F;
    case StealthNoiseKind::SuppressedShot:
        return 10.0F;
    case StealthNoiseKind::Impact:
        return 12.0F;
    case StealthNoiseKind::Distraction:
        return 16.0F;
    }
    return 0.0F;
}

[[nodiscard]] constexpr float DefaultNoiseBaseLoudness(const StealthNoiseKind kind) noexcept
{
    switch (kind)
    {
    case StealthNoiseKind::Footstep:
        return 0.45F;
    case StealthNoiseKind::Sprint:
        return 0.80F;
    case StealthNoiseKind::UnsuppressedShot:
        return 1.00F;
    case StealthNoiseKind::SuppressedShot:
        return 0.55F;
    case StealthNoiseKind::Impact:
        return 0.70F;
    case StealthNoiseKind::Distraction:
        return 0.85F;
    }
    return 0.0F;
}

struct StealthNoiseEvent final
{
    StealthNoiseKind kind = StealthNoiseKind::Footstep;
    asset::Float3IR position{};
    float radius = DefaultNoiseRadius(StealthNoiseKind::Footstep);
    float intensity_scale = 1.0F;

    [[nodiscard]] friend constexpr bool operator==(
        const StealthNoiseEvent&, const StealthNoiseEvent&) noexcept = default;
};

struct StealthNoiseParams final
{
    float investigation_threshold = 0.25F;
    float falloff_exponent = 1.5F;

    [[nodiscard]] friend constexpr bool operator==(
        const StealthNoiseParams&, const StealthNoiseParams&) noexcept = default;
};

struct NoiseStimulusResult final
{
    float intensity = 0.0F;
    bool triggers_investigation = false;
    float distance = 0.0F;

    [[nodiscard]] friend constexpr bool operator==(
        const NoiseStimulusResult&, const NoiseStimulusResult&) noexcept = default;
};

// [any thread; reentrant; zero-alloc] Evaluates how strongly a listener at
// `listener_pos` perceives `event`, attenuated by `occlusion_attenuation` in
// [0, 1]. Any non-finite, out-of-range, or invalid-enum input fails closed to
// {0, false, 0}.
[[nodiscard]] NoiseStimulusResult EvaluateNoiseStimulus(
    const asset::Float3IR& listener_pos,
    const StealthNoiseEvent& event,
    float occlusion_attenuation = 1.0F,
    const StealthNoiseParams& params = {}) noexcept;

// ============================================================================
// TACTICAL COVER SNAPPING & DIRECTIONAL OCCLUSION
// ============================================================================
enum class CoverHeight : std::uint8_t
{
    LowCover = 0U,
    HighCover = 1U,
};

[[nodiscard]] constexpr bool IsValidCoverHeight(const CoverHeight height) noexcept
{
    switch (height)
    {
    case CoverHeight::LowCover:
    case CoverHeight::HighCover:
        return true;
    }
    return false;
}

// A finite horizontal cover wall segment. `outward_normal` points outward from
// the cover wall toward the protected actor side (where an actor snaps to take
// cover). Fire arriving from the opposite side (`dot(shooter - P, normal) < 0`)
// is blocked when the fire ray intersects the finite segment span and height.
struct CoverSegment final
{
    std::uint32_t id = 0U;
    asset::Float3IR start{};
    asset::Float3IR end{};
    asset::Float3IR outward_normal{};
    CoverHeight height = CoverHeight::LowCover;

    [[nodiscard]] friend constexpr bool operator==(
        const CoverSegment&, const CoverSegment&) noexcept = default;
};

struct CoverSnapResult final
{
    std::uint32_t segment_index = 0U;
    std::uint32_t segment_id = 0U;
    asset::Float3IR snap_position{};
    asset::Float3IR cover_normal{};
    CoverHeight height = CoverHeight::LowCover;
    float distance_to_cover = 0.0F;

    [[nodiscard]] friend constexpr bool operator==(
        const CoverSnapResult&, const CoverSnapResult&) noexcept = default;
};

// [any thread; reentrant; zero-alloc] Finds the nearest valid cover segment
// whose protected front side (`dot(actor - closest, normal) >= 0`) lies within
// `max_snap_distance`. Deterministic tie-breaking prefers smaller distance then
// lower segment index.
[[nodiscard]] std::optional<CoverSnapResult> EvaluateCoverSnap(
    const asset::Float3IR& actor_pos,
    float actor_radius,
    std::span<const CoverSegment> segments,
    float max_snap_distance) noexcept;

// [any thread; reentrant; zero-alloc] Computes whether directional fire from
// `shooter_pos` to `target_pos` is blocked by `cover` given `target_crouched`.
// LowCover requires `target_crouched == true`; HighCover protects both standing
// and crouched targets. Flanking shooters (on the same side or outside the
// cover segment's horizontal span) are NOT blocked.
[[nodiscard]] bool IsFireBlockedByCover(
    const asset::Float3IR& shooter_pos,
    const asset::Float3IR& target_pos,
    const CoverSegment& cover,
    bool target_crouched) noexcept;

// ============================================================================
// ZERO-HEAP BALLISTIC & THROWABLE PROJECTILE POOL
// ============================================================================
inline constexpr std::size_t kMaxBallisticProjectiles = 64U;
inline constexpr std::uint8_t kMaxProjectileBouncesLimit = 16U;

enum class ProjectileKind : std::uint8_t
{
    Linear = 0U,
    ArcingThrowable = 1U,
};

[[nodiscard]] constexpr bool IsValidProjectileKind(const ProjectileKind kind) noexcept
{
    switch (kind)
    {
    case ProjectileKind::Linear:
    case ProjectileKind::ArcingThrowable:
        return true;
    }
    return false;
}

enum class ProjectileEventKind : std::uint8_t
{
    Impact = 0U,
    Bounce,
    Detonated,
    Expired,
};

struct ProjectileHandle final
{
    std::uint16_t slot = 0U;
    std::uint16_t generation = 0U;

    [[nodiscard]] friend constexpr bool operator==(
        const ProjectileHandle&, const ProjectileHandle&) noexcept = default;
};

struct ProjectileDesc final
{
    ProjectileKind kind = ProjectileKind::Linear;
    asset::Float3IR position{};
    asset::Float3IR velocity{};
    float gravity = 9.81F;
    float max_lifetime_seconds = 3.0F;
    float fuse_seconds = 0.0F;
    float restitution = 0.45F;
    std::uint8_t max_bounces = 0U;
    float splash_radius = 0.0F;
    float damage = 10.0F;
    std::uint32_t owner_id = 0U;
};

struct ProjectileEvent final
{
    ProjectileEventKind kind = ProjectileEventKind::Impact;
    ProjectileHandle handle{};
    std::uint32_t owner_id = 0U;
    asset::Float3IR position{};
    asset::Float3IR normal{};
    std::uint32_t triangle_index = 0U;
    float damage = 0.0F;
    float splash_radius = 0.0F;

    [[nodiscard]] friend constexpr bool operator==(
        const ProjectileEvent&, const ProjectileEvent&) noexcept = default;
};

struct SplashHit final
{
    std::uint32_t target_index = 0U;
    float distance = 0.0F;
    float damage_scale = 0.0F;

    [[nodiscard]] friend constexpr bool operator==(
        const SplashHit&, const SplashHit&) noexcept = default;
};

class BallisticProjectilePool final
{
public:
    BallisticProjectilePool() noexcept = default;

    // [simulation thread; zero-alloc] Spawns a projectile in the first free slot.
    // Returns nullopt if pool is full or `desc` contains invalid/non-finite fields.
    [[nodiscard]] std::optional<ProjectileHandle> Spawn(const ProjectileDesc& desc) noexcept;

    // [simulation thread; zero-alloc] Deactivates an active projectile handle.
    bool Despawn(ProjectileHandle handle) noexcept;

    [[nodiscard]] bool IsActive(ProjectileHandle handle) const noexcept;
    [[nodiscard]] std::optional<asset::Float3IR> PositionOf(ProjectileHandle handle) const noexcept;
    [[nodiscard]] std::optional<asset::Float3IR> VelocityOf(ProjectileHandle handle) const noexcept;
    [[nodiscard]] std::size_t ActiveCount() const noexcept { return active_count_; }
    void Clear() noexcept;

    // [simulation thread; zero-alloc] Advances all active projectiles by `dt`
    // using swept continuous raycast collision against `bvh` (nullable for open
    // air) and writes resulting events into caller-supplied `out_events`.
    std::size_t StepProjectiles(
        float dt,
        const SpatialBvh* bvh,
        std::span<ProjectileEvent> out_events) noexcept;

    // [simulation thread; zero-alloc] Overload sweeping directly against raw
    // collision triangles without building a BVH.
    std::size_t StepProjectiles(
        float dt,
        std::span<const CollisionTriangle> triangles,
        std::span<ProjectileEvent> out_events) noexcept;

private:
    struct Slot final
    {
        bool active = false;
        std::uint16_t generation = 0U;
        ProjectileKind kind = ProjectileKind::Linear;
        asset::Float3IR position{};
        asset::Float3IR velocity{};
        float gravity = 0.0F;
        float age_seconds = 0.0F;
        float max_lifetime_seconds = 0.0F;
        float fuse_seconds = 0.0F;
        float restitution = 0.0F;
        std::uint8_t bounces_remaining = 0U;
        float splash_radius = 0.0F;
        float damage = 0.0F;
        std::uint32_t owner_id = 0U;
    };

    std::size_t StepProjectilesImpl(
        float dt,
        const SpatialBvh* bvh,
        std::span<const CollisionTriangle> triangles,
        std::span<ProjectileEvent> out_events) noexcept;

    std::array<Slot, kMaxBallisticProjectiles> slots_{};
    std::size_t active_count_ = 0U;
};

// [any thread; reentrant; zero-alloc] Evaluates splash damage falloff against
// `target_positions` within `radius` of `center`, optionally shielded by
// `occluder_bvh` line-of-sight checks. Writes up to `out_hits.size()` hits
// sorted deterministically by (distance, target_index).
[[nodiscard]] std::size_t QuerySplashRadius(
    const asset::Float3IR& center,
    float radius,
    std::span<const asset::Float3IR> target_positions,
    const SpatialBvh* occluder_bvh,
    std::span<SplashHit> out_hits) noexcept;
} // namespace omega::gameplay
