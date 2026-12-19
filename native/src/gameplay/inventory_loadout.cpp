#include "omega/gameplay/inventory_loadout.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace omega::gameplay
{
namespace
{
[[nodiscard]] constexpr std::size_t SlotIndex(const LoadoutSlot slot) noexcept
{
    return static_cast<std::size_t>(slot);
}
} // namespace

std::string_view LoadoutSlotName(const LoadoutSlot slot) noexcept
{
    switch (slot)
    {
    case LoadoutSlot::Primary:
        return "primary";
    case LoadoutSlot::Sidearm:
        return "sidearm";
    case LoadoutSlot::Gadget:
        return "gadget";
    case LoadoutSlot::Consumable:
        return "consumable";
    }
    return "unknown";
}

std::string_view InventoryErrorName(const InventoryError error) noexcept
{
    switch (error)
    {
    case InventoryError::InvalidLoadout:
        return "invalid_loadout";
    case InventoryError::InvalidItemId:
        return "invalid_item_id";
    case InventoryError::InvalidSlot:
        return "invalid_slot";
    case InventoryError::InvalidSpec:
        return "invalid_spec";
    case InventoryError::InvalidQuantity:
        return "invalid_quantity";
    case InventoryError::DuplicateItemId:
        return "duplicate_item_id";
    case InventoryError::InventoryFull:
        return "inventory_full";
    case InventoryError::ItemNotFound:
        return "item_not_found";
    case InventoryError::NotEquipped:
        return "not_equipped";
    case InventoryError::NotFireable:
        return "not_fireable";
    case InventoryError::EmptyMagazine:
        return "empty_magazine";
    case InventoryError::MagazineFull:
        return "magazine_full";
    case InventoryError::NoReserveAmmo:
        return "no_reserve_ammo";
    case InventoryError::EmptyConsumable:
        return "empty_consumable";
    case InventoryError::Overflow:
        return "overflow";
    }
    return "unknown";
}

bool IsItemSpecValid(const InventoryItemSpec& spec) noexcept
{
    if (spec.item_id == 0U || !IsValidLoadoutSlot(spec.slot))
    {
        return false;
    }
    if (spec.magazine_capacity > kMaxAmmoCapacity ||
        spec.max_reserve_ammo > kMaxAmmoCapacity ||
        spec.max_uses > kMaxItemUses)
    {
        return false;
    }
    if (!std::isfinite(spec.base_damage) || spec.base_damage < 0.0F)
    {
        return false;
    }
    if (!std::isfinite(spec.fire_interval_seconds) || spec.fire_interval_seconds < 0.0F ||
        spec.fire_interval_seconds > kMaxFireIntervalSeconds)
    {
        return false;
    }
    if (!std::isfinite(spec.spread_radians) || spec.spread_radians < 0.0F ||
        spec.spread_radians > kMaxSpreadRadians)
    {
        return false;
    }
    if (!std::isfinite(spec.recoil_kick_radians) || spec.recoil_kick_radians < 0.0F ||
        spec.recoil_kick_radians > kMaxRecoilKickRadians)
    {
        return false;
    }
    if (!std::isfinite(spec.effective_range) || !(spec.effective_range > 0.0F) ||
        spec.effective_range > kMaxEffectiveRange)
    {
        return false;
    }
    // An item must have at least one bounded capability (ammo or uses).
    if (spec.magazine_capacity == 0U && spec.max_uses == 0U)
    {
        return false;
    }
    // Reserve ammo without a magazine cannot be loaded.
    if (spec.magazine_capacity == 0U && spec.max_reserve_ammo > 0U)
    {
        return false;
    }
    return true;
}

bool IsItemValid(const InventoryItem& item) noexcept
{
    if (!IsItemSpecValid(item.spec))
    {
        return false;
    }
    if (item.magazine_ammo > item.spec.magazine_capacity ||
        item.reserve_ammo > item.spec.max_reserve_ammo ||
        item.uses_remaining > item.spec.max_uses)
    {
        return false;
    }
    return true;
}

bool IsLoadoutValid(const InventoryLoadout& loadout) noexcept
{
    if (loadout.count > kMaxInventoryItems || !IsValidLoadoutSlot(loadout.active_slot))
    {
        return false;
    }

    for (std::size_t i = 0U; i < loadout.count; ++i)
    {
        if (!IsItemValid(loadout.items[i]))
        {
            return false;
        }
        for (std::size_t j = i + 1U; j < loadout.count; ++j)
        {
            if (loadout.items[i].spec.item_id == loadout.items[j].spec.item_id)
            {
                return false;
            }
        }
    }

    for (std::size_t slot_index = 0U; slot_index < kLoadoutSlotCount; ++slot_index)
    {
        const std::optional<std::uint16_t> equipped = loadout.equipped_by_slot[slot_index];
        if (!equipped.has_value())
        {
            continue;
        }
        if (*equipped == 0U)
        {
            return false;
        }
        bool matched = false;
        for (std::size_t i = 0U; i < loadout.count; ++i)
        {
            if (loadout.items[i].spec.item_id == *equipped)
            {
                if (SlotIndex(loadout.items[i].spec.slot) != slot_index)
                {
                    return false;
                }
                matched = true;
                break;
            }
        }
        if (!matched)
        {
            return false;
        }
    }

    return true;
}

std::optional<std::size_t> FindItemIndex(
    const InventoryLoadout& loadout, const std::uint16_t item_id) noexcept
{
    if (item_id == 0U || loadout.count > kMaxInventoryItems)
    {
        return std::nullopt;
    }
    for (std::size_t i = 0U; i < loadout.count; ++i)
    {
        if (loadout.items[i].spec.item_id == item_id)
        {
            return i;
        }
    }
    return std::nullopt;
}

std::optional<InventoryItem> GetEquippedItem(
    const InventoryLoadout& loadout, const LoadoutSlot slot) noexcept
{
    if (!IsLoadoutValid(loadout) || !IsValidLoadoutSlot(slot))
    {
        return std::nullopt;
    }
    const std::optional<std::uint16_t> id = loadout.equipped_by_slot[SlotIndex(slot)];
    if (!id.has_value())
    {
        return std::nullopt;
    }
    const std::optional<std::size_t> idx = FindItemIndex(loadout, *id);
    if (!idx.has_value())
    {
        return std::nullopt;
    }
    return loadout.items[*idx];
}

std::optional<InventoryItem> GetActiveItem(const InventoryLoadout& loadout) noexcept
{
    return GetEquippedItem(loadout, loadout.active_slot);
}

std::expected<InventoryLoadout, InventoryError> PickupItem(
    InventoryLoadout loadout, const InventoryItem& item) noexcept
{
    if (!IsLoadoutValid(loadout))
    {
        return std::unexpected(InventoryError::InvalidLoadout);
    }
    if (item.spec.item_id == 0U)
    {
        return std::unexpected(InventoryError::InvalidItemId);
    }
    if (!IsValidLoadoutSlot(item.spec.slot))
    {
        return std::unexpected(InventoryError::InvalidSlot);
    }
    if (!IsItemSpecValid(item.spec))
    {
        return std::unexpected(InventoryError::InvalidSpec);
    }
    if (!IsItemValid(item))
    {
        return std::unexpected(InventoryError::InvalidQuantity);
    }
    if (FindItemIndex(loadout, item.spec.item_id).has_value())
    {
        return std::unexpected(InventoryError::DuplicateItemId);
    }
    if (loadout.count >= kMaxInventoryItems)
    {
        return std::unexpected(InventoryError::InventoryFull);
    }

    loadout.items[loadout.count] = item;
    ++loadout.count;
    return loadout;
}

std::expected<InventoryLoadout, InventoryError> DropItem(
    InventoryLoadout loadout, const std::uint16_t item_id) noexcept
{
    if (!IsLoadoutValid(loadout))
    {
        return std::unexpected(InventoryError::InvalidLoadout);
    }
    if (item_id == 0U)
    {
        return std::unexpected(InventoryError::InvalidItemId);
    }
    const std::optional<std::size_t> index = FindItemIndex(loadout, item_id);
    if (!index.has_value())
    {
        return std::unexpected(InventoryError::ItemNotFound);
    }

    const std::size_t slot_index = SlotIndex(loadout.items[*index].spec.slot);
    if (loadout.equipped_by_slot[slot_index] == item_id)
    {
        loadout.equipped_by_slot[slot_index].reset();
    }

    for (std::size_t i = *index + 1U; i < loadout.count; ++i)
    {
        loadout.items[i - 1U] = loadout.items[i];
    }
    --loadout.count;
    loadout.items[loadout.count] = InventoryItem{};
    return loadout;
}

std::expected<InventoryLoadout, InventoryError> EquipItem(
    InventoryLoadout loadout, const std::uint16_t item_id) noexcept
{
    if (!IsLoadoutValid(loadout))
    {
        return std::unexpected(InventoryError::InvalidLoadout);
    }
    if (item_id == 0U)
    {
        return std::unexpected(InventoryError::InvalidItemId);
    }
    const std::optional<std::size_t> index = FindItemIndex(loadout, item_id);
    if (!index.has_value())
    {
        return std::unexpected(InventoryError::ItemNotFound);
    }

    const LoadoutSlot slot = loadout.items[*index].spec.slot;
    loadout.equipped_by_slot[SlotIndex(slot)] = item_id;
    loadout.active_slot = slot;
    return loadout;
}

std::expected<InventoryLoadout, InventoryError> SelectActiveSlot(
    InventoryLoadout loadout, const LoadoutSlot slot) noexcept
{
    if (!IsLoadoutValid(loadout))
    {
        return std::unexpected(InventoryError::InvalidLoadout);
    }
    if (!IsValidLoadoutSlot(slot))
    {
        return std::unexpected(InventoryError::InvalidSlot);
    }
    if (!loadout.equipped_by_slot[SlotIndex(slot)].has_value())
    {
        return std::unexpected(InventoryError::NotEquipped);
    }
    loadout.active_slot = slot;
    return loadout;
}

std::expected<FireWeaponResult, InventoryError> FireActiveWeapon(
    InventoryLoadout loadout) noexcept
{
    if (!IsLoadoutValid(loadout))
    {
        return std::unexpected(InventoryError::InvalidLoadout);
    }
    const std::optional<std::uint16_t> id =
        loadout.equipped_by_slot[SlotIndex(loadout.active_slot)];
    if (!id.has_value())
    {
        return std::unexpected(InventoryError::NotEquipped);
    }
    const std::optional<std::size_t> index = FindItemIndex(loadout, *id);
    if (!index.has_value())
    {
        return std::unexpected(InventoryError::InvalidLoadout);
    }

    InventoryItem& item = loadout.items[*index];
    if (item.spec.magazine_capacity == 0U)
    {
        return std::unexpected(InventoryError::NotFireable);
    }
    if (item.magazine_ammo == 0U)
    {
        return std::unexpected(InventoryError::EmptyMagazine);
    }

    --item.magazine_ammo;
    const float damage = item.spec.base_damage;
    const std::uint16_t remaining = item.magazine_ammo;
    return FireWeaponResult{
        .loadout = loadout,
        .item_id = *id,
        .damage = damage,
        .magazine_remaining = remaining,
    };
}

std::expected<ReloadWeaponResult, InventoryError> ReloadActiveWeapon(
    InventoryLoadout loadout) noexcept
{
    if (!IsLoadoutValid(loadout))
    {
        return std::unexpected(InventoryError::InvalidLoadout);
    }
    const std::optional<std::uint16_t> id =
        loadout.equipped_by_slot[SlotIndex(loadout.active_slot)];
    if (!id.has_value())
    {
        return std::unexpected(InventoryError::NotEquipped);
    }
    const std::optional<std::size_t> index = FindItemIndex(loadout, *id);
    if (!index.has_value())
    {
        return std::unexpected(InventoryError::InvalidLoadout);
    }

    InventoryItem& item = loadout.items[*index];
    if (item.spec.magazine_capacity == 0U)
    {
        return std::unexpected(InventoryError::NotFireable);
    }
    if (item.magazine_ammo >= item.spec.magazine_capacity)
    {
        return std::unexpected(InventoryError::MagazineFull);
    }
    if (item.reserve_ammo == 0U)
    {
        return std::unexpected(InventoryError::NoReserveAmmo);
    }

    const std::uint16_t needed =
        static_cast<std::uint16_t>(item.spec.magazine_capacity - item.magazine_ammo);
    const std::uint16_t loaded = std::min(needed, item.reserve_ammo);
    item.magazine_ammo = static_cast<std::uint16_t>(item.magazine_ammo + loaded);
    item.reserve_ammo = static_cast<std::uint16_t>(item.reserve_ammo - loaded);
    const std::uint16_t mag_after = item.magazine_ammo;
    const std::uint16_t res_after = item.reserve_ammo;

    return ReloadWeaponResult{
        .loadout = loadout,
        .item_id = *id,
        .rounds_loaded = loaded,
        .magazine_ammo = mag_after,
        .reserve_remaining = res_after,
    };
}

std::expected<InventoryLoadout, InventoryError> AddReserveAmmo(
    InventoryLoadout loadout, const std::uint16_t item_id,
    const std::uint16_t amount) noexcept
{
    if (!IsLoadoutValid(loadout))
    {
        return std::unexpected(InventoryError::InvalidLoadout);
    }
    if (item_id == 0U)
    {
        return std::unexpected(InventoryError::InvalidItemId);
    }
    if (amount == 0U)
    {
        return std::unexpected(InventoryError::InvalidQuantity);
    }
    const std::optional<std::size_t> index = FindItemIndex(loadout, item_id);
    if (!index.has_value())
    {
        return std::unexpected(InventoryError::ItemNotFound);
    }

    InventoryItem& item = loadout.items[*index];
    if (item.spec.magazine_capacity == 0U || item.spec.max_reserve_ammo == 0U)
    {
        return std::unexpected(InventoryError::NotFireable);
    }
    const std::uint32_t updated =
        static_cast<std::uint32_t>(item.reserve_ammo) + static_cast<std::uint32_t>(amount);
    if (updated > static_cast<std::uint32_t>(item.spec.max_reserve_ammo))
    {
        return std::unexpected(InventoryError::Overflow);
    }
    item.reserve_ammo = static_cast<std::uint16_t>(updated);
    return loadout;
}

std::expected<ConsumeItemResult, InventoryError> ConsumeItem(
    InventoryLoadout loadout, const std::uint16_t item_id,
    const std::uint16_t amount) noexcept
{
    if (!IsLoadoutValid(loadout))
    {
        return std::unexpected(InventoryError::InvalidLoadout);
    }
    if (item_id == 0U)
    {
        return std::unexpected(InventoryError::InvalidItemId);
    }
    if (amount == 0U)
    {
        return std::unexpected(InventoryError::InvalidQuantity);
    }
    const std::optional<std::size_t> index = FindItemIndex(loadout, item_id);
    if (!index.has_value())
    {
        return std::unexpected(InventoryError::ItemNotFound);
    }

    InventoryItem& item = loadout.items[*index];
    if (item.spec.max_uses == 0U)
    {
        return std::unexpected(InventoryError::InvalidSpec);
    }
    if (item.uses_remaining < amount)
    {
        return std::unexpected(InventoryError::EmptyConsumable);
    }

    item.uses_remaining = static_cast<std::uint16_t>(item.uses_remaining - amount);
    const std::uint16_t remaining = item.uses_remaining;
    return ConsumeItemResult{
        .loadout = loadout,
        .item_id = item_id,
        .uses_remaining = remaining,
    };
}
} // namespace omega::gameplay
