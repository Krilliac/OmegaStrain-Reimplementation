#include "omega/gameplay/inventory_loadout.h"

#include <cstdint>
#include <iostream>
#include <limits>
#include <string_view>

namespace
{
using namespace omega::gameplay;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

InventoryItem MakePrimary(const std::uint16_t id, const std::uint16_t mag,
                          const std::uint16_t reserve)
{
    return InventoryItem{
        .spec =
            InventoryItemSpec{
                .item_id = id,
                .slot = LoadoutSlot::Primary,
                .magazine_capacity = 30U,
                .max_reserve_ammo = 120U,
                .max_uses = 0U,
                .base_damage = 12.5F,
            },
        .magazine_ammo = mag,
        .reserve_ammo = reserve,
        .uses_remaining = 0U,
    };
}

InventoryItem MakeSidearm(const std::uint16_t id, const std::uint16_t mag,
                          const std::uint16_t reserve)
{
    return InventoryItem{
        .spec =
            InventoryItemSpec{
                .item_id = id,
                .slot = LoadoutSlot::Sidearm,
                .magazine_capacity = 12U,
                .max_reserve_ammo = 48U,
                .max_uses = 0U,
                .base_damage = 8.0F,
            },
        .magazine_ammo = mag,
        .reserve_ammo = reserve,
        .uses_remaining = 0U,
    };
}

InventoryItem MakeConsumable(const std::uint16_t id, const std::uint16_t uses)
{
    return InventoryItem{
        .spec =
            InventoryItemSpec{
                .item_id = id,
                .slot = LoadoutSlot::Consumable,
                .magazine_capacity = 0U,
                .max_reserve_ammo = 0U,
                .max_uses = 5U,
                .base_damage = 0.0F,
            },
        .magazine_ammo = 0U,
        .reserve_ammo = 0U,
        .uses_remaining = uses,
    };
}

void TestPickupEquipFireReloadConsumeDrop()
{
    InventoryLoadout loadout{};
    Check(IsLoadoutValid(loadout), "empty loadout is valid");
    Check(!GetActiveItem(loadout).has_value(), "empty loadout has no active item");

    auto picked1 = PickupItem(loadout, MakePrimary(101U, 2U, 5U));
    Check(picked1.has_value(), "pickup primary succeeds");
    if (!picked1)
        return;
    loadout = *picked1;

    auto picked2 = PickupItem(loadout, MakeSidearm(202U, 12U, 24U));
    Check(picked2.has_value(), "pickup sidearm succeeds");
    if (!picked2)
        return;
    loadout = *picked2;

    auto picked3 = PickupItem(loadout, MakeConsumable(303U, 2U));
    Check(picked3.has_value(), "pickup consumable succeeds");
    if (!picked3)
        return;
    loadout = *picked3;

    // Fire before equip fails closed.
    const auto fire_unequipped = FireActiveWeapon(loadout);
    Check(!fire_unequipped && fire_unequipped.error() == InventoryError::NotEquipped,
          "firing without equipped active weapon fails with NotEquipped");

    auto equipped = EquipItem(loadout, 101U);
    Check(equipped.has_value() && equipped->active_slot == LoadoutSlot::Primary,
          "equip primary selects Primary slot");
    if (!equipped)
        return;
    loadout = *equipped;

    // Fire 2 rounds -> empty magazine -> 3rd shot fails.
    auto shot1 = FireActiveWeapon(loadout);
    Check(shot1.has_value() && shot1->magazine_remaining == 1U && shot1->damage == 12.5F,
          "first shot decrements magazine and reports base_damage");
    if (!shot1)
        return;
    loadout = shot1->loadout;

    auto shot2 = FireActiveWeapon(loadout);
    Check(shot2.has_value() && shot2->magazine_remaining == 0U,
          "second shot empties magazine");
    if (!shot2)
        return;
    loadout = shot2->loadout;

    const auto shot3 = FireActiveWeapon(loadout);
    Check(!shot3 && shot3.error() == InventoryError::EmptyMagazine,
          "third shot fails with EmptyMagazine");

    // Partial reload from 5 reserve rounds into 30-cap magazine.
    auto reloaded = ReloadActiveWeapon(loadout);
    Check(reloaded.has_value() && reloaded->rounds_loaded == 5U &&
              reloaded->magazine_ammo == 5U && reloaded->reserve_remaining == 0U,
          "reload loads available reserve rounds and empties reserve");
    if (!reloaded)
        return;
    loadout = reloaded->loadout;

    // Reload again with 0 reserve fails.
    const auto empty_reload = ReloadActiveWeapon(loadout);
    Check(!empty_reload && empty_reload.error() == InventoryError::NoReserveAmmo,
          "reload with empty reserve fails with NoReserveAmmo");

    // Add reserve ammo and reject overflow.
    auto resupplied = AddReserveAmmo(loadout, 101U, 100U);
    Check(resupplied.has_value(), "adding 100 reserve ammo within 120 cap succeeds");
    if (!resupplied)
        return;
    loadout = *resupplied;

    const auto overflow = AddReserveAmmo(loadout, 101U, 21U);
    Check(!overflow && overflow.error() == InventoryError::Overflow,
          "adding reserve ammo past max_reserve_ammo fails with Overflow");

    // Equip sidearm, verify full magazine reload refusal, and switch back.
    auto eq_sidearm = EquipItem(loadout, 202U);
    Check(eq_sidearm.has_value() && eq_sidearm->active_slot == LoadoutSlot::Sidearm,
          "equip sidearm selects Sidearm slot");
    if (!eq_sidearm)
        return;
    loadout = *eq_sidearm;

    const auto full_reload = ReloadActiveWeapon(loadout);
    Check(!full_reload && full_reload.error() == InventoryError::MagazineFull,
          "reloading full magazine fails with MagazineFull");

    auto back_to_primary = SelectActiveSlot(loadout, LoadoutSlot::Primary);
    Check(back_to_primary.has_value() && back_to_primary->active_slot == LoadoutSlot::Primary,
          "SelectActiveSlot switches back to equipped Primary");
    if (!back_to_primary)
        return;
    loadout = *back_to_primary;

    const auto empty_gadget_slot = SelectActiveSlot(loadout, LoadoutSlot::Gadget);
    Check(!empty_gadget_slot && empty_gadget_slot.error() == InventoryError::NotEquipped,
          "SelectActiveSlot rejects empty Gadget slot");

    // Consume uses and reject over-consumption.
    auto c1 = ConsumeItem(loadout, 303U, 1U);
    Check(c1.has_value() && c1->uses_remaining == 1U, "consume decrements uses");
    if (!c1)
        return;
    loadout = c1->loadout;

    const auto c_too_many = ConsumeItem(loadout, 303U, 2U);
    Check(!c_too_many && c_too_many.error() == InventoryError::EmptyConsumable,
          "consuming more than remaining uses fails with EmptyConsumable");

    // Drop equipped primary -> slot cleared, count decremented.
    auto dropped = DropItem(loadout, 101U);
    Check(dropped.has_value() && dropped->count == 2U &&
              !GetEquippedItem(*dropped, LoadoutSlot::Primary).has_value() &&
              !FindItemIndex(*dropped, 101U).has_value(),
          "dropping equipped item removes it and clears slot");
}

void TestFailClosedBoundsAndCorruptState()
{
    InventoryLoadout loadout{};

    // Fill to exact capacity 16, then confirm 17th fails with InventoryFull.
    for (std::uint16_t id = 1U; id <= kMaxInventoryItems; ++id)
    {
        auto res = PickupItem(loadout, MakeConsumable(id, 1U));
        Check(res.has_value(), "filling inventory up to kMaxInventoryItems succeeds");
        if (!res)
            return;
        loadout = *res;
    }
    const auto full = PickupItem(loadout, MakeConsumable(99U, 1U));
    Check(!full && full.error() == InventoryError::InventoryFull,
          "17th pickup fails with InventoryFull");

    // Duplicate item id rejected.
    auto after_drop = DropItem(loadout, 1U);
    Check(after_drop.has_value(), "drop item 1 succeeds");
    if (!after_drop)
        return;
    const auto dup = PickupItem(*after_drop, MakeConsumable(2U, 1U));
    Check(!dup && dup.error() == InventoryError::DuplicateItemId,
          "duplicate item id rejected");

    // Reject NaN/Inf/negative damage, zero id, invalid slot, out-of-range counts.
    InventoryItem nan_dmg = MakePrimary(50U, 1U, 1U);
    nan_dmg.spec.base_damage = std::numeric_limits<float>::quiet_NaN();
    const auto r_nan = PickupItem(InventoryLoadout{}, nan_dmg);
    Check(!r_nan && r_nan.error() == InventoryError::InvalidSpec, "NaN damage rejected");

    InventoryItem neg_dmg = MakePrimary(51U, 1U, 1U);
    neg_dmg.spec.base_damage = -1.0F;
    const auto r_neg = PickupItem(InventoryLoadout{}, neg_dmg);
    Check(!r_neg && r_neg.error() == InventoryError::InvalidSpec, "negative damage rejected");

    InventoryItem zero_id = MakePrimary(0U, 1U, 1U);
    const auto r_zero = PickupItem(InventoryLoadout{}, zero_id);
    Check(!r_zero && r_zero.error() == InventoryError::InvalidItemId, "zero item id rejected");

    InventoryItem bad_qty = MakePrimary(52U, 31U, 0U);
    const auto r_qty = PickupItem(InventoryLoadout{}, bad_qty);
    Check(!r_qty && r_qty.error() == InventoryError::InvalidQuantity,
          "magazine_ammo > magazine_capacity rejected");

    // Corrupt loadout (dangling equipped id) rejected fail-closed.
    InventoryLoadout corrupt{};
    corrupt.equipped_by_slot[0] = static_cast<std::uint16_t>(777U);
    Check(!IsLoadoutValid(corrupt), "dangling equipped id is invalid");
    const auto r_corrupt = FireActiveWeapon(corrupt);
    Check(!r_corrupt && r_corrupt.error() == InventoryError::InvalidLoadout,
          "FireActiveWeapon rejects corrupt loadout");
}

void TestWeaponCurveFieldsAndBounds()
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    // Defaulted tail fields preserve backwards-compatible designated initializers.
    const InventoryItem default_primary = MakePrimary(60U, 30U, 90U);
    Check(IsItemValid(default_primary) &&
              default_primary.spec.fire_interval_seconds == 0.0F &&
              default_primary.spec.spread_radians == 0.0F &&
              default_primary.spec.effective_range == 400.0F,
          "defaulted weapon curve fields initialize to 0.0s cadence, 0.0 spread, 400.0 range");

