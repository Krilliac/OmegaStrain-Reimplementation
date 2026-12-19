#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>

namespace omega::gameplay
{
// Project-owned bounded inventory and tactical loadout state machine for the
// native simulation. All slot classes, capacities, and transitions are
// project-designed; this module contains no retail weapon, item, or character
// identities and asserts no retail gameplay parity.
//
// Pure value semantics: fixed capacity, zero heap allocation, deterministic,
// and fail-closed on every invalid, overflowing, negative, or non-finite input.

inline constexpr std::size_t kMaxInventoryItems = 16U;
inline constexpr std::size_t kLoadoutSlotCount = 4U;
inline constexpr std::uint16_t kMaxAmmoCapacity = 10'000U;
inline constexpr std::uint16_t kMaxItemUses = 999U;
inline constexpr float kMaxFireIntervalSeconds = 10.0F;
inline constexpr float kMaxSpreadRadians = 1.0F;
inline constexpr float kMaxRecoilKickRadians = 1.0F;
inline constexpr float kMaxEffectiveRange = 10'000.0F;
inline constexpr float kDefaultEffectiveRange = 400.0F;

enum class LoadoutSlot : std::uint8_t
{
    Primary = 0U,
    Sidearm = 1U,
    Gadget = 2U,
    Consumable = 3U,
};

[[nodiscard]] constexpr bool IsValidLoadoutSlot(const LoadoutSlot slot) noexcept
{
    return static_cast<std::uint8_t>(slot) < kLoadoutSlotCount;
}

[[nodiscard]] std::string_view LoadoutSlotName(LoadoutSlot slot) noexcept;

enum class InventoryError : std::uint8_t
{
    InvalidLoadout = 0U,
    InvalidItemId = 1U,
    InvalidSlot = 2U,
    InvalidSpec = 3U,
    InvalidQuantity = 4U,
    DuplicateItemId = 5U,
    InventoryFull = 6U,
    ItemNotFound = 7U,
    NotEquipped = 8U,
    NotFireable = 9U,
    EmptyMagazine = 10U,
    MagazineFull = 11U,
    NoReserveAmmo = 12U,
    EmptyConsumable = 13U,
    Overflow = 14U,
};

[[nodiscard]] std::string_view InventoryErrorName(InventoryError error) noexcept;

// Static, caller-authored item template. Every numeric bound must stay within
// the project ceilings and base_damage must be finite and non-negative.
struct InventoryItemSpec
{
    std::uint16_t item_id = 0U;
    LoadoutSlot slot = LoadoutSlot::Primary;
    std::uint16_t magazine_capacity = 0U;
    std::uint16_t max_reserve_ammo = 0U;
    std::uint16_t max_uses = 0U;
    float base_damage = 0.0F;
    float fire_interval_seconds = 0.0F;
    float spread_radians = 0.0F;
    float effective_range = 400.0F;
    float recoil_kick_radians = 0.0F;

    [[nodiscard]] bool operator==(const InventoryItemSpec&) const = default;
};

// One carried item instance inside InventoryLoadout.
struct InventoryItem
{
    InventoryItemSpec spec{};
    std::uint16_t magazine_ammo = 0U;
    std::uint16_t reserve_ammo = 0U;
    std::uint16_t uses_remaining = 0U;

    [[nodiscard]] bool operator==(const InventoryItem&) const = default;
};

// Snapshot-comparable bounded inventory and per-slot equipped selection.
struct InventoryLoadout
{
    std::array<InventoryItem, kMaxInventoryItems> items{};
    std::uint8_t count = 0U;
    std::array<std::optional<std::uint16_t>, kLoadoutSlotCount> equipped_by_slot{};
    LoadoutSlot active_slot = LoadoutSlot::Primary;

    [[nodiscard]] bool operator==(const InventoryLoadout&) const = default;
};

struct FireWeaponResult
{
    InventoryLoadout loadout{};
    std::uint16_t item_id = 0U;
    float damage = 0.0F;
    std::uint16_t magazine_remaining = 0U;

    [[nodiscard]] bool operator==(const FireWeaponResult&) const = default;
};

struct ReloadWeaponResult
{
    InventoryLoadout loadout{};
    std::uint16_t item_id = 0U;
    std::uint16_t rounds_loaded = 0U;
    std::uint16_t magazine_ammo = 0U;
    std::uint16_t reserve_remaining = 0U;

