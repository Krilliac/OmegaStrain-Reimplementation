#pragma once

#include "omega/gameplay/character_controller.h"
#include "omega/gameplay/combat.h"
#include "omega/gameplay/inventory_loadout.h"
#include "omega/profiles/campaign_progress.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace omega::app
{
// Project-owned tactical gameplay session composing bounded InventoryLoadout,
// CharacterState, HealthState, and CampaignProgressStore persistence outside
// the --3d-sandbox diagnostic arena. Pure clean-room composition: zero SDL
// dependencies, zero retail weapon/character/campaign identities, and zero
// claims of retail behavior parity.

inline constexpr std::uint16_t kTacticalPrimaryItemId = 101U;
inline constexpr std::uint16_t kTacticalSidearmItemId = 102U;
inline constexpr std::uint16_t kTacticalGadgetItemId = 103U;

inline constexpr float kTacticalBaseMoveSpeed = 40.0F;
inline constexpr float kTacticalCrouchSpeedScale = 0.55F;
inline constexpr float kTacticalSprintSpeedScale = 1.45F;
inline constexpr float kTacticalGadgetHealAmount = 25.0F;
inline constexpr float kTacticalMaxHitpoints = 100.0F;
inline constexpr std::uint32_t kTacticalMaxStepMilliseconds = 250U;

struct TacticalStepInput
{
    bool select_primary = false;
    bool select_sidearm = false;
    bool fire_pressed = false;
    bool reload_pressed = false;
    bool use_gadget_pressed = false;
    float move_forward = 0.0F;
    float move_right = 0.0F;
    bool jump_pressed = false;
    bool sprint_held = false;
    bool crouch_held = false;
    bool interact_pressed = false;
    std::uint32_t step_ms = 16U;
};

struct TacticalStepResult
{
    bool fired = false;
    bool dry_fire = false;
    bool reloaded = false;
    bool slot_changed = false;
    bool gadget_used = false;

    [[nodiscard]] bool operator==(const TacticalStepResult&) const = default;
};

// Externally serialized on the owning game/UI thread. Value-owned state with
// zero heap allocation during Initialize/Step.
class TacticalGameplaySession final
{
public:
    gameplay::InventoryLoadout loadout{};
    gameplay::CharacterState character{};
    gameplay::HealthState health{};
    std::uint32_t shots_fired = 0U;
    std::uint32_t reloads = 0U;
    std::uint32_t items_used = 0U;
    std::uint32_t mission_elapsed_ms = 0U;
    float fire_cooldown_seconds = 0.0F;
    bool mission_completed = false;
    bool active = false;
    bool crouching = false;
    bool sprinting = false;

    void Initialize(
        const std::array<float, 3>& spawn_position = {0.0F, 0.0F, 0.0F}) noexcept
    {
        loadout = {};
        character = {};
        health = gameplay::HealthState{.hitpoints = kTacticalMaxHitpoints, .alive = true};
        shots_fired = 0U;
        reloads = 0U;
        items_used = 0U;
        mission_elapsed_ms = 0U;
        fire_cooldown_seconds = 0.0F;
        mission_completed = false;
        active = false;
        crouching = false;
        sprinting = false;

        character.position = {
            .x = std::isfinite(spawn_position[0]) ? spawn_position[0] : 0.0F,
            .y = std::isfinite(spawn_position[1]) ? spawn_position[1] : 0.0F,
            .z = std::isfinite(spawn_position[2]) ? spawn_position[2] : 0.0F,
        };
        character.velocity = {};
        character.grounded = true;

        const gameplay::InventoryItem primary_item{
            .spec =
                gameplay::InventoryItemSpec{
                    .item_id = kTacticalPrimaryItemId,
                    .slot = gameplay::LoadoutSlot::Primary,
                    .magazine_capacity = 30U,
                    .max_reserve_ammo = 240U,
                    .max_uses = 0U,
                    .base_damage = 22.0F,
                },
            .magazine_ammo = 30U,
            .reserve_ammo = 120U,
            .uses_remaining = 0U,
        };
        const gameplay::InventoryItem sidearm_item{
            .spec =
                gameplay::InventoryItemSpec{
                    .item_id = kTacticalSidearmItemId,
                    .slot = gameplay::LoadoutSlot::Sidearm,
                    .magazine_capacity = 12U,
                    .max_reserve_ammo = 96U,
                    .max_uses = 0U,
                    .base_damage = 16.0F,
                },
            .magazine_ammo = 12U,
            .reserve_ammo = 48U,
            .uses_remaining = 0U,
        };
        const gameplay::InventoryItem gadget_item{
            .spec =
                gameplay::InventoryItemSpec{
                    .item_id = kTacticalGadgetItemId,
                    .slot = gameplay::LoadoutSlot::Gadget,
                    .magazine_capacity = 0U,
                    .max_reserve_ammo = 0U,
                    .max_uses = 3U,
                    .base_damage = 0.0F,
                },
            .magazine_ammo = 0U,
            .reserve_ammo = 0U,
            .uses_remaining = 3U,
        };

        auto built = gameplay::PickupItem(loadout, primary_item);
        if (!built)
            return;
        built = gameplay::EquipItem(*built, kTacticalPrimaryItemId);
        if (!built)
            return;
        built = gameplay::PickupItem(*built, sidearm_item);
        if (!built)
            return;
        built = gameplay::EquipItem(*built, kTacticalSidearmItemId);
        if (!built)
            return;
        built = gameplay::PickupItem(*built, gadget_item);
        if (!built)
            return;
        built = gameplay::EquipItem(*built, kTacticalGadgetItemId);
        if (!built)
            return;
        built = gameplay::SelectActiveSlot(*built, gameplay::LoadoutSlot::Primary);
        if (!built)
            return;

        loadout = *built;
        active = gameplay::IsLoadoutValid(loadout);
    }

    [[nodiscard]] bool ConfigureWeaponSpecs(
        const gameplay::InventoryItemSpec& primary_spec,
        const gameplay::InventoryItemSpec& sidearm_spec) noexcept
    {
        if (!gameplay::IsLoadoutValid(loadout))
            return false;

        const std::optional<std::uint16_t> primary_id =
            loadout.equipped_by_slot[static_cast<std::size_t>(gameplay::LoadoutSlot::Primary)];
        const std::optional<std::uint16_t> sidearm_id =
            loadout.equipped_by_slot[static_cast<std::size_t>(gameplay::LoadoutSlot::Sidearm)];
        if (!primary_id.has_value() || !sidearm_id.has_value())
            return false;

        const std::optional<std::size_t> primary_idx =
            gameplay::FindItemIndex(loadout, *primary_id);
        const std::optional<std::size_t> sidearm_idx =
            gameplay::FindItemIndex(loadout, *sidearm_id);
        if (!primary_idx.has_value() || !sidearm_idx.has_value() ||
            *primary_idx == *sidearm_idx)
        {
            return false;
        }

        gameplay::InventoryItemSpec resolved_primary = primary_spec;
        resolved_primary.item_id = *primary_id;
        resolved_primary.slot = gameplay::LoadoutSlot::Primary;

        gameplay::InventoryItemSpec resolved_sidearm = sidearm_spec;
        resolved_sidearm.item_id = *sidearm_id;
        resolved_sidearm.slot = gameplay::LoadoutSlot::Sidearm;

        if (resolved_primary.magazine_capacity == 0U || resolved_primary.max_uses != 0U ||
            resolved_sidearm.magazine_capacity == 0U || resolved_sidearm.max_uses != 0U ||
            !gameplay::IsItemSpecValid(resolved_primary) ||
            !gameplay::IsItemSpecValid(resolved_sidearm))
        {
            return false;
        }

        const std::uint16_t primary_mag = resolved_primary.magazine_capacity;
        const std::uint16_t primary_res = static_cast<std::uint16_t>(std::min<std::uint32_t>(
            resolved_primary.max_reserve_ammo,
            static_cast<std::uint32_t>(resolved_primary.magazine_capacity) * 4U));

        const std::uint16_t sidearm_mag = resolved_sidearm.magazine_capacity;
        const std::uint16_t sidearm_res = static_cast<std::uint16_t>(std::min<std::uint32_t>(
            resolved_sidearm.max_reserve_ammo,
            static_cast<std::uint32_t>(resolved_sidearm.magazine_capacity) * 4U));

        gameplay::InventoryLoadout candidate = loadout;
        candidate.items[*primary_idx] = gameplay::InventoryItem{
            .spec = resolved_primary,
            .magazine_ammo = primary_mag,
            .reserve_ammo = primary_res,
            .uses_remaining = 0U,
        };
        candidate.items[*sidearm_idx] = gameplay::InventoryItem{
            .spec = resolved_sidearm,
            .magazine_ammo = sidearm_mag,
            .reserve_ammo = sidearm_res,
            .uses_remaining = 0U,
        };
        if (!gameplay::IsLoadoutValid(candidate))
            return false;

        loadout = candidate;
        fire_cooldown_seconds = 0.0F;
        return true;
    }

    [[nodiscard]] TacticalStepResult Step(
        const TacticalStepInput& input,
        const std::span<const gameplay::CollisionTriangle> triangles = {}) noexcept
    {
        TacticalStepResult result{};
        if (!active || !health.alive)
            return result;

        constexpr std::uint32_t kMaxU32 = std::numeric_limits<std::uint32_t>::max();
        mission_elapsed_ms = (input.step_ms > kMaxU32 - mission_elapsed_ms)
                                 ? kMaxU32
                                 : (mission_elapsed_ms + input.step_ms);

        crouching = input.crouch_held;
        sprinting = input.sprint_held && !input.crouch_held;

        const float dt =
            static_cast<float>(std::min(input.step_ms, kTacticalMaxStepMilliseconds)) / 1000.0F;
        if (!std::isfinite(fire_cooldown_seconds) || fire_cooldown_seconds <= 0.0F)
        {
            fire_cooldown_seconds = 0.0F;
        }
        else
        {
            const float remaining_cd = fire_cooldown_seconds - dt;
            fire_cooldown_seconds = (remaining_cd > 0.0F) ? remaining_cd : 0.0F;
        }
        const float fwd =
            std::isfinite(input.move_forward) ? std::clamp(input.move_forward, -1.0F, 1.0F) : 0.0F;
        const float right =
            std::isfinite(input.move_right) ? std::clamp(input.move_right, -1.0F, 1.0F) : 0.0F;
        const float magnitude = std::min(1.0F, std::hypot(right, fwd));
        const float stance_scale =
            crouching ? kTacticalCrouchSpeedScale
                      : (sprinting ? kTacticalSprintSpeedScale : 1.0F);

        gameplay::CharacterControllerParams params{};
        params.move_speed = kTacticalBaseMoveSpeed * stance_scale * magnitude;
        if (triangles.empty())
        {
            // The standalone flat session has no vertical motion. A restored
            // velocity would otherwise carry the grounded player through the plane.
            character.velocity.z = 0.0F;
            params.gravity = 0.0F;
            params.jump_speed = 0.0F;
        }
        else
        {
            params.gravity = 30.0F;
            params.jump_speed = 14.0F;
        }
        const gameplay::CharacterInput char_input{
            .move = {.x = right, .y = fwd, .z = 0.0F},
            .jump_requested = input.jump_pressed && !crouching,
        };
        character = gameplay::StepCharacter(character, char_input, params, triangles, dt);
        if (triangles.empty())
            character.grounded = true;

        if (input.select_primary)
        {
            if (loadout.active_slot != gameplay::LoadoutSlot::Primary)
            {
                if (const auto selected =
                        gameplay::SelectActiveSlot(loadout, gameplay::LoadoutSlot::Primary))
                {
                    loadout = *selected;
                    result.slot_changed = true;
                    fire_cooldown_seconds = 0.0F;
                }
            }
        }
        else if (input.select_sidearm)
        {
            if (loadout.active_slot != gameplay::LoadoutSlot::Sidearm)
            {
                if (const auto selected =
                        gameplay::SelectActiveSlot(loadout, gameplay::LoadoutSlot::Sidearm))
                {
                    loadout = *selected;
                    result.slot_changed = true;
                    fire_cooldown_seconds = 0.0F;
                }
            }
        }

        if (input.fire_pressed && !(fire_cooldown_seconds > 0.0F))
        {
            if (const auto fired = gameplay::FireActiveWeapon(loadout))
            {
                loadout = fired->loadout;
                if (shots_fired < kMaxU32)
                    ++shots_fired;
                result.fired = true;
                fire_cooldown_seconds = 0.0F;
                if (const auto active_item = gameplay::GetActiveItem(loadout))
                {
                    if (std::isfinite(active_item->spec.fire_interval_seconds) &&
                        active_item->spec.fire_interval_seconds > 0.0F)
                    {
                        fire_cooldown_seconds = std::min(
                            active_item->spec.fire_interval_seconds,
                            gameplay::kMaxFireIntervalSeconds);
                    }
                }
            }
            else if (fired.error() == gameplay::InventoryError::EmptyMagazine)
            {
                result.dry_fire = true;
            }
        }

        if (input.reload_pressed)
        {
            if (const auto reloaded = gameplay::ReloadActiveWeapon(loadout))
            {
                loadout = reloaded->loadout;
                if (reloads < kMaxU32)
                    ++reloads;
                result.reloaded = true;
                fire_cooldown_seconds = 0.0F;
            }
        }

        if (input.use_gadget_pressed)
        {
            if (const auto gadget =
                    gameplay::GetEquippedItem(loadout, gameplay::LoadoutSlot::Gadget))
            {
                if (const auto used = gameplay::ConsumeItem(loadout, gadget->spec.item_id, 1U))
                {
                    loadout = used->loadout;
                    if (items_used < kMaxU32)
                        ++items_used;
                    result.gadget_used = true;
                    if (std::isfinite(health.hitpoints))
                    {
                        health.hitpoints = std::min(
                            kTacticalMaxHitpoints, health.hitpoints + kTacticalGadgetHealAmount);
                    }
                }
            }
        }

        return result;
    }

    // [owning persistence/game thread] Persists Completed status, unioned
    // checkpoint_mask, and minimum nonzero best_time_milliseconds for
    // `mission_slot` (< 64) under the specified profile and character.
    [[nodiscard]] std::expected<void, std::string> RecordMissionCompletion(
        profiles::CampaignProgressStore& store,
        const profiles::ProfileId profile_id,
        const profiles::CharacterId character_id,
        const std::uint16_t mission_slot,
        const std::uint32_t checkpoint_mask,
        const std::uint64_t updated_unix_milliseconds = 0U)
    {
        if (mission_slot >= profiles::kCampaignProgressMaxMissions)
            return std::unexpected(std::string("mission slot is out of bounds (must be < 64)"));

        const auto loaded = store.Load(profile_id, character_id);
        if (!loaded)
        {
            return std::unexpected(
                std::string(profiles::CampaignProgressErrorCodeName(loaded.error().code)));
        }

        profiles::CampaignProgress progress =
            loaded->has_value() ? (*loaded)->progress : profiles::CampaignProgress{};
        const std::optional<std::uint64_t> expected_revision =
            loaded->has_value() ? std::optional<std::uint64_t>((*loaded)->revision) : std::nullopt;

        profiles::MissionProgressRecord* target = nullptr;
        for (profiles::MissionProgressRecord& existing : progress.missions)
        {
            if (existing.mission_slot == mission_slot)
            {
                target = &existing;
                break;
            }
        }
        if (target == nullptr)
        {
            if (progress.missions.size() >= profiles::kCampaignProgressMaxMissions)
            {
                return std::unexpected(
                    std::string("campaign progress mission table is full"));
            }
            progress.missions.push_back(profiles::MissionProgressRecord{
                .mission_slot = mission_slot,
                .status = profiles::MissionProgressStatus::Completed,
                .best_score = 0U,
                .best_time_milliseconds = 0U,
                .checkpoint_mask = 0U,
            });
            target = &progress.missions.back();
        }

        target->status = profiles::MissionProgressStatus::Completed;
        target->checkpoint_mask |= checkpoint_mask;
        if (mission_elapsed_ms > 0U &&
            (target->best_time_milliseconds == 0U ||
                mission_elapsed_ms < target->best_time_milliseconds))
        {
            target->best_time_milliseconds = mission_elapsed_ms;
        }
        if (updated_unix_milliseconds > progress.updated_unix_milliseconds)
            progress.updated_unix_milliseconds = updated_unix_milliseconds;

        const auto saved =
            store.Save(profile_id, character_id, std::move(progress), expected_revision);
        if (!saved)
        {
            return std::unexpected(
                std::string(profiles::CampaignProgressErrorCodeName(saved.error().code)));
        }
        mission_completed = true;
        return {};
    }

    // [any thread; reentrant] Returns sanitized recoil kick (radians) for the
    // currently active equipped item, or 0.0F when unequipped/non-finite.
    [[nodiscard]] float ActiveWeaponRecoilKickRadians() const noexcept
    {
        const auto item = gameplay::GetActiveItem(loadout);
        if (!item.has_value() || !std::isfinite(item->spec.recoil_kick_radians) ||
            item->spec.recoil_kick_radians <= 0.0F)
        {
            return 0.0F;
        }
        return std::min(item->spec.recoil_kick_radians, gameplay::kMaxRecoilKickRadians);
    }
};
} // namespace omega::app
