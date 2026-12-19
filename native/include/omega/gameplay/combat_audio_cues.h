#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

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
};

inline constexpr std::size_t kCombatAudioCueCount = 11U;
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
} // namespace omega::gameplay