    [[nodiscard]] bool operator==(const ReloadWeaponResult&) const = default;
};

struct ConsumeItemResult
{
    InventoryLoadout loadout{};
    std::uint16_t item_id = 0U;
    std::uint16_t uses_remaining = 0U;

    [[nodiscard]] bool operator==(const ConsumeItemResult&) const = default;
};

// [any thread; reentrant] Validates static item parameters.
[[nodiscard]] bool IsItemSpecValid(const InventoryItemSpec& spec) noexcept;

// [any thread; reentrant] Validates an item instance against its spec.
[[nodiscard]] bool IsItemValid(const InventoryItem& item) noexcept;

// [any thread; reentrant] Validates loadout count, pairwise-distinct item ids,
// active slot, and every equipped slot reference.
[[nodiscard]] bool IsLoadoutValid(const InventoryLoadout& loadout) noexcept;

// [any thread; reentrant] Index of `item_id` in `loadout.items[0..count)`.
[[nodiscard]] std::optional<std::size_t> FindItemIndex(
    const InventoryLoadout& loadout, std::uint16_t item_id) noexcept;

// [any thread; reentrant] Returns the currently equipped item in `slot`, if any.
[[nodiscard]] std::optional<InventoryItem> GetEquippedItem(
    const InventoryLoadout& loadout, LoadoutSlot slot) noexcept;

// [any thread; reentrant] Returns the currently active equipped item, if any.
[[nodiscard]] std::optional<InventoryItem> GetActiveItem(
    const InventoryLoadout& loadout) noexcept;

// [any thread; reentrant] Adds a validated item to the loadout. Rejects
// duplicate ids, invalid specs/counts, or full inventory without mutating state.
[[nodiscard]] std::expected<InventoryLoadout, InventoryError> PickupItem(
    InventoryLoadout loadout, const InventoryItem& item) noexcept;

// [any thread; reentrant] Removes `item_id` from the loadout, clearing its
// equipped slot reference if it was equipped and compacting remaining items.
[[nodiscard]] std::expected<InventoryLoadout, InventoryError> DropItem(
    InventoryLoadout loadout, std::uint16_t item_id) noexcept;

// [any thread; reentrant] Equips `item_id` into its declared LoadoutSlot and
// switches `active_slot` to that slot.
[[nodiscard]] std::expected<InventoryLoadout, InventoryError> EquipItem(
    InventoryLoadout loadout, std::uint16_t item_id) noexcept;

// [any thread; reentrant] Switches `active_slot` to `slot`. Fails closed with
// NotEquipped if no item is currently equipped in `slot`.
[[nodiscard]] std::expected<InventoryLoadout, InventoryError> SelectActiveSlot(
    InventoryLoadout loadout, LoadoutSlot slot) noexcept;

// [any thread; reentrant] Fires one round from the active slot's equipped item.
[[nodiscard]] std::expected<FireWeaponResult, InventoryError> FireActiveWeapon(
    InventoryLoadout loadout) noexcept;

// [any thread; reentrant] Reloads the active slot's equipped item from its
// reserve ammo pool up to `magazine_capacity`.
[[nodiscard]] std::expected<ReloadWeaponResult, InventoryError> ReloadActiveWeapon(
    InventoryLoadout loadout) noexcept;

// [any thread; reentrant] Adds `amount` rounds to `item_id`'s reserve pool.
// Rejects zero amount, non-ammo items, or overflow past `max_reserve_ammo`.
[[nodiscard]] std::expected<InventoryLoadout, InventoryError> AddReserveAmmo(
    InventoryLoadout loadout, std::uint16_t item_id, std::uint16_t amount) noexcept;

// [any thread; reentrant] Consumes `amount` uses from `item_id` (default 1).
// Rejects zero amount, non-consumable items (`max_uses == 0`), or insufficient uses.
[[nodiscard]] std::expected<ConsumeItemResult, InventoryError> ConsumeItem(
    InventoryLoadout loadout, std::uint16_t item_id, std::uint16_t amount = 1U) noexcept;
} // namespace omega::gameplay
