#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>

namespace omega::gameplay
{
// Project-owned combat audio cue slot selector and per-cue cooldown gate.
// Prevents rapid events (auto-fire, footsteps, hits, crouch, UI switches) from
// clipping or saturating mixer voices while selecting the best mounted cue slot.
// Zero heap allocations; zero SDL/audio-backend dependencies.

enum class CombatAudioCueKind : std::uint8_t
{
    Fire = 0U,
    Hit = 1U,
    Reload = 2U,
    DryFire = 3U,
    Alert = 4U,
    Footstep = 5U,
    Crouch = 6U,
    Pickup = 7U,
    UiSwitch = 8U,
    Throw = 9U,
    Detonate = 10U,
    WeaponSwitch = 11U,
    Jump = 12U,
    Land = 13U,
};

inline constexpr std::size_t kCombatAudioCueCount = 14U;
inline constexpr std::size_t kCombatAudioClipSlotCount = 7U;

// Canonical slot indices matching runtime_state combat/UI clip handles:
// 0=fire, 1=hit, 2=reload, 3=dry_fire, 4=alert, 5=footstep, 6=ui_switch.
struct CombatAudioSlotSpec final
{
    std::size_t primary_slot = 0U;
    std::size_t fallback_slot = 0U;
    float default_gain = 0.70F;

    [[nodiscard]] friend constexpr bool operator==(
        const CombatAudioSlotSpec&, const CombatAudioSlotSpec&) noexcept = default;
};

[[nodiscard]] constexpr CombatAudioSlotSpec GetCombatAudioSlotSpec(
    const CombatAudioCueKind kind) noexcept
{
    switch (kind)
    {
    case CombatAudioCueKind::Fire:
        return CombatAudioSlotSpec{.primary_slot = 0U, .fallback_slot = 1U, .default_gain = 0.80F};
    case CombatAudioCueKind::Hit:
        return CombatAudioSlotSpec{.primary_slot = 1U, .fallback_slot = 0U, .default_gain = 0.75F};
    case CombatAudioCueKind::Reload:
        return CombatAudioSlotSpec{.primary_slot = 2U, .fallback_slot = 6U, .default_gain = 0.70F};
    case CombatAudioCueKind::DryFire:
        return CombatAudioSlotSpec{.primary_slot = 3U, .fallback_slot = 6U, .default_gain = 0.55F};
    case CombatAudioCueKind::Alert:
        return CombatAudioSlotSpec{.primary_slot = 4U, .fallback_slot = 1U, .default_gain = 0.65F};
    case CombatAudioCueKind::Footstep:
        return CombatAudioSlotSpec{.primary_slot = 5U, .fallback_slot = 6U, .default_gain = 0.35F};
    case CombatAudioCueKind::Crouch:
        return CombatAudioSlotSpec{.primary_slot = 5U, .fallback_slot = 6U, .default_gain = 0.28F};
    case CombatAudioCueKind::Pickup:
        return CombatAudioSlotSpec{.primary_slot = 2U, .fallback_slot = 6U, .default_gain = 0.70F};
    case CombatAudioCueKind::UiSwitch:
        return CombatAudioSlotSpec{.primary_slot = 6U, .fallback_slot = 3U, .default_gain = 0.45F};
    case CombatAudioCueKind::Throw:
        return CombatAudioSlotSpec{.primary_slot = 5U, .fallback_slot = 6U, .default_gain = 0.65F};
    case CombatAudioCueKind::Detonate:
        return CombatAudioSlotSpec{.primary_slot = 0U, .fallback_slot = 1U, .default_gain = 0.90F};
    case CombatAudioCueKind::WeaponSwitch:
        return CombatAudioSlotSpec{.primary_slot = 6U, .fallback_slot = 3U, .default_gain = 0.42F};
    case CombatAudioCueKind::Jump:
        return CombatAudioSlotSpec{.primary_slot = 5U, .fallback_slot = 6U, .default_gain = 0.26F};
    case CombatAudioCueKind::Land:
        return CombatAudioSlotSpec{.primary_slot = 5U, .fallback_slot = 6U, .default_gain = 0.36F};
    }
    return CombatAudioSlotSpec{};
}

[[nodiscard]] constexpr float DefaultCombatAudioCueCooldownSeconds(
    const CombatAudioCueKind kind) noexcept
{
    switch (kind)
    {
    case CombatAudioCueKind::Fire:
        return 0.045F;
    case CombatAudioCueKind::Hit:
        return 0.060F;
    case CombatAudioCueKind::Reload:
        return 0.350F;
    case CombatAudioCueKind::DryFire:
        return 0.200F;
    case CombatAudioCueKind::Alert:
        return 0.450F;
    case CombatAudioCueKind::Footstep:
        return 0.320F;
    case CombatAudioCueKind::Crouch:
        return 0.220F;
    case CombatAudioCueKind::Pickup:
        return 0.150F;
    case CombatAudioCueKind::UiSwitch:
        return 0.080F;
    case CombatAudioCueKind::Throw:
        return 0.180F;
    case CombatAudioCueKind::Detonate:
        return 0.120F;
    case CombatAudioCueKind::WeaponSwitch:
        return 0.100F;
    case CombatAudioCueKind::Jump:
        return 0.180F;
    case CombatAudioCueKind::Land:
        return 0.160F;
    }
    return 0.100F;
}

// [any thread; reentrant] Picks the primary clip slot if available, then the
// cue-specific fallback slot, returning nullopt if neither is loaded.
[[nodiscard]] inline std::optional<std::size_t> SelectCombatAudioSlot(
    const CombatAudioCueKind kind,
    const std::span<const bool, kCombatAudioClipSlotCount> slot_available) noexcept
{
    const CombatAudioSlotSpec spec = GetCombatAudioSlotSpec(kind);
    if (spec.primary_slot < kCombatAudioClipSlotCount && slot_available[spec.primary_slot])
        return spec.primary_slot;
    if (spec.fallback_slot < kCombatAudioClipSlotCount && slot_available[spec.fallback_slot])
        return spec.fallback_slot;
    return std::nullopt;
}

struct CombatAudioCooldownGate final
{
    std::array<float, kCombatAudioCueCount> remaining_cooldown_seconds{};

