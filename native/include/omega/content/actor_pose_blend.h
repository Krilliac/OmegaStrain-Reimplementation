#pragma once

#include "omega/asset/cooked_asset_container.h"
#include "omega/asset/model_ir.h"
#include "omega/content/player_clip_roles.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace omega::gameplay
{
// Project-owned deterministic skeletal clip selection and local-pose crossfade
// blending helper for CookedAnimationClipIR + SkeletonIR.
// Pure value math: zero heap allocations, zero content/retail dependencies, and
// zero claims of retail animation parity.

inline constexpr float kDefaultActorPoseBlendSeconds = 0.14F;
inline constexpr float kMaxActorPoseBlendSeconds = 2.0F;

enum class ActorLocomotionState : std::uint8_t
{
    Idle = 0U,
    Move = 1U,
    Crouch = 2U,
    Aim = 3U,
    Reload = 4U,
    Downed = 5U,
};

enum class ActorWeaponStance : std::uint8_t
{
    Unarmed = 0U,
    Rifle = 1U,
    Sidearm = 2U,
    Gadget = 3U,
};

// Maps raw WeaponMeshArchetype enum value (0=Unknown, 1=Carbine, 2=Smg,
// 3=Marksman, 4=Sidearm, 5=Gadget) without introducing a header dependency on
// omega_content.
[[nodiscard]] constexpr ActorWeaponStance WeaponStanceFromArchetypeId(
    const std::uint8_t archetype_id) noexcept
{
    switch (archetype_id)
    {
    case 1U:
    case 2U:
    case 3U:
        return ActorWeaponStance::Rifle;
    case 4U:
        return ActorWeaponStance::Sidearm;
    case 5U:
        return ActorWeaponStance::Gadget;
    default:
        return ActorWeaponStance::Unarmed;
    }
}

// [any thread; reentrant] Returns the archetype-matched reload animation
// duration (seconds) for the active weapon stance.
[[nodiscard]] constexpr float ReloadAnimDurationForStance(
    const ActorWeaponStance stance) noexcept
{
    switch (stance)
    {
    case ActorWeaponStance::Sidearm:
        return 1.05F;
    case ActorWeaponStance::Rifle:
        return 1.45F;
    case ActorWeaponStance::Gadget:
        return 0.95F;
    case ActorWeaponStance::Unarmed:
    default:
        return 1.20F;
    }
}

// [any thread; reentrant] Deterministically picks an NPC's held weapon slot
// index: slot 1 (Sidearm) for close-cover/scout roles when multiple weapons are
// mounted, otherwise slot 0 (Primary), or 0 when empty.
[[nodiscard]] constexpr std::size_t SelectNpcHeldWeaponSlotIndex(
    const std::size_t npc_index,
    const std::size_t available_weapon_count,
    const bool in_close_cover = false) noexcept
{
    if (available_weapon_count <= 1U)
        return 0U;
    if (in_close_cover || (npc_index % 4U) == 3U)
        return 1U;
    return 0U;
}

struct ActorClipQuery final
{
    bool moving = false;
    bool crouching = false;
    bool aiming_or_firing = false;
    bool reloading = false;
    bool downed = false;
    ActorWeaponStance weapon_stance = ActorWeaponStance::Unarmed;

    [[nodiscard]] friend constexpr bool operator==(
        const ActorClipQuery&, const ActorClipQuery&) noexcept = default;
};

[[nodiscard]] constexpr ActorLocomotionState ClassifyActorLocomotionState(
    const ActorClipQuery& query) noexcept
{
    if (query.downed)
        return ActorLocomotionState::Downed;
    if (query.reloading)
        return ActorLocomotionState::Reload;
    if (query.aiming_or_firing)
        return ActorLocomotionState::Aim;
    if (query.crouching)
        return ActorLocomotionState::Crouch;
    if (query.moving)
        return ActorLocomotionState::Move;
    return ActorLocomotionState::Idle;
}

namespace detail
{
[[nodiscard]] constexpr char ToLowerAscii(const char ch) noexcept
{
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

[[nodiscard]] inline bool ContainsAsciiInsensitive(
    const std::string_view haystack, const std::string_view needle) noexcept
{
    if (needle.empty())
        return true;
    if (needle.size() > haystack.size())
        return false;
    const std::size_t limit = haystack.size() - needle.size();
    for (std::size_t i = 0U; i <= limit; ++i)
    {
        bool match = true;
        for (std::size_t j = 0U; j < needle.size(); ++j)
        {
            if (ToLowerAscii(haystack[i + j]) != ToLowerAscii(needle[j]))
            {
                match = false;
                break;
            }
        }
        if (match)
            return true;
    }
    return false;
}

[[nodiscard]] inline bool ContainsAnyAsciiInsensitive(
    const std::string_view haystack,
    const std::span<const std::string_view> needles) noexcept
{
    for (const std::string_view needle : needles)
    {
        if (ContainsAsciiInsensitive(haystack, needle))
            return true;
    }
    return false;
}

[[nodiscard]] inline std::span<const std::string_view> StanceKeywords(
    const ActorWeaponStance stance) noexcept
{
    static constexpr std::array<std::string_view, 4U> kRifleKeys{
        "rifle", "carbine", "smg", "2h"};
    static constexpr std::array<std::string_view, 4U> kSidearmKeys{
        "pistol", "handgun", "sidearm", "1h"};
    static constexpr std::array<std::string_view, 4U> kGadgetKeys{
        "gadget", "throw", "use", "item"};
    switch (stance)
    {
    case ActorWeaponStance::Rifle:
        return kRifleKeys;
    case ActorWeaponStance::Sidearm:
        return kSidearmKeys;
    case ActorWeaponStance::Gadget:
        return kGadgetKeys;
    case ActorWeaponStance::Unarmed:
        break;
    }
    return {};
}

[[nodiscard]] inline std::optional<std::size_t> FindMatchingClipIndexBoth(
    const std::span<const asset::CookedAnimationClipIR> clips,
    const std::span<const std::string_view> primary_keys,
    const std::span<const std::string_view> secondary_keys,
    const std::span<const std::string_view> tertiary_keys,
    const std::span<const std::string_view> excluded_keys) noexcept
{
    if (secondary_keys.empty())
        return std::nullopt;
    if (!tertiary_keys.empty())
    {
        for (std::size_t i = 0U; i < clips.size(); ++i)
        {
            const std::string_view name = clips[i].clip_name;
            if (!excluded_keys.empty() && ContainsAnyAsciiInsensitive(name, excluded_keys))
                continue;
            if (ContainsAnyAsciiInsensitive(name, primary_keys) &&
                ContainsAnyAsciiInsensitive(name, secondary_keys) &&
                ContainsAnyAsciiInsensitive(name, tertiary_keys))
            {
                return i;
            }
        }
    }
    for (std::size_t i = 0U; i < clips.size(); ++i)
    {
        const std::string_view name = clips[i].clip_name;
        if (!excluded_keys.empty() && ContainsAnyAsciiInsensitive(name, excluded_keys))
            continue;
        if (ContainsAnyAsciiInsensitive(name, primary_keys) &&
            ContainsAnyAsciiInsensitive(name, secondary_keys))
        {
            return i;
        }
    }
    return std::nullopt;
}

[[nodiscard]] inline std::optional<std::size_t> FindMatchingClipIndex(
    const std::span<const asset::CookedAnimationClipIR> clips,
    const std::span<const std::string_view> primary_keys,
    const std::span<const std::string_view> secondary_keys,
    const std::span<const std::string_view> excluded_keys) noexcept
{
    // Pass 1: match both primary and secondary (e.g. crouch + aim, or aim + pistol).
    if (!secondary_keys.empty())
    {
        for (std::size_t i = 0U; i < clips.size(); ++i)
        {
            const std::string_view name = clips[i].clip_name;
            if (!excluded_keys.empty() && ContainsAnyAsciiInsensitive(name, excluded_keys))
                continue;
            if (ContainsAnyAsciiInsensitive(name, primary_keys) &&
                ContainsAnyAsciiInsensitive(name, secondary_keys))
            {
                return i;
            }
        }
    }
    // Pass 2: match primary in keyword priority order while respecting exclusions.
    for (const std::string_view kw : primary_keys)
    {
        for (std::size_t i = 0U; i < clips.size(); ++i)
        {
            const std::string_view name = clips[i].clip_name;
            if (!excluded_keys.empty() && ContainsAnyAsciiInsensitive(name, excluded_keys))
                continue;
            if (ContainsAsciiInsensitive(name, kw))
                return i;
        }
    }
    return std::nullopt;
}

[[nodiscard]] inline float WrapClipTimeSeconds(
    const float time_seconds, const float duration_seconds) noexcept
{
    if (!std::isfinite(time_seconds) || time_seconds <= 0.0F ||
        !std::isfinite(duration_seconds) || duration_seconds <= 1.0e-4F)
    {
        return 0.0F;
    }
    const float wrapped = std::fmod(time_seconds, duration_seconds);
    return (std::isfinite(wrapped) && wrapped >= 0.0F) ? wrapped : 0.0F;
}
} // namespace detail

// [any thread; reentrant; zero-alloc] Deterministically chooses the best clip
// index in `clips` matching locomotion state and weapon stance while preserving
// standing upright gating (downed/crouched clips are excluded from standing
// selections unless no standing clip exists).
[[nodiscard]] inline std::size_t SelectActorClipIndex(
    const std::span<const asset::CookedAnimationClipIR> clips,
    const ActorClipQuery& query) noexcept
{
    if (clips.size() <= 1U)
        return 0U;

    const std::span<const std::string_view> stance_keys =
        detail::StanceKeywords(query.weapon_stance);

    static constexpr std::array<std::string_view, 4U> kDownedKeys{
        "dead", "death", "die", "fall"};
    static constexpr std::array<std::string_view, 4U> kReloadKeys{
        "reload", "reloading", "clip", "mag"};
    static constexpr std::array<std::string_view, 7U> kAimKeys{
        "aim", "fire", "firing", "shoot", "combat", "ready", "held_at_shoulder"};
    static constexpr std::array<std::string_view, 4U> kWeaponAimFallbackKeys{
        "gun", "rifle", "pistol", "weapon"};
    static constexpr std::array<std::string_view, 3U> kCrouchKeys{
        "crouch", "duck", "kneel"};
    static constexpr std::array<std::string_view, 4U> kMoveKeys{
        "walk", "run", "move", "jog"};
    static constexpr std::array<std::string_view, 3U> kIdleKeys{
        "stand", "idle", "wait"};

    static constexpr std::array<std::string_view, 9U> kStandingExcludeKeys{
        "dead", "death", "die", "fall", "crouch", "duck", "kneel", "prone", "crawl"};
    static constexpr std::array<std::string_view, 6U> kNonDownedExcludeKeys{
        "dead", "death", "die", "fall", "prone", "crawl"};

    if (query.downed)
    {
        if (const auto found = detail::FindMatchingClipIndex(clips, kDownedKeys, {}, {}))
            return *found;
        return 4U % clips.size();
    }

    if (query.reloading)
    {
        if (query.crouching)
        {
            if (const auto crouched_reload = detail::FindMatchingClipIndexBoth(
                    clips, kReloadKeys, kCrouchKeys, stance_keys, kNonDownedExcludeKeys))
            {
                return *crouched_reload;
            }
            if (const auto found = detail::FindMatchingClipIndex(
                    clips, kReloadKeys, stance_keys, kNonDownedExcludeKeys))
            {
                return *found;
            }
        }
        else
        {
            if (const auto standing_reload = detail::FindMatchingClipIndex(
                    clips, kReloadKeys, stance_keys, kStandingExcludeKeys))
            {
                return *standing_reload;
            }
            if (const auto found = detail::FindMatchingClipIndex(
                    clips, kReloadKeys, stance_keys, kNonDownedExcludeKeys))
            {
                return *found;
            }
        }
        // Fallback for bundles without a dedicated reload clip: prefer stance-matched aim.
        const std::span<const std::string_view> reload_excl =
            query.crouching ? std::span<const std::string_view>(kNonDownedExcludeKeys)
                            : std::span<const std::string_view>(kStandingExcludeKeys);
        if (const auto aim_fallback =
                detail::FindMatchingClipIndex(clips, kAimKeys, stance_keys, reload_excl))
        {
            return *aim_fallback;
        }
        if (const auto weapon_fallback = detail::FindMatchingClipIndex(
                clips, kWeaponAimFallbackKeys, stance_keys, reload_excl))
        {
            return *weapon_fallback;
        }
    }

    if (query.aiming_or_firing)
    {
        if (query.crouching)
        {
            if (const auto crouched_aim = detail::FindMatchingClipIndexBoth(
                    clips, kAimKeys, kCrouchKeys, stance_keys, kNonDownedExcludeKeys))
            {
                return *crouched_aim;
            }
        }
        else if (query.moving)
        {
            if (const auto moving_aim = detail::FindMatchingClipIndexBoth(
                    clips, kAimKeys, kMoveKeys, stance_keys, kStandingExcludeKeys))
            {
                return *moving_aim;
            }
        }
        const std::span<const std::string_view> aim_excl =
            query.crouching ? std::span<const std::string_view>(kNonDownedExcludeKeys)
                            : std::span<const std::string_view>(kStandingExcludeKeys);
        if (const auto found =
                detail::FindMatchingClipIndex(clips, kAimKeys, stance_keys, aim_excl))
        {
            return *found;
        }
        if (const auto weapon_fallback = detail::FindMatchingClipIndex(
                clips, kWeaponAimFallbackKeys, stance_keys, aim_excl))
        {
            return *weapon_fallback;
        }
        if (!query.crouching)
        {
            if (const auto relaxed =
                    detail::FindMatchingClipIndex(clips, kAimKeys, stance_keys, {}))
            {
                return *relaxed;
            }
            if (const auto relaxed_weapon = detail::FindMatchingClipIndex(
                    clips, kWeaponAimFallbackKeys, stance_keys, {}))
            {
                return *relaxed_weapon;
            }
        }
        return 3U % clips.size();
    }

    if (query.crouching)
    {
        if (const auto found = detail::FindMatchingClipIndex(
                clips, kCrouchKeys, stance_keys, kNonDownedExcludeKeys))
        {
            return *found;
        }
        if (const auto relaxed =
                detail::FindMatchingClipIndex(clips, kCrouchKeys, {}, {}))
        {
            return *relaxed;
        }
        return 2U % clips.size();
    }

    if (query.moving)
    {
        if (const auto found = detail::FindMatchingClipIndex(
                clips, kMoveKeys, stance_keys, kStandingExcludeKeys))
        {
            return *found;
        }
        if (const auto relaxed =
                detail::FindMatchingClipIndex(clips, kMoveKeys, stance_keys, {}))
        {
            return *relaxed;
        }
        return 1U % clips.size();
    }

    if (const auto found = detail::FindMatchingClipIndex(
            clips, kIdleKeys, stance_keys, kStandingExcludeKeys))
    {
        return *found;
    }
    if (const auto relaxed =
            detail::FindMatchingClipIndex(clips, kIdleKeys, stance_keys, {}))
    {
        return *relaxed;
    }
    return 0U;
}

// Mounted players have a small, validated role table. Generic clips and
// incomplete mounts retain the normal stance and locomotion fallbacks.
[[nodiscard]] inline std::size_t SelectPlayerClipIndex(
    std::span<const asset::CookedAnimationClipIR> clips,
    const content::PlayerClipSlots& slots, const ActorClipQuery& query) noexcept
{
    using Role = content::PlayerClipRole;
    if (slots.stride_begin && *slots.stride_begin < clips.size())
        clips = clips.first(*slots.stride_begin);
    if (std::none_of(slots.indices.begin(), slots.indices.end(),
            [](const auto& index) { return index.has_value(); }))
        return SelectActorClipIndex(clips, query);
    const auto valid = [&](Role role) {
        auto index = slots.Find(role);
        if (index && *index >= clips.size())
            index.reset();
        return index;
    };
    const auto state = ClassifyActorLocomotionState(query);
    if (state == ActorLocomotionState::Reload)
    {
        // The reservation guarantees space for a reload. The generic matcher
        // already prefers a matching weapon and crouch over a standing reload.
        return SelectActorClipIndex(clips, query);
    }
    if (state == ActorLocomotionState::Aim && (query.moving || query.crouching))
    {
        // A combined pose takes precedence over the stationary reservation.
        static constexpr std::array<std::string_view, 7> aim{
            "aim", "fire", "firing", "shoot", "combat", "ready", "held_at_shoulder"};
        static constexpr std::array<std::string_view, 3> crouch{"crouch", "duck", "kneel"};
        static constexpr std::array<std::string_view, 4> move{"walk", "run", "move", "jog"};
        static constexpr std::array<std::string_view, 9> exclude{
            "dead", "death", "die", "fall", "prone", "crawl", "crouch", "duck", "kneel"};
        const auto stance = detail::StanceKeywords(query.weapon_stance);
        const auto combo = query.crouching
            ? detail::FindMatchingClipIndexBoth(clips, aim, crouch, stance,
                  std::span{exclude}.first<6>())
            : detail::FindMatchingClipIndexBoth(clips, aim, move, stance, exclude);
        if (combo)
            return *combo;
    }
    Role role = Role::Idle;
    switch (state)
    {
    case ActorLocomotionState::Downed: role = Role::Downed; break;
    case ActorLocomotionState::Aim:
        if (query.crouching)
            role = Role::CrouchAim;
        else if (query.weapon_stance == ActorWeaponStance::Sidearm)
            role = Role::SidearmAim;
        else if (query.weapon_stance != ActorWeaponStance::Gadget)
            role = Role::RifleAim;
        else
            return SelectActorClipIndex(clips, query);
        break;
    case ActorLocomotionState::Crouch:
        if (query.moving)
        {
            if (const auto walk = valid(Role::CrouchMove))
                return *walk;
        }
        role = Role::Crouch;
        break;
    case ActorLocomotionState::Move: role = Role::Move; break;
    default: break;
    }
    if (const auto selected = valid(role))
        return *selected;
    return SelectActorClipIndex(clips, query);
}

// Compact zero-heap crossfade state between two animation clips.
struct ActorPoseBlendState final
{
    std::size_t active_clip_index = 0U;
    float active_time_seconds = 0.0F;
    std::size_t previous_clip_index = 0U;
    float previous_time_seconds = 0.0F;
    float blend_elapsed_seconds = 0.0F;
    float blend_duration_seconds = kDefaultActorPoseBlendSeconds;
    bool has_previous = false;
    bool initialized = false;
    bool active_mirrored = false;
    bool previous_mirrored = false;

    [[nodiscard]] friend constexpr bool operator==(
        const ActorPoseBlendState&, const ActorPoseBlendState&) noexcept = default;
};

// [any thread; reentrant] Returns smoothstep blend factor in [0.0F, 1.0F]
// where 0.0F = full previous clip and 1.0F = full active clip.
[[nodiscard]] constexpr float ComputeActorBlendAlpha(
    const ActorPoseBlendState& state) noexcept
{
    if (!state.initialized || !state.has_previous)
        return 1.0F;
    if (!(state.blend_duration_seconds > 1.0e-5F))
        return 1.0F;
    const float raw = state.blend_elapsed_seconds / state.blend_duration_seconds;
    const float clamped = (raw <= 0.0F) ? 0.0F : ((raw >= 1.0F) ? 1.0F : raw);
    return clamped * clamped * (3.0F - 2.0F * clamped);
}

// [any thread; reentrant] Advances active/previous clip clocks and initiates a
// smooth crossfade whenever the clip or its reflection changes.
inline void StepActorPoseBlend(
    ActorPoseBlendState& state,
    const std::size_t target_clip_index,
    const float dt_seconds,
    const float blend_duration_seconds = kDefaultActorPoseBlendSeconds,
    const bool mirrored = false) noexcept
{
    const float safe_dt =
        (std::isfinite(dt_seconds) && dt_seconds > 0.0F) ? dt_seconds : 0.0F;
    const float safe_duration =
        (std::isfinite(blend_duration_seconds) && blend_duration_seconds >= 0.0F)
            ? std::min(blend_duration_seconds, kMaxActorPoseBlendSeconds)
            : kDefaultActorPoseBlendSeconds;

    if (!state.initialized)
    {
        state.active_clip_index = target_clip_index;
        state.active_time_seconds = 0.0F;
        state.previous_clip_index = target_clip_index;
        state.active_mirrored = mirrored;
        state.previous_mirrored = mirrored;
        state.previous_time_seconds = 0.0F;
        state.blend_elapsed_seconds = safe_duration;
        state.blend_duration_seconds = safe_duration;
        state.has_previous = false;
        state.initialized = true;
        return;
    }

    if (target_clip_index != state.active_clip_index || state.active_mirrored != mirrored)
    {
        state.previous_clip_index = state.active_clip_index;
        state.previous_mirrored = state.active_mirrored;
        state.active_mirrored = mirrored;
        state.previous_time_seconds = state.active_time_seconds;
        state.active_clip_index = target_clip_index;
        state.active_time_seconds = 0.0F;
        state.blend_elapsed_seconds = 0.0F;
        state.blend_duration_seconds = safe_duration;
        state.has_previous = (safe_duration > 1.0e-5F);
    }

    state.active_time_seconds += safe_dt;
    if (state.has_previous)
    {
        state.previous_time_seconds += safe_dt;
        state.blend_elapsed_seconds += safe_dt;
        if (state.blend_elapsed_seconds >= state.blend_duration_seconds)
        {
            state.blend_elapsed_seconds = state.blend_duration_seconds;
            state.has_previous = false;
        }
    }
}

struct JointTrsPose final
{
    std::array<float, 3U> translation{0.0F, 0.0F, 0.0F};
    std::array<float, 4U> rotation_xyzw{0.0F, 0.0F, 0.0F, 1.0F};
    std::array<float, 3U> scale{1.0F, 1.0F, 1.0F};

    [[nodiscard]] friend constexpr bool operator==(
        const JointTrsPose&, const JointTrsPose&) noexcept = default;
};

[[nodiscard]] inline std::array<float, 4U> NormalizeQuaternionXyzw(
    const std::array<float, 4U>& q) noexcept
{
    const double x = std::isfinite(q[0U]) ? q[0U] : 0.0;
    const double y = std::isfinite(q[1U]) ? q[1U] : 0.0;
    const double z = std::isfinite(q[2U]) ? q[2U] : 0.0;
    const double w = std::isfinite(q[3U]) ? q[3U] : 1.0;
    const double len = std::sqrt(x * x + y * y + z * z + w * w);
    if (!std::isfinite(len) || len <= 1.0e-6)
        return {0.0F, 0.0F, 0.0F, 1.0F};
    const double inv = 1.0 / len;
    return {
        static_cast<float>(x * inv),
        static_cast<float>(y * inv),
        static_cast<float>(z * inv),
        static_cast<float>(w * inv),
    };
}

// [any thread; reentrant] Shortest-path spherical linear interpolation between
// two XYZW quaternions. Falls back to normalized linear interpolation when
// quaternions are nearly collinear.
[[nodiscard]] inline std::array<float, 4U> SlerpQuaternionXyzw(
    const std::array<float, 4U>& a_raw,
    const std::array<float, 4U>& b_raw,
    const float alpha_raw) noexcept
{
    const float alpha = std::isfinite(alpha_raw) ? std::clamp(alpha_raw, 0.0F, 1.0F) : 0.0F;
    const std::array<float, 4U> a = NormalizeQuaternionXyzw(a_raw);
    std::array<float, 4U> b = NormalizeQuaternionXyzw(b_raw);

    double dot = static_cast<double>(a[0U]) * b[0U] +
                 static_cast<double>(a[1U]) * b[1U] +
                 static_cast<double>(a[2U]) * b[2U] +
                 static_cast<double>(a[3U]) * b[3U];
    if (dot < 0.0)
    {
        dot = -dot;
        for (float& c : b)
            c = -c;
    }

    if (dot > 0.9995)
    {
        return NormalizeQuaternionXyzw({
            a[0U] + (b[0U] - a[0U]) * alpha,
            a[1U] + (b[1U] - a[1U]) * alpha,
            a[2U] + (b[2U] - a[2U]) * alpha,
            a[3U] + (b[3U] - a[3U]) * alpha,
        });
    }

    const double theta_0 = std::acos(std::clamp(dot, -1.0, 1.0));
    const double theta = theta_0 * static_cast<double>(alpha);
    const double sin_theta_0 = std::sin(theta_0);
    if (std::fabs(sin_theta_0) <= 1.0e-6)
        return a;
    const double s0 = std::cos(theta) - dot * std::sin(theta) / sin_theta_0;
    const double s1 = std::sin(theta) / sin_theta_0;
    return NormalizeQuaternionXyzw({
        static_cast<float>(s0 * a[0U] + s1 * b[0U]),
        static_cast<float>(s0 * a[1U] + s1 * b[1U]),
        static_cast<float>(s0 * a[2U] + s1 * b[2U]),
        static_cast<float>(s0 * a[3U] + s1 * b[3U]),
    });
}

[[nodiscard]] inline asset::Matrix4x4IR ComposeTrsMatrix4x4(
    const JointTrsPose& trs) noexcept
{
    const std::array<float, 4U> q = NormalizeQuaternionXyzw(trs.rotation_xyzw);
    const double qx = q[0U];
    const double qy = q[1U];
    const double qz = q[2U];
    const double qw = q[3U];

    const double xx = qx * qx;
    const double yy = qy * qy;
    const double zz = qz * qz;
    const double xy = qx * qy;
    const double xz = qx * qz;
    const double yz = qy * qz;
    const double wx = qw * qx;
    const double wy = qw * qy;
    const double wz = qw * qz;

    const double sx = std::isfinite(trs.scale[0U])
                          ? std::clamp<double>(trs.scale[0U], 0.05, 20.0)
                          : 1.0;
    const double sy = std::isfinite(trs.scale[1U])
                          ? std::clamp<double>(trs.scale[1U], 0.05, 20.0)
                          : 1.0;
    const double sz = std::isfinite(trs.scale[2U])
                          ? std::clamp<double>(trs.scale[2U], 0.05, 20.0)
                          : 1.0;

    return asset::Matrix4x4IR{
        .row_major = {
            static_cast<float>((1.0 - 2.0 * (yy + zz)) * sx),
            static_cast<float>((2.0 * (xy - wz)) * sy),
            static_cast<float>((2.0 * (xz + wy)) * sz),
            std::isfinite(trs.translation[0U]) ? trs.translation[0U] : 0.0F,
            static_cast<float>((2.0 * (xy + wz)) * sx),
            static_cast<float>((1.0 - 2.0 * (xx + zz)) * sy),
            static_cast<float>((2.0 * (yz - wx)) * sz),
            std::isfinite(trs.translation[1U]) ? trs.translation[1U] : 0.0F,
            static_cast<float>((2.0 * (xz - wy)) * sx),
            static_cast<float>((2.0 * (yz + wx)) * sy),
            static_cast<float>((1.0 - 2.0 * (xx + yy)) * sz),
            std::isfinite(trs.translation[2U]) ? trs.translation[2U] : 0.0F,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
}

[[nodiscard]] inline JointTrsPose DecomposeBindTransformTrs(
    const asset::Matrix4x4IR& m) noexcept
{
    const auto& rm = m.row_major;
    JointTrsPose out{};
    out.translation = {
        std::isfinite(rm[3U]) ? rm[3U] : 0.0F,
        std::isfinite(rm[7U]) ? rm[7U] : 0.0F,
        std::isfinite(rm[11U]) ? rm[11U] : 0.0F,
    };

    const double sx = std::sqrt(
        static_cast<double>(rm[0U]) * rm[0U] +
        static_cast<double>(rm[4U]) * rm[4U] +
        static_cast<double>(rm[8U]) * rm[8U]);
    const double sy = std::sqrt(
        static_cast<double>(rm[1U]) * rm[1U] +
        static_cast<double>(rm[5U]) * rm[5U] +
        static_cast<double>(rm[9U]) * rm[9U]);
    const double sz = std::sqrt(
        static_cast<double>(rm[2U]) * rm[2U] +
        static_cast<double>(rm[6U]) * rm[6U] +
        static_cast<double>(rm[10U]) * rm[10U]);

    if (!std::isfinite(sx) || !std::isfinite(sy) || !std::isfinite(sz) ||
        sx <= 1.0e-5 || sy <= 1.0e-5 || sz <= 1.0e-5)
    {
        return out;
    }

    out.scale = {static_cast<float>(sx), static_cast<float>(sy), static_cast<float>(sz)};
    const double r00 = rm[0U] / sx;
    const double r01 = rm[1U] / sy;
    const double r02 = rm[2U] / sz;
    const double r10 = rm[4U] / sx;
    const double r11 = rm[5U] / sy;
    const double r12 = rm[6U] / sz;
    const double r20 = rm[8U] / sx;
    const double r21 = rm[9U] / sy;
    const double r22 = rm[10U] / sz;

    const double trace = r00 + r11 + r22;
    std::array<float, 4U> q{0.0F, 0.0F, 0.0F, 1.0F};
    if (trace > 0.0)
    {
        const double s = 2.0 * std::sqrt(trace + 1.0);
        q = {
            static_cast<float>((r21 - r12) / s),
            static_cast<float>((r02 - r20) / s),
            static_cast<float>((r10 - r01) / s),
            static_cast<float>(0.25 * s),
        };
    }
    else if (r00 > r11 && r00 > r22)
    {
        const double s = 2.0 * std::sqrt(std::max(1.0e-12, 1.0 + r00 - r11 - r22));
        q = {
            static_cast<float>(0.25 * s),
            static_cast<float>((r01 + r10) / s),
            static_cast<float>((r02 + r20) / s),
            static_cast<float>((r21 - r12) / s),
        };
    }
    else if (r11 > r22)
    {
        const double s = 2.0 * std::sqrt(std::max(1.0e-12, 1.0 + r11 - r00 - r22));
        q = {
            static_cast<float>((r01 + r10) / s),
            static_cast<float>(0.25 * s),
            static_cast<float>((r12 + r21) / s),
            static_cast<float>((r02 - r20) / s),
        };
    }
    else
    {
        const double s = 2.0 * std::sqrt(std::max(1.0e-12, 1.0 + r22 - r00 - r11));
        q = {
            static_cast<float>((r02 + r20) / s),
            static_cast<float>((r12 + r21) / s),
            static_cast<float>(0.25 * s),
            static_cast<float>((r10 - r01) / s),
        };
    }
    out.rotation_xyzw = NormalizeQuaternionXyzw(q);
    return out;
}

[[nodiscard]] inline JointTrsPose SampleTrackJointTrs(
    const asset::CookedAnimationTrackIR& track,
    const asset::Matrix4x4IR& bind_local,
    const float wrapped_sample_t) noexcept
{
    if (track.keyframes.empty())
        return DecomposeBindTransformTrs(bind_local);

    const auto& kfs = track.keyframes;
    std::size_t i0 = 0U;
    std::size_t i1 = 0U;
    float alpha = 0.0F;
    if (kfs.size() > 1U)
    {
        if (wrapped_sample_t <= kfs.front().time_seconds)
        {
            i0 = 0U;
            i1 = 0U;
        }
        else if (wrapped_sample_t >= kfs.back().time_seconds)
        {
            i0 = kfs.size() - 1U;
            i1 = i0;
        }
        else
        {
            for (std::size_t k = 0U; k + 1U < kfs.size(); ++k)
            {
                if (wrapped_sample_t >= kfs[k].time_seconds &&
                    wrapped_sample_t <= kfs[k + 1U].time_seconds)
                {
                    i0 = k;
                    i1 = k + 1U;
                    const float span = kfs[i1].time_seconds - kfs[i0].time_seconds;
                    alpha = (span > 1.0e-5F)
                                ? std::clamp(
                                      (wrapped_sample_t - kfs[i0].time_seconds) / span,
                                      0.0F, 1.0F)
                                : 0.0F;
                    break;
                }
            }
        }
    }

    const asset::CookedAnimationKeyframeIR& kf0 = kfs[i0];
    const asset::CookedAnimationKeyframeIR& kf1 = kfs[i1];
    std::array<float, 3U> trans{
        kf0.translation[0U] + (kf1.translation[0U] - kf0.translation[0U]) * alpha,
        kf0.translation[1U] + (kf1.translation[1U] - kf0.translation[1U]) * alpha,
        kf0.translation[2U] + (kf1.translation[2U] - kf0.translation[2U]) * alpha,
    };
    if (track.joint_index > 0U &&
        std::fabs(trans[0U]) < 1.0e-6F &&
        std::fabs(trans[1U]) < 1.0e-6F &&
        std::fabs(trans[2U]) < 1.0e-6F)
    {
        trans = {
            bind_local.row_major[3U],
            bind_local.row_major[7U],
            bind_local.row_major[11U],
        };
    }

    return JointTrsPose{
        .translation = trans,
        .rotation_xyzw = SlerpQuaternionXyzw(kf0.rotation_xyzw, kf1.rotation_xyzw, alpha),
        .scale = {
            kf0.scale[0U] + (kf1.scale[0U] - kf0.scale[0U]) * alpha,
            kf0.scale[1U] + (kf1.scale[1U] - kf0.scale[1U]) * alpha,
            kf0.scale[2U] + (kf1.scale[2U] - kf0.scale[2U]) * alpha,
        },
    };
}

// [any thread; reentrant; zero-alloc] Evaluates blended local joint matrices
// between `from_clip` (at `from_time_seconds`) and `to_clip` (at `to_time_seconds`)
// using shortest-path quaternion slerp and linear translation/scale crossfade.
// Untracked joints retain `skeleton.joints[j].local_bind_transform`.
inline void EvaluateBlendedLocalMatrices(
    const asset::SkeletonIR& skeleton,
    const asset::CookedAnimationClipIR* const from_clip,
    const float from_time_seconds,
    const asset::CookedAnimationClipIR* const to_clip,
    const float to_time_seconds,
    const float blend_alpha_raw,
    const std::span<asset::Matrix4x4IR> out_local_matrices,
    const bool mirror_from_legs = false, const bool mirror_to_legs = false) noexcept
{
    const std::size_t joint_count = std::min<std::size_t>({
        skeleton.joints.size(),
        out_local_matrices.size(),
        static_cast<std::size_t>(asset::kMaximumSkeletonJoints),
    });
    if (joint_count == 0U)
        return;

    const float blend_alpha =
        std::isfinite(blend_alpha_raw) ? std::clamp(blend_alpha_raw, 0.0F, 1.0F) : 1.0F;

    std::array<std::int32_t, asset::kMaximumSkeletonJoints> from_track_by_joint{};
    std::array<std::int32_t, asset::kMaximumSkeletonJoints> to_track_by_joint{};
    from_track_by_joint.fill(-1);
    to_track_by_joint.fill(-1);

    const bool use_from =
        (from_clip != nullptr && !from_clip->tracks.empty() && blend_alpha < 1.0F);
    const bool use_to = (to_clip != nullptr && !to_clip->tracks.empty() && blend_alpha > 0.0F);

    if (use_from)
    {
        for (std::size_t ti = 0U; ti < from_clip->tracks.size(); ++ti)
        {
            const std::uint32_t j = from_clip->tracks[ti].joint_index;
            if (j < joint_count && !from_clip->tracks[ti].keyframes.empty())
                from_track_by_joint[j] = static_cast<std::int32_t>(ti);
        }
    }
    if (use_to)
    {
        for (std::size_t ti = 0U; ti < to_clip->tracks.size(); ++ti)
        {
            const std::uint32_t j = to_clip->tracks[ti].joint_index;
            if (j < joint_count && !to_clip->tracks[ti].keyframes.empty())
                to_track_by_joint[j] = static_cast<std::int32_t>(ti);
        }
    }

    const float from_sample_t =
        use_from ? detail::WrapClipTimeSeconds(from_time_seconds, from_clip->duration_seconds)
                 : 0.0F;
    const float to_sample_t =
        use_to ? detail::WrapClipTimeSeconds(to_time_seconds, to_clip->duration_seconds)
               : 0.0F;

    // Only the verified player leg layer requests reflection. Sample
    // the opposite limb with its own bind fallback before blending so
    // the outgoing and incoming poses can use different orientations.
    constexpr std::array<std::size_t, 21> opposite{
        0, 3, 2, 1, 6, 5, 4, 11, 8, 9, 10, 7, 16, 13, 14, 15, 12, 17, 18, 19, 20};
    for (std::size_t j = 0U; j < joint_count; ++j)
    {
        const auto partner = joint_count == opposite.size() ? opposite[j] : j;
        const asset::Matrix4x4IR& bind_local = skeleton.joints[j].local_bind_transform;
        const std::int32_t fi = from_track_by_joint[mirror_from_legs ? partner : j];
        const std::int32_t ti = to_track_by_joint[mirror_to_legs ? partner : j];
        const auto sample = [&](const asset::CookedAnimationTrackIR& track,
                                float time, bool reflect) noexcept {
            auto pose = SampleTrackJointTrs(track,
                skeleton.joints[track.joint_index].local_bind_transform, time);
            if (reflect && joint_count == opposite.size() && (j == 0U || partner != j))
            {
                // Conjugating the rotation by an X reflection negates
                // the Y and Z quaternion components, preserving scale.
                pose.translation[0] = -pose.translation[0];
                pose.rotation_xyzw[1] = -pose.rotation_xyzw[1];
                pose.rotation_xyzw[2] = -pose.rotation_xyzw[2];
            }
            return pose;
        };
        if (fi < 0 && ti < 0)
        {
            out_local_matrices[j] = bind_local;
            continue;
        }
        if (fi >= 0 && ti < 0 && blend_alpha <= 0.0F)
        {
            const JointTrsPose trs = sample(
                from_clip->tracks[static_cast<std::size_t>(fi)], from_sample_t, mirror_from_legs);
            out_local_matrices[j] = ComposeTrsMatrix4x4(trs);
            continue;
        }
        if (ti >= 0 && fi < 0 && blend_alpha >= 1.0F)
        {
            const JointTrsPose trs = sample(
                to_clip->tracks[static_cast<std::size_t>(ti)], to_sample_t, mirror_to_legs);
            out_local_matrices[j] = ComposeTrsMatrix4x4(trs);
            continue;
        }

        const JointTrsPose from_trs =
            (fi >= 0) ? sample(
                            from_clip->tracks[static_cast<std::size_t>(fi)],
                            from_sample_t, mirror_from_legs)
                      : DecomposeBindTransformTrs(bind_local);
        const JointTrsPose to_trs =
            (ti >= 0) ? sample(
                            to_clip->tracks[static_cast<std::size_t>(ti)],
                            to_sample_t, mirror_to_legs)
                      : DecomposeBindTransformTrs(bind_local);

        const JointTrsPose blended{
            .translation = {
                from_trs.translation[0U] +
                    (to_trs.translation[0U] - from_trs.translation[0U]) * blend_alpha,
                from_trs.translation[1U] +
                    (to_trs.translation[1U] - from_trs.translation[1U]) * blend_alpha,
                from_trs.translation[2U] +
                    (to_trs.translation[2U] - from_trs.translation[2U]) * blend_alpha,
            },
            .rotation_xyzw = SlerpQuaternionXyzw(
                from_trs.rotation_xyzw, to_trs.rotation_xyzw, blend_alpha),
            .scale = {
                from_trs.scale[0U] + (to_trs.scale[0U] - from_trs.scale[0U]) * blend_alpha,
                from_trs.scale[1U] + (to_trs.scale[1U] - from_trs.scale[1U]) * blend_alpha,
                from_trs.scale[2U] + (to_trs.scale[2U] - from_trs.scale[2U]) * blend_alpha,
            },
        };
        out_local_matrices[j] = ComposeTrsMatrix4x4(blended);
    }
}
// The observed player rig has two independent hip-to-toe chains. Its
// upper-body actions have exactly the complementary 13 tracks, including
// the root. Never infer missing legs from the track count alone.
inline constexpr std::array<std::size_t, 8> kPlayerLegJoints{1, 3, 4, 6, 7, 11, 12, 16};

[[nodiscard]] inline bool HasPlayerTracks(
    const asset::CookedAnimationClipIR& clip, const bool with_legs) noexcept
{
    if (clip.tracks.size() != (with_legs ? 21U : 13U) ||
        !std::isfinite(clip.duration_seconds) || clip.duration_seconds <= 0.0F)
        return false;
    std::uint32_t mask = 0;
    for (const auto& track : clip.tracks)
    {
        if (track.joint_index >= 21U || track.keyframes.empty())
            return false;
        mask |= 1U << track.joint_index;
    }
    std::uint32_t expected = (1U << 21U) - 1U;
    if (!with_legs)
        for (const auto j : kPlayerLegJoints)
            expected &= ~(1U << j);
    return mask == expected;
}

// The generic movement selector may return a positional fallback. Only
// explicitly upright locomotion with a complete rig can donate leg tracks.
[[nodiscard]] inline std::optional<std::size_t> SelectNpcAimStride(
    std::span<const asset::CookedAnimationClipIR> clips) noexcept
{
    static constexpr std::array<std::string_view, 4> move{"walk", "run", "jog", "move"};
    static constexpr std::array<std::string_view, 13> exclude{
        "dead", "death", "die", "fall", "prone", "crawl", "crouch",
        "duck", "kneel", "backward", "strafe", "turn", "ladder"};
    for (std::size_t i = 0; i < clips.size(); ++i)
    {
        const auto& clip = clips[i];
        if (clip.joint_count == 21U && HasPlayerTracks(clip, true) &&
            detail::ContainsAnyAsciiInsensitive(clip.clip_name, move) &&
            !detail::ContainsAnyAsciiInsensitive(clip.clip_name, exclude))
            return i;
    }
    return std::nullopt;
}

struct PlayerTravel
{
    float forward = 0.0F;
    float right = 0.0F;
    float speed = 0.0F;
};

// Use only the accepted planar movement of this physics step. Ignore tiny
// contact corrections and discontinuities larger than a plausible step.
[[nodiscard]] inline PlayerTravel MeasurePlayerTravel(float dx, float dy, float dt,
    float fx, float fy, float max_speed) noexcept
{
    if (!(dt > 0.0F && dt <= 0.25F && max_speed > 0.0F) ||
        !std::isfinite(max_speed) || !std::isfinite(fx) || !std::isfinite(fy))
        return {};
    const float speed = std::hypot(dx, dy) / dt;
    if (!(speed > 0.35F && speed <= max_speed * 1.1F + 0.35F))
        return {};
    return {(dx * fx + dy * fy) / dt, (dx * fy - dy * fx) / dt, speed};
}

[[nodiscard]] inline content::PlayerClipRole StrideRole(const PlayerTravel& travel,
    bool low, const content::PlayerClipSlots& slots, std::size_t previous) noexcept
{
    using Role = content::PlayerClipRole;
    const auto left = low ? Role::CrouchLeft : Role::Left;
    const auto right = low ? Role::CrouchRight : Role::Right;
    const bool lateral = slots.Find(left) == previous || slots.Find(right) == previous;
    // A small hysteresis band keeps sliding diagonally along a wall from
    // alternating clips on every simulation step.
    if (std::fabs(travel.right) > std::fabs(travel.forward) * (lateral ? 0.85F : 1.15F))
        return travel.right < 0.0F ? left : right;
    if (travel.forward < 0.0F)
        return low ? Role::CrouchReverse : Role::Reverse;
    if (!low && travel.speed >= (slots.Find(Role::Run) == previous ? 8.0F : 10.0F))
        return Role::Run;
    return low ? Role::CrouchMove : Role::Move;
}

// Keep the stride running when only the upper action changes. When
// returning to a full-body walk, resume that same point in the cycle.
[[nodiscard]] inline bool StepPlayerLegPose(ActorPoseBlendState& legs,
    ActorPoseBlendState& upper, std::span<const asset::CookedAnimationClipIR> clips,
    const content::PlayerClipSlots& slots, const bool moving, const bool crouching,
    const float dt, const PlayerTravel travel = {}) noexcept
{
    using Role = content::PlayerClipRole;
    const auto active = upper.active_clip_index;
    if (active >= clips.size() || !slots.Find(Role::Idle))
    {
        legs = {};
        return false;
    }
    const auto partial = [&](std::size_t index) {
        return index < clips.size() && (slots.Find(Role::RifleAim) == index ||
            slots.Find(Role::CrouchAim) == index || slots.Find(Role::SidearmAim) == index ||
            slots.Find(Role::Reload) == index) && HasPlayerTracks(clips[index], false);
    };
    const bool split = partial(active);
    auto donor = split
        ? slots.Find(crouching ? (moving ? Role::CrouchMove : Role::Crouch)
                               : (moving ? Role::Move : Role::Idle))
        : std::optional<std::size_t>{active};
    const auto usable = [&](std::optional<std::size_t> index) {
        return index && *index < clips.size() && HasPlayerTracks(clips[*index], true);
    };
    const bool stride = moving && travel.speed > 0.0F && std::isfinite(travel.speed) &&
        (split || slots.Find(Role::Move) == active || slots.Find(Role::CrouchMove) == active);
    bool mirrored = false;
    const auto slow = slots.Find(Role::Left);
    const auto fast = slots.Find(Role::Right);
    if (stride)
    {
        const auto role = StrideRole(travel, crouching, slots, legs.active_clip_index);
        // The mounted upright pair consists of a walking left strafe and
        // a running right strafe. Match gait by speed, then choose the side.
        if ((role == Role::Left || role == Role::Right) &&
            slow != fast && usable(slow) && usable(fast))
        {
            const bool running = travel.speed >=
                (legs.initialized && fast == legs.active_clip_index ? 8.0F : 10.0F);
            donor = running ? fast : slow;
            mirrored = running ? role == Role::Left : role == Role::Right;
        }
        else if (const auto requested = slots.Find(role); usable(requested))
            donor = requested;
    }
    if (split && moving && !usable(donor))
        donor = slots.Find(crouching ? Role::Crouch : Role::Idle);
    if (!usable(donor))
    {
        legs = {};
        return false;
    }

    const auto was = legs.active_clip_index;
    const auto time = legs.active_time_seconds;
    const bool initialized = legs.initialized;
    StepActorPoseBlend(legs, *donor, dt, kDefaultActorPoseBlendSeconds, mirrored);
    if (stride && initialized && std::isfinite(dt) && dt > 0.0F &&
        slots.Find(Role::Idle) != *donor && slots.Find(Role::Crouch) != *donor)
    {
        // Approximate ground travel per cycle in actor units. Cap cadence
        // independently of movement physics and keep the fade in real time.
        const float distance = slots.Find(Role::Run) == *donor ? 4.0F : 3.2F;
        const float cycles = std::clamp(travel.speed / distance, 0.15F, 2.5F);
        const float period = clips[*donor].duration_seconds;
        float phase = 0.0F;
        if (was < clips.size() && (slots.Find(Role::Move) == was ||
                slots.Find(Role::CrouchMove) == was || slow == was || fast == was ||
                (slots.stride_begin && was >= *slots.stride_begin)))
        {
            const float old_period = clips[was].duration_seconds;
            if (old_period > 0.0F)
                phase = detail::WrapClipTimeSeconds(time, old_period) / old_period;
        }
        legs.active_time_seconds = std::fmod(phase + dt * cycles, 1.0F) * period;
    }
    if (!split && active == *donor)
        upper.active_time_seconds = legs.active_time_seconds;
    return split || active != *donor ||
        (legs.has_previous && legs.previous_clip_index != upper.previous_clip_index) ||
        (upper.has_previous && partial(upper.previous_clip_index));
}

[[nodiscard]] inline bool HasPlayerHierarchy(const asset::SkeletonIR& skeleton) noexcept
{
    // Check the entire hierarchy: no torso or socket may inherit from a
    // replaced chain, even if every leg parent by itself looks correct.
    constexpr std::array<std::uint32_t, 20> parents{
        0, 0, 0, 1, 2, 3, 4, 5, 5, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 18};
    if (skeleton.joints.size() != 21U || skeleton.joints[0].parent_index)
        return false;
    for (std::size_t i = 0; i < parents.size(); ++i)
        if (skeleton.joints[i + 1].parent_index != parents[i])
            return false;
    return true;
}

inline void ApplyPlayerLegPose(const asset::SkeletonIR& skeleton,
    std::span<const asset::CookedAnimationClipIR> clips, const ActorPoseBlendState& legs,
    std::span<asset::Matrix4x4IR> local) noexcept
{
    if (!legs.initialized || legs.active_clip_index >= clips.size() ||
        (legs.has_previous && legs.previous_clip_index >= clips.size()) ||
        local.size() != 21U || !HasPlayerHierarchy(skeleton))
        return;
    std::array<asset::Matrix4x4IR, 21> lower{};
    EvaluateBlendedLocalMatrices(skeleton,
        legs.has_previous ? &clips[legs.previous_clip_index] : nullptr,
        legs.previous_time_seconds, &clips[legs.active_clip_index],
        legs.active_time_seconds, ComputeActorBlendAlpha(legs), lower,
        legs.previous_mirrored, legs.active_mirrored);

    // Express the walking hips in the action root's frame. Keep all upper
    // transforms, including the weapon sockets and root translation, intact.
    const auto& root = local[0].row_major;
    const auto& walk = lower[0].row_major;
    for (const auto hip : {1U, 3U})
    {
        const auto original = lower[hip].row_major;
        for (std::size_t r = 0; r < 3; ++r)
        {
            for (std::size_t c = 0; c < 4; ++c)
            {
                float value = 0.0F;
                for (std::size_t axis = 0; axis < 3; ++axis)
                    for (std::size_t k = 0; k < 3; ++k)
                        value += root[4 * axis + r] * walk[4 * axis + k] * original[4 * k + c];
                lower[hip].row_major[4 * r + c] = value;
            }
        }
    }
    for (auto j : kPlayerLegJoints)
        local[j] = lower[j];
}
} // namespace omega::gameplay