    // Valid custom curve parameters including upper boundaries.
    InventoryItem custom = MakePrimary(61U, 20U, 60U);
    custom.spec.fire_interval_seconds = 0.09F;
    custom.spec.spread_radians = 0.045F;
    custom.spec.effective_range = 275.0F;
    const auto picked_custom = PickupItem(InventoryLoadout{}, custom);
    Check(IsItemSpecValid(custom.spec) && picked_custom.has_value(),
          "valid custom weapon curve parameters pass IsItemSpecValid and PickupItem");

    InventoryItem upper_bound = MakePrimary(62U, 10U, 20U);
    upper_bound.spec.fire_interval_seconds = 10.0F;
    upper_bound.spec.spread_radians = 1.0F;
    upper_bound.spec.effective_range = 10'000.0F;
    Check(IsItemSpecValid(upper_bound.spec) &&
              PickupItem(InventoryLoadout{}, upper_bound).has_value(),
          "upper-boundary weapon curve values [10.0, 1.0, 10000.0] are accepted");

    // Invalid fire_interval_seconds: negative, > 10.0, NaN, Inf.
    for (const float bad_interval : {-0.001F, 10.001F, nan, inf, -inf})
    {
        InventoryItem bad = MakePrimary(63U, 10U, 20U);
        bad.spec.fire_interval_seconds = bad_interval;
        const auto res = PickupItem(InventoryLoadout{}, bad);
        Check(!IsItemSpecValid(bad.spec) && !res && res.error() == InventoryError::InvalidSpec,
              "out-of-range or non-finite fire_interval_seconds rejected");
    }