    void Reset() noexcept { remaining_cooldown_seconds.fill(0.0F); }

    void Step(const float dt_seconds) noexcept
    {
        if (!std::isfinite(dt_seconds) || dt_seconds <= 0.0F)
            return;
        for (float& rem : remaining_cooldown_seconds)
        {
            if (!std::isfinite(rem) || rem <= dt_seconds)
                rem = 0.0F;
            else
                rem -= dt_seconds;
        }
    }

    // [any thread; reentrant] Returns true and arms the per-cue cooldown if the
    // cue is ready; returns false when gated by an active cooldown.
    [[nodiscard]] bool TryTrigger(
        const CombatAudioCueKind kind,
        const float cooldown_override_seconds = -1.0F) noexcept
    {
        const std::size_t idx = static_cast<std::size_t>(kind);
        if (idx >= kCombatAudioCueCount)
            return false;

        if (!std::isfinite(remaining_cooldown_seconds[idx]))
            remaining_cooldown_seconds[idx] = 0.0F;
        if (remaining_cooldown_seconds[idx] > 0.0F)
            return false;

        const float cd = (std::isfinite(cooldown_override_seconds) &&
                          cooldown_override_seconds >= 0.0F)
                             ? cooldown_override_seconds
                             : DefaultCombatAudioCueCooldownSeconds(kind);
        remaining_cooldown_seconds[idx] = std::max(0.0F, cd);
        return true;
    }

    [[nodiscard]] friend constexpr bool operator==(
        const CombatAudioCooldownGate&, const CombatAudioCooldownGate&) noexcept = default;
};

inline constexpr float kDefaultSpatialOcclusionGainScale = 0.38F;
inline constexpr float kDefaultSpatialMinAttenuation = 0.10F;

struct SpatialAudioMixParams final
{
    float gain = 0.0F;
    float pan = 0.0F;
    bool audible = false;

