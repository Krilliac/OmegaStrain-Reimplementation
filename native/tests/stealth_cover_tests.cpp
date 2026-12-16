#include "omega/gameplay/spatial_bvh.h"
#include "omega/gameplay/stealth_cover.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <string_view>
#include <vector>

namespace
{
std::atomic<bool> g_forbid_heap_allocations{false};
std::atomic<std::uint64_t> g_trapped_allocations{0U};
} // namespace

void* operator new(const std::size_t size)
{
    if (g_forbid_heap_allocations.load(std::memory_order_relaxed))
        g_trapped_allocations.fetch_add(1U, std::memory_order_relaxed);
    void* ptr = std::malloc(size == 0U ? 1U : size);
    if (ptr == nullptr)
        throw std::bad_alloc();
    return ptr;
}

void operator delete(void* ptr) noexcept
{
    std::free(ptr);
}

void operator delete(void* ptr, std::size_t) noexcept
{
    std::free(ptr);
}

namespace
{
using omega::asset::Float3IR;
using namespace omega::gameplay;

int g_failures = 0;

void Expect(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

struct ScopedNoHeapAllocations final
{
    ScopedNoHeapAllocations() noexcept
    {
        g_trapped_allocations.store(0U, std::memory_order_relaxed);
        g_forbid_heap_allocations.store(true, std::memory_order_relaxed);
    }
    ~ScopedNoHeapAllocations() noexcept
    {
        g_forbid_heap_allocations.store(false, std::memory_order_relaxed);
    }
    [[nodiscard]] std::uint64_t Count() const noexcept
    {
        return g_trapped_allocations.load(std::memory_order_relaxed);
    }
};

[[nodiscard]] std::vector<CollisionTriangle> MakeQuadWall(
    const Float3IR& v0, const Float3IR& v1, const Float3IR& v2, const Float3IR& v3)
{
    return {
        CollisionTriangle{.a = v0, .b = v1, .c = v2},
        CollisionTriangle{.a = v0, .b = v2, .c = v3},
    };
}

void TestAuditoryStealthDetection()
{
    const Float3IR listener{0.0F, 0.0F, 0.0F};

    // Unsuppressed vs suppressed shot at 8m
    const StealthNoiseEvent unsuppressed{
        .kind = StealthNoiseKind::UnsuppressedShot,
        .position = Float3IR{8.0F, 0.0F, 0.0F},
        .radius = DefaultNoiseRadius(StealthNoiseKind::UnsuppressedShot),
    };
    const StealthNoiseEvent suppressed{
        .kind = StealthNoiseKind::SuppressedShot,
        .position = Float3IR{8.0F, 0.0F, 0.0F},
        .radius = DefaultNoiseRadius(StealthNoiseKind::SuppressedShot),
    };
    const auto r_unsup = EvaluateNoiseStimulus(listener, unsuppressed, 1.0F);
    const auto r_sup = EvaluateNoiseStimulus(listener, suppressed, 1.0F);
    Expect(r_unsup.triggers_investigation && r_unsup.intensity > r_sup.intensity,
           "Unsuppressed shot is louder and triggers investigation at 8m");
    Expect(!r_sup.triggers_investigation && r_sup.intensity > 0.0F && r_sup.intensity < 0.25F,
           "Suppressed shot at 8m (of 10m radius) falls below investigation threshold");

    // Wall occlusion attenuates hearing cleanly
    const auto r_occluded = EvaluateNoiseStimulus(listener, unsuppressed, 0.2F);
    Expect(r_occluded.intensity < r_unsup.intensity && !r_occluded.triggers_investigation,
           "Wall occlusion attenuation suppresses investigation trigger");

    // Beyond radius yields zero intensity
    const StealthNoiseEvent far_step{
        .kind = StealthNoiseKind::Footstep,
        .position = Float3IR{20.0F, 0.0F, 0.0F},
        .radius = DefaultNoiseRadius(StealthNoiseKind::Footstep),
    };
    const auto r_far = EvaluateNoiseStimulus(listener, far_step, 1.0F);
    Expect(r_far.intensity == 0.0F && !r_far.triggers_investigation,
           "Noise outside radius produces zero stimulus");

    // Distraction at close range triggers investigation
    const StealthNoiseEvent distract{
        .kind = StealthNoiseKind::Distraction,
        .position = Float3IR{2.0F, 0.0F, 0.0F},
        .radius = DefaultNoiseRadius(StealthNoiseKind::Distraction),
    };
    const auto r_distract = EvaluateNoiseStimulus(listener, distract, 1.0F);
    Expect(r_distract.triggers_investigation && r_distract.intensity > 0.5F &&
               r_distract.intensity <= 1.0F,
           "Close distraction triggers investigation with intensity clamped in [0, 1]");

    // NaN / negative / invalid enum fail closed
    StealthNoiseEvent bad = unsuppressed;
    bad.position.x = std::numeric_limits<float>::quiet_NaN();
    Expect(EvaluateNoiseStimulus(listener, bad).intensity == 0.0F,
           "NaN noise position fails closed");
    Expect(EvaluateNoiseStimulus(listener, unsuppressed, -0.1F).intensity == 0.0F,
           "Negative occlusion fails closed");
    Expect(EvaluateNoiseStimulus(listener, unsuppressed, 1.5F).intensity == 0.0F,
           "Occlusion > 1.0 fails closed");
    StealthNoiseEvent bad_kind = unsuppressed;
    bad_kind.kind = static_cast<StealthNoiseKind>(99U);
    Expect(EvaluateNoiseStimulus(listener, bad_kind).intensity == 0.0F,
           "Invalid StealthNoiseKind fails closed");
}

void TestCoverSnappingAndDirectionalOcclusion()
{
    // Low cover wall along X in [-2, 2], Y = 0, Z = 0; protected actor side is +Y.
    const CoverSegment low_wall{
        .id = 10U,
        .start = Float3IR{-2.0F, 0.0F, 0.0F},
        .end = Float3IR{2.0F, 0.0F, 0.0F},
        .outward_normal = Float3IR{0.0F, 1.0F, 0.0F},
        .height = CoverHeight::LowCover,
    };
    // High cover wall along Y in [-2, 2], X = 4, Z = 0; protected actor side is -X.
    const CoverSegment high_wall{
        .id = 20U,
        .start = Float3IR{4.0F, -2.0F, 0.0F},
        .end = Float3IR{4.0F, 2.0F, 0.0F},
        .outward_normal = Float3IR{-1.0F, 0.0F, 0.0F},
        .height = CoverHeight::HighCover,
    };
    const std::array<CoverSegment, 2U> segments = {low_wall, high_wall};

    // Snap on protected (+Y) side of low_wall
    const auto snap1 = EvaluateCoverSnap(Float3IR{0.5F, 0.9F, 0.0F}, 0.4F, segments, 1.5F);
    Expect(snap1.has_value() && snap1->segment_id == 10U && snap1->height == CoverHeight::LowCover,
           "Actor snaps to nearest low cover segment");
    if (snap1.has_value())
    {
        Expect(std::fabs(snap1->snap_position.x - 0.5F) < 1e-4F &&
                   std::fabs(snap1->snap_position.y - 0.4F) < 1e-4F,
               "Snap position offsets along cover outward normal by actor_radius");
    }

    // Actor on exposed (-Y) side of low_wall must NOT snap to it
    const auto snap_back = EvaluateCoverSnap(Float3IR{0.0F, -0.8F, 0.0F}, 0.4F, std::span{&low_wall, 1U}, 1.5F);
    Expect(!snap_back.has_value(), "Actor on wrong side of cover normal cannot snap");

    // Actor too far away fails to snap
    const auto snap_far = EvaluateCoverSnap(Float3IR{0.0F, 5.0F, 0.0F}, 0.4F, segments, 1.5F);
    Expect(!snap_far.has_value(), "Actor beyond max_snap_distance does not snap");

    // Directional fire blocking:
    // Shooter at (0, -6, 0.9) firing at target crouched behind low_wall at (0, 0.5, 0.8) -> BLOCKED
    Expect(IsFireBlockedByCover(Float3IR{0.0F, -6.0F, 0.9F}, Float3IR{0.0F, 0.5F, 0.8F},
                                low_wall, true),
           "Crouched target behind low cover is protected from frontal fire");

    // Same frontal fire when target is standing -> NOT BLOCKED by LowCover
    Expect(!IsFireBlockedByCover(Float3IR{0.0F, -6.0F, 0.9F}, Float3IR{0.0F, 0.5F, 0.8F},
                                 low_wall, false),
           "Standing target is exposed over LowCover");

    // Flanking shooter on protected side (+Y) -> NOT BLOCKED even if crouched
    Expect(!IsFireBlockedByCover(Float3IR{0.0F, 4.0F, 0.9F}, Float3IR{0.0F, 0.5F, 0.8F},
                                 low_wall, true),
           "Flanking shooter on same side as target bypasses cover");

    // Flanking shooter wide to the side (outside segment span [-2, 2]) -> NOT BLOCKED
    Expect(!IsFireBlockedByCover(Float3IR{8.0F, -1.0F, 0.9F}, Float3IR{0.0F, 0.5F, 0.8F},
                                 low_wall, true),
           "Side-flanking shooter outside finite cover segment width bypasses cover");

    // HighCover protects BOTH standing and crouched targets from frontal fire
    Expect(IsFireBlockedByCover(Float3IR{8.0F, 0.0F, 1.6F}, Float3IR{3.5F, 0.0F, 1.6F},
                                high_wall, false),
           "Standing target behind HighCover is protected from frontal fire");
    Expect(IsFireBlockedByCover(Float3IR{8.0F, 0.0F, 0.8F}, Float3IR{3.5F, 0.0F, 0.8F},
                                high_wall, true),
           "Crouched target behind HighCover is protected from frontal fire");

    // Invalid enum / NaN fail closed
    CoverSegment bad_cov = high_wall;
    bad_cov.height = static_cast<CoverHeight>(7U);
    Expect(!IsFireBlockedByCover(Float3IR{8.0F, 0.0F, 1.0F}, Float3IR{3.5F, 0.0F, 1.0F},
                                 bad_cov, true),
           "Invalid CoverHeight fails closed");
}

void TestBallisticsBvhImpactBounceFuseSplashAndZeroHeap()
{
    // Build a BVH with:
    // 1. A vertical wall at X = 5 (Y in [-5, 5], Z in [0, 5])
    // 2. A flat floor at Z = 0 (X in [-10, 10], Y in [-10, 10])
    std::vector<CollisionTriangle> world;
    const auto wall = MakeQuadWall(Float3IR{5.0F, -5.0F, 0.0F}, Float3IR{5.0F, 5.0F, 0.0F},
                                   Float3IR{5.0F, 5.0F, 5.0F}, Float3IR{5.0F, -5.0F, 5.0F});
    const auto floor = MakeQuadWall(Float3IR{-10.0F, -10.0F, 0.0F}, Float3IR{10.0F, -10.0F, 0.0F},
                                    Float3IR{10.0F, 10.0F, 0.0F}, Float3IR{-10.0F, 10.0F, 0.0F});
    world.insert(world.end(), wall.begin(), wall.end());
    world.insert(world.end(), floor.begin(), floor.end());

    const auto bvh_res = BuildSpatialBvh(world);
    Expect(bvh_res.has_value(), "BuildSpatialBvh succeeds for test world");
    if (!bvh_res.has_value())
        return;
    const SpatialBvh& bvh = *bvh_res;

    BallisticProjectilePool pool;
    std::array<ProjectileEvent, 64U> events{};
    std::array<SplashHit, 8U> splash_hits{};

    // --- Prove ZERO heap allocations across Spawn, StepProjectiles, QuerySplashRadius ---
    {
        ScopedNoHeapAllocations no_heap;

        // 1. High-speed linear bullet hitting wall at X=5 in a single swept step
        const auto bullet = pool.Spawn(ProjectileDesc{
            .kind = ProjectileKind::Linear,
            .position = Float3IR{0.0F, 0.0F, 1.5F},
            .velocity = Float3IR{100.0F, 0.0F, 0.0F},
            .max_lifetime_seconds = 2.0F,
            .max_bounces = 0U,
            .damage = 25.0F,
            .owner_id = 7U,
        });
        Expect(bullet.has_value() && pool.IsActive(*bullet), "Linear bullet spawned");

        const std::size_t n1 = pool.StepProjectiles(0.1F, &bvh, events);
        Expect(n1 == 1U && events[0].kind == ProjectileEventKind::Impact &&
                   events[0].handle == *bullet && events[0].owner_id == 7U &&
                   std::fabs(events[0].position.x - 5.0F) < 1e-3F &&
                   events[0].normal.x < -0.99F && events[0].damage == 25.0F,
               "Swept linear bullet impacts X=5 wall with outward -X normal");
        Expect(!pool.IsActive(*bullet) && pool.ActiveCount() == 0U,
               "Impacted bullet deactivated cleanly");

        // 2. Bouncing throwable grenade: bounces off wall at X=5, falls, bounces off floor, then fuse detonates!
        const auto grenade = pool.Spawn(ProjectileDesc{
            .kind = ProjectileKind::ArcingThrowable,
            .position = Float3IR{2.0F, 0.0F, 2.0F},
            .velocity = Float3IR{10.0F, 0.0F, 0.0F},
            .gravity = 9.81F,
            .max_lifetime_seconds = 5.0F,
            .fuse_seconds = 1.0F,
            .restitution = 0.6F,
            .max_bounces = 4U,
            .splash_radius = 4.0F,
            .damage = 80.0F,
            .owner_id = 3U,
        });
        Expect(grenade.has_value(), "Arcing throwable spawned");

        bool saw_bounce = false;
        bool saw_detonation = false;
        Float3IR det_pos{};
        for (int step = 0; step < 30; ++step)
        {
            const std::size_t n = pool.StepProjectiles(0.05F, &bvh, events);
            for (std::size_t i = 0U; i < n; ++i)
            {
                if (events[i].kind == ProjectileEventKind::Bounce)
                    saw_bounce = true;
                else if (events[i].kind == ProjectileEventKind::Detonated)
                {
                    saw_detonation = true;
                    det_pos = events[i].position;
                }
            }
        }
        Expect(saw_bounce, "Throwable bounced off BVH geometry");
        Expect(saw_detonation && det_pos.x < 5.0F && det_pos.z >= -0.01F,
               "Throwable fuse detonated on bounce side above floor");
        Expect(!pool.IsActive(*grenade), "Detonated throwable deactivated");

        // 3. Splash radius query with BVH wall occlusion:
        // Detonation at (3.5, 0, 0.5), radius 4.0:
        // Target 0: (4.0, 0, 0.5) -> dist 0.5, clear LOS -> HIT
        // Target 1: (6.0, 0, 0.5) -> dist 2.5, behind X=5 wall -> OCCLUDED (shielded!)
        // Target 2: (1.5, 0, 0.5) -> dist 2.0, clear LOS -> HIT
        // Target 3: (-4.0, 0, 0.5) -> dist 7.5, out of radius -> MISS
        const std::array<Float3IR, 4U> targets = {
            Float3IR{4.0F, 0.0F, 0.5F},
            Float3IR{6.0F, 0.0F, 0.5F},
            Float3IR{1.5F, 0.0F, 0.5F},
            Float3IR{-4.0F, 0.0F, 0.5F},
        };
        const std::size_t hits =
            QuerySplashRadius(Float3IR{3.5F, 0.0F, 0.5F}, 4.0F, targets, &bvh, splash_hits);
        Expect(hits == 2U, "Splash query returns 2 unoccluded in-radius targets");
        if (hits == 2U)
        {
            Expect(splash_hits[0].target_index == 0U && splash_hits[1].target_index == 2U,
                   "Splash hits sorted by ascending distance");
            Expect(splash_hits[0].damage_scale > splash_hits[1].damage_scale &&
                       splash_hits[0].damage_scale <= 1.0F && splash_hits[1].damage_scale > 0.0F,
                   "Splash damage scales monotonically with distance");
        }

        // 4. Raw-triangle overload (without BVH) also runs zero-alloc and hits wall
        const auto raw_bullet = pool.Spawn(ProjectileDesc{
            .kind = ProjectileKind::Linear,
            .position = Float3IR{0.0F, 1.0F, 1.5F},
            .velocity = Float3IR{100.0F, 0.0F, 0.0F},
            .max_lifetime_seconds = 1.0F,
        });
        Expect(raw_bullet.has_value(), "Raw-triangle test bullet spawned");
        const std::size_t n_raw = pool.StepProjectiles(0.1F, std::span<const CollisionTriangle>(world), events);
        Expect(n_raw == 1U && events[0].kind == ProjectileEventKind::Impact &&
                   std::fabs(events[0].position.x - 5.0F) < 1e-3F,
               "Raw-triangle swept collision hits X=5 wall");

        // 5. Pool exhaustion & generation-tagged handle reuse safety
        std::array<ProjectileHandle, kMaxBallisticProjectiles> handles{};
        for (std::size_t i = 0U; i < kMaxBallisticProjectiles; ++i)
        {
            const auto h = pool.Spawn(ProjectileDesc{
                .kind = ProjectileKind::Linear,
                .position = Float3IR{-2.0F, 0.0F, 2.0F},
                .velocity = Float3IR{-1.0F, 0.0F, 0.0F},
                .max_lifetime_seconds = 1.0F,
            });
            Expect(h.has_value(), "Spawn succeeds up to kMaxBallisticProjectiles");
            if (h.has_value())
                handles[i] = *h;
        }
        Expect(pool.ActiveCount() == kMaxBallisticProjectiles, "Pool reports full 64 active");
        const auto overflow = pool.Spawn(ProjectileDesc{
            .kind = ProjectileKind::Linear,
            .position = Float3IR{0.0F, 0.0F, 2.0F},
            .velocity = Float3IR{1.0F, 0.0F, 0.0F},
            .max_lifetime_seconds = 1.0F,
        });
        Expect(!overflow.has_value(), "Pool rejects 65th projectile cleanly");

        const ProjectileHandle old_h0 = handles[0];
        Expect(pool.Despawn(old_h0), "Despawn slot 0 succeeds");
        Expect(!pool.Despawn(old_h0), "Double-despawn stale handle fails");
        const auto reused = pool.Spawn(ProjectileDesc{
            .kind = ProjectileKind::Linear,
            .position = Float3IR{-2.0F, 0.0F, 2.0F},
            .velocity = Float3IR{-1.0F, 0.0F, 0.0F},
            .max_lifetime_seconds = 0.25F,
        });
        Expect(reused.has_value() && reused->slot == old_h0.slot &&
                   reused->generation != old_h0.generation,
               "Reused slot increments generation");
        Expect(!pool.IsActive(old_h0) && pool.IsActive(*reused),
               "Old stale handle stays inactive while new generation handle is active");

        // Lifetime expiration test
        const std::size_t n_exp = pool.StepProjectiles(0.5F, nullptr, events);
        Expect(n_exp >= 1U && !pool.IsActive(*reused), "Short-lived projectile expires cleanly");
        pool.Clear();
        Expect(pool.ActiveCount() == 0U, "Clear resets pool to 0 active");

        // 6. Lifetime clamping prevents oversized dt from impacting beyond max_lifetime range
        const auto short_range = pool.Spawn(ProjectileDesc{
            .kind = ProjectileKind::Linear,
            .position = Float3IR{0.0F, 0.0F, 1.5F},
            .velocity = Float3IR{100.0F, 0.0F, 0.0F},
            .max_lifetime_seconds = 0.01F,
        });
        Expect(short_range.has_value(), "Short-lifetime projectile spawned");
        const std::size_t n_short = pool.StepProjectiles(10.0F, &bvh, events);
        Expect(n_short == 1U && events[0].kind == ProjectileEventKind::Expired &&
                   events[0].position.x <= 1.01F && !pool.IsActive(*short_range),
               "Oversized dt clamps motion to max_lifetime_seconds and expires before wall at x=5");

        // 7. Huge velocity causing float overflow (finite in double, +inf in float) expires cleanly
        const auto overflow_vel = pool.Spawn(ProjectileDesc{
            .kind = ProjectileKind::Linear,
            .position = Float3IR{0.0F, 0.0F, 1.5F},
            .velocity = Float3IR{1.0e38F, 0.0F, 0.0F},
            .max_lifetime_seconds = 1000.0F,
        });
        Expect(overflow_vel.has_value(), "Huge-velocity projectile spawned");
        const std::size_t n_ovf = pool.StepProjectiles(100.0F, &bvh, events);
        Expect(n_ovf == 1U && events[0].kind == ProjectileEventKind::Expired &&
                   std::isfinite(events[0].position.x) && !pool.IsActive(*overflow_vel),
               "Float-overflowing displacement expires cleanly without storing +/-inf or tunneling");

        Expect(no_heap.Count() == 0U,
               "ZERO heap allocations occurred during Spawn, StepProjectiles, and QuerySplashRadius");
    }

    // Invalid Spawn descriptor checks (NaN velocity, zero linear velocity, invalid enum)
    Expect(!pool.Spawn(ProjectileDesc{
               .kind = ProjectileKind::Linear,
               .position = Float3IR{0.0F, 0.0F, 0.0F},
               .velocity = Float3IR{0.0F, 0.0F, 0.0F},
           }).has_value(),
           "Linear projectile with zero velocity rejected");
    Expect(!pool.Spawn(ProjectileDesc{
               .kind = ProjectileKind::ArcingThrowable,
               .position = Float3IR{std::numeric_limits<float>::quiet_NaN(), 0.0F, 0.0F},
               .velocity = Float3IR{0.0F, 0.0F, 0.0F},
           }).has_value(),
           "NaN projectile position rejected");
    Expect(!pool.Spawn(ProjectileDesc{
               .kind = static_cast<ProjectileKind>(5U),
               .position = Float3IR{0.0F, 0.0F, 0.0F},
               .velocity = Float3IR{1.0F, 0.0F, 0.0F},
           }).has_value(),
           "Invalid ProjectileKind rejected");
}
} // namespace

int main()
{
    TestAuditoryStealthDetection();
    TestCoverSnappingAndDirectionalOcclusion();
    TestBallisticsBvhImpactBounceFuseSplashAndZeroHeap();

    if (g_failures != 0)
    {
        std::cerr << "stealth_cover_tests FAILED with " << g_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "stealth_cover_tests PASSED\n";
    return 0;
}
