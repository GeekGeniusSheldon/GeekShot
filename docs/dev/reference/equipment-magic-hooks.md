# Native equipment and magic APIs

Hyrule HUD Suite, a port of PixelSage's HUD mods, is the first use case for these APIs. The same operations should work for an accessible equipment menu, a read-only inventory tracker, or a magic HUD. Mods use the existing HUD and input APIs to implement their own layout, bindings and carousel behaviour.

## Public API boundary

- Use game actor IDs and named equipment or item slots supported by the build. Keep each slot's native eligibility rules and the build-specific hook addresses inside Longshot.
- Expose read queries and checked mutations as independently detectable features. Give mutations the relevant write permission, so a tracker can read state without permission to change it. Distinguish an empty slot from unavailable game state or an unsupported feature. [Longshot feature detection and permissions](../../modding/api-guide.md)
- Read Happy Mask Shop unlock progress with `game.flags.enumValue("Step_SubEvent_MaskSalesman")` and
  `game.flags.enumValues("Step_SubEvent_MaskSalesman")`. The catalog lists the flag and its steps.
  [Flag names](../../modding/flag-names.md)
- Reuse `items.held()` for pouch counts, `game.flags.text()` for equipped actor names, and `game.flags.get("PlayerStatus.IsActiveHeadArmor")` for native accessory wear state. A typed equipment snapshot can include those values if it reads from the same existing services. [Read-only equipment flags](https://git.magicbean.dev/MagicBeanDev/Longshot/pulls/3473)

## Equipment and Quick Select

| Capability | Contract |
| --- | --- |
| Equipment eligibility | `items.equipmentEligible(slot, actor)` checks the native Equipment list for swords, shields and tunics. The boots slot accepts carried Iron or Hover Boots for Adult Link. The result is `true` for eligible, `false` for ineligible and `null` when the game cannot decide. |
| Accessory eligibility | At either age, D-pad Up accepts a carried Lens of Truth (`Armor_GlassTruth`) or a standard mask carried under either pouch name. A mask outside the pouch also qualifies if its acquisition flag is set or Happy Mask Shop progress confirms the loan. The final payment unlocks all eight. Without proof of an unlock, a missing flag or unknown shop step gives `null`. Assignment leaves the shop loan and quest progress intact. |
| Quick Select eligibility | `items.nativeItemEligible(actor)` checks the Quick Select candidates and `items.nativeItemSelected(actor)` reads the active assignment. Casting and firing still follow the game's usual rules. |
| Equip or clear a slot | `items.setEquipment(slot, actor)` and `items.clearEquipment(slot)` use the native equipment change path. Slots are `weapon`, `shield`, `tunic`, `accessory` and `boots`. |
| Assign a native usable item | `items.selectNativeItem(actor)` selects an eligible actor using the same operation as the native wheel. Use `Weapon_Range_Bow` for the plain bow, `Item_Arrow_Fire`, `Item_Arrow_Ice` and `Item_Arrow_Light` for the elemental bow choices, and the spell actor IDs for fairy magic. The setter returns success when the native selection getter reports the matching item. |
| Read or change shortcut wear | `items.equipmentWorn(slot)` reads the active state of `accessory` or `boots`. `items.setEquipmentWorn(slot, worn)` uses the game's own wear operation and change notification while preserving the shortcut assignment. For example, `items.setEquipmentWorn("boots", false)` returns Link to normal footwear. `items.setAccessoryWorn(worn)` also works for masks and the Lens of Truth. |
| Hear a change of what Link wears | `items.equipmentChanged` tells `{ slot, item, was }` once for each slot that changed. The API reads the slots each frame while a mod that holds `items.read` listens, outside the title (`game_core::gear::wearing`): the sword, shield and tunic from their `PlayerStatus` flags (the default tunic is none), the mask or Lens of Truth from `PlayerStatus.EquipHeadArmor` while `PlayerStatus.IsActiveHeadArmor` is on, the boots from `PlayerStatus.EquipBoot` while the game's wear getter says they are on (one call a frame, only while boots are assigned). The flags follow a change a frame or so later. The first read after a mod starts to listen, or after the title, is the baseline and tells nothing. |
| Hide a Quick Select entry | `items.setQuickSelectHidden(actor, hidden)` affects the native wheel on its next list build. Each mod owns its requests, so any active owner can keep a row hidden. Removing a request restores the row when no owner still hides it. |

Equipment mutations run on the game thread in gameplay. Longshot resolves the native actor and checks the current play context again before issuing a change. Clearing the adult tunic also detaches its live equipment slot through the same operation the game uses for the Kokiri Tunic. The wheel filter applies when Quick Select queries, opens, refreshes or sorts its item list. It matches the resolved actor name for both sort modes. If the current item is hidden, the wheel focuses its first visible entry and keeps the current assignment until the player selects another item. The pause inventory and item counts remain available.

Check `items.nativeItemSelected(actor)` to mark the active choice. For example, the native candidate query can report Ice Arrow ineligible after it has already been selected. When the game represents a bow group by its selected elemental arrow, Longshot can still assign the plain bow if Link carries it and has normal arrows.

The wheel commits at `f_833e98f0` through the function already named by the `items.nativeSelected` site. The native actor lookup maps an actor to its usable-item ID before calling that function. The same path handles the bow, each elemental arrow and all three fairy spells. The native D-pad wear action calls `f_833c7760` with pouch category 9 for accessories and 10 for boots. The equipment menu uses `f_833cc230` to notify the game of changes. [Current custom-item support](https://git.magicbean.dev/MagicBeanDev/Longshot/pulls/2528) · [Native hook table](../../../game/sites/sites.toml)

Longshot confirms equipment and wear changes through the pouch and live accessory getters. The `PlayerStatus`
flags reflect those changes on a later update. Longshot journals the confirmed change for the mod that made it. Disabling
the mod restores unsaved matches when Link is back in play and is the same age. A newer assignment or a completed
save takes precedence.

## Magic meter

| Capability | Contract |
| --- | --- |
| Live meter snapshot | `player.magic()` reads current and maximum usable magic and whether the meter is acquired. |
| Checked refill | `player.refillMagic()` restores the meter to its current capacity and uses the native refill animation when the magic component can take it. |
| Native full-meter highlight | `player.setFullMagicHighlight(enabled)` holds a mod-owned visual request while the acquired meter is full. The game's own highlights continue normally. |

Longshot journals a native refill after the meter reports its new value. The undo restores the amount through the
same native value setter if the meter still matches. A later spend, upgrade or completed save takes precedence.

## Public upstream anchors

PixelSage's sources give these main-relative anchors for game update `v131072`, build `E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348`. The corresponding game addresses are declared in the [Longshot hook table](../../../game/sites/sites.toml) for this build.

| Routine or site | Offset | Source |
| --- | --- | --- |
| Native Quick Select list filter | `0x596AF0` | [Armory hook map](https://github.com/pixel-sage-mods/hyrule-armory/blob/main/docs/HOOKS.md) |
| Equip by name, clear and notify | `0xA7ACD0`, `0x33A6A40`, `0x33AC230` | [Masquerade equipment contract](https://github.com/pixel-sage-mods/hyrule-masquerade/blob/main/docs/INTERFACE_CONTRACT.md) |
| Equipped actor and mask visibility | `0xA7A860`, `0x2D04A0` | [Masquerade equipment contract](https://github.com/pixel-sage-mods/hyrule-masquerade/blob/main/docs/INTERFACE_CONTRACT.md) |
| Player update used by Infinite Magic | `0x49D8C0` | [Infinite Magic hook declaration](https://github.com/pixel-sage-mods/hyrule-magic/blob/main/infinite-magic/hsml/native/runtime/mods/infinite-magic/upstream/infinite-magic.json) |
| Full-magic highlight call site and target | `0x2CFE7C` → `0x2D2B70` | [Hyrule Magic hook map](https://github.com/pixel-sage-mods/hyrule-magic/blob/main/docs/HOOKS.md) |

Infinite Magic adapts MelianLuthien's Wayfarer. [Hyrule Magic credits](https://github.com/pixel-sage-mods/hyrule-magic/blob/main/NOTICE.md)

## Acceptance tests

- As child and adult Link, compare the eligible gear to the native menu. Equip and clear eligible gear. Verify that a rejection leaves the native selection as it was and that a successful change also refreshes the HUD. Repeat a successful request and confirm the state stays the same.
- Exercise the read queries from a script with read permission alone. Verify that the script can distinguish unsupported features, unavailable game state and empty slots and that mutation requires write permission.
- Select each arrow type and fairy spell. Verify the resulting native icon, then fire or cast normally. Check ownership, ammunition and casting restrictions, and confirm selecting alone spends neither resource.
- Hide an owned arrow or spell, then reopen Quick Select with each bumper. Check that the hidden entry returns when the request is released. While hiding arrows, equip an elemental arrow or a fairy spell and select a bottle through each bumper. Check that the bottle contents, hidden item eligibility and pause inventory are preserved.
- Assign a carried mask, a previously unlocked mask outside the pouch and a carried Lens of Truth. Toggle wear and clear the assignment. Confirm a locked mask and an unowned Lens are rejected and the native D-pad Up action still works. Check that the loan and trade quest survive a save and reload.
- Queue an in-play change just before pause, load, or a cutscene. Confirm the request is rejected and the previous selection is preserved. Verify cancellation and controller release in the suite's integration tests.
- Test magic before acquisition, at partial and full charge, and after the meter upgrade. Verify spell and Lens of Truth use, the native activation highlight and the meter after disabling either magic feature.