    [[nodiscard]] friend constexpr bool operator==(
        const SpatialAudioMixParams&, const SpatialAudioMixParams&) noexcept = default;
};

// [any thread; reentrant; zero-alloc] Computes Z-up stereo pan and distance +
// occlusion gain attenuation for a spatial ambient emitter. Fails soft
// (audible == false) on non-finite coordinates/bounds, non-positive radius or
// base gain, or distances beyond `max_hearing_radius`.
[[nodiscard]] inline SpatialAudioMixParams ComputeSpatialAudioMix(
    const std::array<float, 3U>& listener_pos,
    const std::array<float, 2U>& listener_forward_xy,
    const std::array<float, 3U>& emitter_pos,
    const float max_hearing_radius,
    const bool occluded,
    const float base_gain = 0.45F,
    const float occlusion_gain_scale = kDefaultSpatialOcclusionGainScale) noexcept
{
    for (const float c : listener_pos)
    {
        if (!std::isfinite(c))
            return {};
    }
    for (const float c : emitter_pos)
    {
        if (!std::isfinite(c))
            return {};
    }
    if (!std::isfinite(max_hearing_radius) || !(max_hearing_radius > 0.0F) ||
        !std::isfinite(base_gain) || !(base_gain > 0.0F))
    {
        return {};
    }

    const float dx = emitter_pos[0U] - listener_pos[0U];
    const float dy = emitter_pos[1U] - listener_pos[1U];
    const float dz = emitter_pos[2U] - listener_pos[2U];
    const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!std::isfinite(dist) || dist > max_hearing_radius)
        return {};

    float ax = 0.0F;
    float ay = 1.0F;
    if (std::isfinite(listener_forward_xy[0U]) && std::isfinite(listener_forward_xy[1U]))
    {
        const float flen = std::hypot(listener_forward_xy[0U], listener_forward_xy[1U]);
        if (std::isfinite(flen) && flen > 1.0e-4F)
        {
            ax = listener_forward_xy[0U] / flen;
            ay = listener_forward_xy[1U] / flen;
        }
    }
    const float right_x = ay;
    const float right_y = -ax;

    const float atten =
        std::clamp(1.0F - (dist / max_hearing_radius), kDefaultSpatialMinAttenuation, 1.0F);
    const float occ = occluded
        ? std::clamp(
              std::isfinite(occlusion_gain_scale) ? occlusion_gain_scale
                                                  : kDefaultSpatialOcclusionGainScale,
              0.0F, 1.0F)
        : 1.0F;
    const float gain = std::clamp(base_gain * atten * occ, 0.0F, 1.0F);
    if (!std::isfinite(gain) || !(gain > 0.0F))
        return {};

    const float horiz = std::hypot(dx, dy);
    const float pan_denom = (dz == 0.0F) ? horiz : std::hypot(horiz, std::fabs(dz) * 0.5F);
    const float pan = (std::isfinite(pan_denom) && pan_denom > 1.0e-4F)
        ? std::clamp((dx * right_x + dy * right_y) / pan_denom, -1.0F, 1.0F)
        : 0.0F;

    return SpatialAudioMixParams{
        .gain = gain,
        .pan = pan,
        .audible = true,
    };
}