    // Invalid spread_radians: negative, > 1.0, NaN, Inf.
    for (const float bad_spread : {-0.001F, 1.001F, nan, inf, -inf})
    {
        InventoryItem bad = MakePrimary(64U, 10U, 20U);
        bad.spec.spread_radians = bad_spread;
        const auto res = PickupItem(InventoryLoadout{}, bad);
        Check(!IsItemSpecValid(bad.spec) && !res && res.error() == InventoryError::InvalidSpec,
              "out-of-range or non-finite spread_radians rejected");
    }

    // Invalid effective_range: <= 0.0, > 10000.0, NaN, Inf.
    for (const float bad_range : {0.0F, -10.0F, 10'000.5F, nan, inf, -inf})
    {
        InventoryItem bad = MakePrimary(65U, 10U, 20U);
        bad.spec.effective_range = bad_range;
        const auto res = PickupItem(InventoryLoadout{}, bad);
        Check(!IsItemSpecValid(bad.spec) && !res && res.error() == InventoryError::InvalidSpec,
              "non-positive, excessive, or non-finite effective_range rejected");
    }
}
} // namespace

int main()
{
    TestPickupEquipFireReloadConsumeDrop();
    TestFailClosedBoundsAndCorruptState();
    TestWeaponCurveFieldsAndBounds();
    if (g_failures != 0)
    {
        std::cerr << g_failures << " inventory_loadout failure(s)\n";
        return 1;
    }
    std::cout << "omega_inventory_loadout_tests: all checks passed\n";
    return 0;
}