// [any thread; reentrant; zero-alloc] Deterministically selects a clip index
// in `[0, pool_size)` from `emitter_name` (ASCII case-folded 64-bit FNV-1a,
// mixing non-zero `emitter_id`), falling back to `emitter_id` or `fallback_ordinal`.
[[nodiscard]] constexpr std::size_t SelectSpatialEmitterClipIndex(
    const std::string_view emitter_name,
    const std::uint32_t emitter_id,
    const std::size_t fallback_ordinal,
    const std::size_t pool_size) noexcept
{
    if (pool_size == 0U)
        return 0U;
    if (!emitter_name.empty())
    {
        std::uint64_t hash = 14695981039346656037ULL;
        for (const char ch : emitter_name)
        {
            const char lower =
                (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
            hash ^= static_cast<std::uint64_t>(static_cast<unsigned char>(lower));
            hash *= 1099511628211ULL;
        }
        if (emitter_id != 0U)
        {
            for (unsigned shift = 0U; shift < 32U; shift += 8U)
            {
                hash ^= static_cast<std::uint64_t>((emitter_id >> shift) & 0xFFU);
                hash *= 1099511628211ULL;
            }
        }
        return static_cast<std::size_t>(hash % static_cast<std::uint64_t>(pool_size));
    }
    if (emitter_id != 0U)
        return static_cast<std::size_t>(emitter_id) % pool_size;
    return fallback_ordinal % pool_size;
}

inline constexpr float kMinNpcVisualReloadSeconds = 0.20F;
inline constexpr float kMaxNpcVisualReloadSeconds = 5.00F;

struct NpcReloadCycleSpec final
{
    std::uint32_t burst_shots_before_reload = 3U;
    float default_reload_seconds = 1.20F;

    [[nodiscard]] friend constexpr bool operator==(
        const NpcReloadCycleSpec&, const NpcReloadCycleSpec&) noexcept = default;
};

// [any thread; reentrant; zero-alloc] Returns deterministic clean-room NPC
// visual burst-before-reload and reload pose duration for raw WeaponMeshArchetype
// IDs (0=Unknown, 1=Carbine, 2=Smg, 3=Marksman, 4=Sidearm, 5=Gadget) without
// introducing an omega_content header dependency.
[[nodiscard]] constexpr NpcReloadCycleSpec NpcReloadCycleSpecForArchetype(
    const std::uint8_t archetype_id) noexcept
{
    switch (archetype_id)
    {
    case 1U: // Carbine / assault rifle
        return NpcReloadCycleSpec{
            .burst_shots_before_reload = 5U,
            .default_reload_seconds = 1.45F,
        };
    case 2U: // SMG / rapid close-quarters
        return NpcReloadCycleSpec{
            .burst_shots_before_reload = 6U,
            .default_reload_seconds = 1.25F,
        };
    case 3U: // Marksman / sniper / heavy rifle
        return NpcReloadCycleSpec{
            .burst_shots_before_reload = 2U,
            .default_reload_seconds = 1.75F,
        };
    case 4U: // Sidearm / pistol
        return NpcReloadCycleSpec{
            .burst_shots_before_reload = 4U,
            .default_reload_seconds = 1.05F,
        };
    case 5U: // Tactical gadget / single-use equipment
        return NpcReloadCycleSpec{
            .burst_shots_before_reload = 1U,
            .default_reload_seconds = 0.95F,
        };
    case 0U: // Unknown / unarmed fallback
    default:
        return NpcReloadCycleSpec{
            .burst_shots_before_reload = 3U,
            .default_reload_seconds = 1.20F,
        };
    }
}

struct NpcVisualReloadState final
{
    std::uint32_t shots_since_reload = 0U;
    float reload_remaining_seconds = 0.0F;
    bool was_firing = false;
    std::uint32_t reload_transitions = 0U;

    constexpr void Reset() noexcept
    {
        shots_since_reload = 0U;
        reload_remaining_seconds = 0.0F;
        was_firing = false;
        reload_transitions = 0U;
    }

    [[nodiscard]] friend constexpr bool operator==(
        const NpcVisualReloadState&, const NpcVisualReloadState&) noexcept = default;
};

// [any thread; reentrant; zero-alloc] Steps pure visual NPC reload pose state
// outside TacticalWorldSnapshot. Counts rising-edge firing pulses
// (!state.was_firing && firing_this_step), transitions into reload once
// `burst_shots_before_reload` is reached (using clamped positive finite
// `gun_reload_override_seconds`, else `default_reload_seconds`), and fails safe
// on negative or non-finite `dt_seconds` / `gun_reload_override_seconds`.
// Returns true while the NPC is in a visual reload pose.
[[nodiscard]] constexpr bool AdvanceNpcVisualReloadCycle(
    NpcVisualReloadState& state,
    const bool firing_this_step,
    const float dt_seconds,
    const std::uint8_t archetype_id,
    const float gun_reload_override_seconds = 0.0F) noexcept
{
    constexpr float kMaxFinite = std::numeric_limits<float>::max();
    if (!(state.reload_remaining_seconds > 0.0F &&
          state.reload_remaining_seconds <= kMaxFinite))
    {
        state.reload_remaining_seconds = 0.0F;
    }

    const float safe_dt =
        (dt_seconds > 0.0F && dt_seconds <= kMaxFinite) ? dt_seconds : 0.0F;

    if (state.reload_remaining_seconds > 0.0F)
    {
        if (safe_dt < state.reload_remaining_seconds)
        {
            state.reload_remaining_seconds -= safe_dt;
            state.was_firing = firing_this_step;
            return true;
        }
        state.reload_remaining_seconds = 0.0F;
    }

    const bool rising_edge = (!state.was_firing && firing_this_step);
    state.was_firing = firing_this_step;

    if (rising_edge)
    {
        const NpcReloadCycleSpec spec = NpcReloadCycleSpecForArchetype(archetype_id);
        const std::uint32_t threshold =
            (spec.burst_shots_before_reload > 0U) ? spec.burst_shots_before_reload : 1U;
        if (state.shots_since_reload < std::numeric_limits<std::uint32_t>::max())
            ++state.shots_since_reload;
        if (state.shots_since_reload >= threshold)
        {
            const float raw_duration =
                (gun_reload_override_seconds > 0.0F &&
                 gun_reload_override_seconds <= kMaxFinite)
                    ? std::clamp(
                          gun_reload_override_seconds,
                          kMinNpcVisualReloadSeconds,
                          kMaxNpcVisualReloadSeconds)
                    : spec.default_reload_seconds;
            state.shots_since_reload = 0U;
            state.reload_remaining_seconds = raw_duration;
            if (state.reload_transitions < std::numeric_limits<std::uint32_t>::max())
                ++state.reload_transitions;
            return true;
        }
    }

    return false;
}

inline constexpr float kThrowableBounceAudioGain = 0.32F;

// [any thread; reentrant; zero-alloc] Shared predicate for non-sandbox and
// --3d-sandbox throwable bounce audio/caption feedback: emits once when at
// least one projectile bounced during the step without any detonation on the
// same step (so detonation cues never collide with a bounce thud).
[[nodiscard]] constexpr bool ShouldEmitThrowableBounceCue(
    const std::uint32_t bounce_count,
    const std::uint32_t detonation_count) noexcept
{
    return (bounce_count > 0U) && (detonation_count == 0U);
}

inline constexpr std::size_t kLoadoutPreviewSlotCount = 3U;

// [any thread; reentrant; zero-alloc] Steps read-only Pause Loadout preview
// slot index across 0..2 (PRIMARY, SIDEARM, GADGET), clamping out-of-range
// `current_slot` values to 0U and handling INT_MIN safely via unsigned math.
[[nodiscard]] constexpr std::uint8_t StepLoadoutPreviewSlot(
    const std::uint8_t current_slot, const int delta) noexcept
{
    const std::size_t raw = static_cast<std::size_t>(current_slot);
    const std::size_t base = (raw < kLoadoutPreviewSlotCount) ? raw : 0U;
    if (delta >= 0)
    {
        const std::size_t step =
            static_cast<std::size_t>(delta) % kLoadoutPreviewSlotCount;
        return static_cast<std::uint8_t>((base + step) % kLoadoutPreviewSlotCount);
    }
    const std::size_t abs_delta = static_cast<std::size_t>(-(delta + 1)) + 1U;
    const std::size_t step = abs_delta % kLoadoutPreviewSlotCount;
    return static_cast<std::uint8_t>(
        (base + kLoadoutPreviewSlotCount - step) % kLoadoutPreviewSlotCount);
}

[[nodiscard]] constexpr std::string_view LoadoutPreviewSlotLabel(
    const std::uint8_t slot) noexcept
{
    switch (slot)
    {
    case 0U:
        return "PRIMARY";
    case 1U:
        return "SIDEARM";
    case 2U:
        return "GADGET";
    default:
        return "PRIMARY";
    }
}

inline constexpr float kGunCompactBarrelMaxRangeMeters = 260.0F;
inline constexpr float kGunMatchLongBarrelMinRangeMeters = 420.0F;
inline constexpr float kMinPositiveGunSpreadDegrees = 0.05F;
inline constexpr float kMaxGunSpreadDegrees = 45.0F;

// [any thread; reentrant; zero-alloc] Maps a weapon's effective range (meters)
// from retail `.GUN` ballistics or default loadout curves to a shared barrel
// length label matching VanillaDisc and CustomIpca/EQMODIFY telemetry.
// Non-positive or non-finite ranges fail safe to `"TACTICAL"`.
[[nodiscard]] inline constexpr std::string_view FormatGunBarrelLengthLabel(
    const float effective_range_meters) noexcept
{
    constexpr float kMaxFinite = std::numeric_limits<float>::max();
    if (!(effective_range_meters > 0.0F && effective_range_meters <= kMaxFinite))
        return "TACTICAL";
    if (effective_range_meters >= kGunMatchLongBarrelMinRangeMeters)
        return "MATCH LONG";
    if (effective_range_meters < kGunCompactBarrelMaxRangeMeters)
        return "COMPACT";
    return "TACTICAL";
}

// [any thread; reentrant; zero-alloc] Converts a weapon's accuracy spread from
// radians to clamped non-negative degrees in `[0.0F, 45.0F]`, clamping positive
// finite values to `[0.05F, 45.0F]` to match VanillaDisc EQMODIFY display and
// returning `0.0F` on zero, negative, or non-finite inputs.
[[nodiscard]] inline float ComputeGunSpreadDegrees(
    const float accuracy_spread_radians) noexcept
{
    if (!std::isfinite(accuracy_spread_radians) || !(accuracy_spread_radians > 0.0F))
        return 0.0F;
    constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;
    const double deg = static_cast<double>(accuracy_spread_radians) * kRadToDeg;
    if (!std::isfinite(deg))
        return kMaxGunSpreadDegrees;
    return static_cast<float>(std::clamp(
        deg,
        static_cast<double>(kMinPositiveGunSpreadDegrees),
        static_cast<double>(kMaxGunSpreadDegrees)));
}

struct FootstepCadenceSpec final
{
    float cooldown_seconds = 0.36F;
    float stride_distance = 4.0F;
    float gain = 0.28F;

    [[nodiscard]] friend constexpr bool operator==(
        const FootstepCadenceSpec&, const FootstepCadenceSpec&) noexcept = default;
};

// [any thread; reentrant; zero-alloc] Shared crouch/walk/sprint footstep
// cadence, stride distance, and gain policy for non-sandbox and --3d-sandbox.
// Crouching takes precedence over sprinting if both flags are asserted.
[[nodiscard]] constexpr FootstepCadenceSpec ComputeFootstepCadence(
    const bool sprinting, const bool crouching) noexcept
{
    if (crouching)
    {
        return FootstepCadenceSpec{
            .cooldown_seconds = 0.50F,
            .stride_distance = 5.0F,
            .gain = 0.18F,
        };
    }
    if (sprinting)
    {
        return FootstepCadenceSpec{
            .cooldown_seconds = 0.25F,
            .stride_distance = 3.2F,
            .gain = 0.40F,
        };
    }
    return FootstepCadenceSpec{
        .cooldown_seconds = 0.36F,
        .stride_distance = 4.0F,
        .gain = 0.28F,
    };
}

// [any thread; reentrant; zero-alloc] Shared stance-aware recoil recovery rate
// (radians/sec decay multiplier) for non-sandbox and --3d-sandbox camera/HUD
// recoil recovery outside TacticalWorldSnapshot.
[[nodiscard]] constexpr float ComputeRecoilRecoveryRate(
    const bool crouching, const bool aiming) noexcept
{
    return 10.0F + (crouching ? 2.5F : 0.0F) + (aiming ? 1.5F : 0.0F);
}

// [any thread; reentrant; zero-alloc] Maps vertical landing impact speed to a
// clamped audio gain in [0.22F, 0.60F] linearly across [2.0F, 12.0F].
// Non-finite inputs fail safe to the default Land cue gain (0.36F).
[[nodiscard]] constexpr float ComputeLandingAudioGain(
    const float impact_speed) noexcept
{
    constexpr float kMaxFinite = std::numeric_limits<float>::max();
    constexpr float kDefaultGain = 0.36F;
    constexpr float kMinGain = 0.22F;
    constexpr float kMaxGain = 0.60F;
    constexpr float kMinSpeed = 2.0F;
    constexpr float kMaxSpeed = 12.0F;
    if (!(impact_speed >= -kMaxFinite && impact_speed <= kMaxFinite))
        return kDefaultGain;
    const float clamped = std::clamp(impact_speed, kMinSpeed, kMaxSpeed);
    const float t = (clamped - kMinSpeed) / (kMaxSpeed - kMinSpeed);
    return kMinGain + t * (kMaxGain - kMinGain);
}
} // namespace omega::gameplay
