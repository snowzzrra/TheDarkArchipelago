# Gameplay and options

This page explains what changes when you play DOOM: The Dark Ages in an Archipelago room.
For installation, see [Install and connect](INSTALL.md).

## Chapters and victory

Finish **Barrier Core** to win. Maykr reports your victory to Archipelago, even
if it has to wait for a reconnect. **Chapter Order** decides how chapters open.

- **Linear**: chapters open in their original order, one after the other.
- **Random Order**: chapters open one after the other in an order shuffled for your room.
- **Chapter Access** opens the chapters selected by **Starting Chapters**.
  Find Access items to open the others. Barrier Core opens once you finish the
  other chapters, or with its own Access item if **Goal Chapter as Item** is on.

With **Chapter Count** set to two, you play Hebeth and Barrier Core. Higher values
include Village of Khalim. You can start with up to two chapters in this release.

## Logic Difficulty

Choose your difficulty and modifiers in the game. Tutorials stay off during the AP session.
**Logic Difficulty** guides item placement for Slayer chapter clears and the Hebeth commander.
It leaves chapter entry and the pickups you can reach before the fight available.

You start at 23 with the standard shield or 15 with **Split Shield Saw Capabilities** on.
Each extra weapon class, capacity level or Shield Block adds 4. Other shield
abilities and extra melee weapons add 2 each. Shield abilities count once
you have their prerequisites. Two weapons of the same class count once.

- **Standard** expects 15 for Village of Khalim and 19 for Hebeth.
- **Relaxed** adds 8 to those targets.
- Both modes add 4 for a chapter outside your starting selection.
- **Expert** skips the rating check. Barrier Core uses its own vehicle in every mode.

With a split shield and a Hebeth start, Shield Block or one capacity upgrade
gets you to 19. The game lets you try the fight at any rating.

## Checks

These send items to the room the first time you get them:

- Gold in Hebeth, including the two pickups worth 50 each.
- Life sigils, demonic essences, toys, codex pages and weapon skins.
- Secret Keys when **Add Secret Keys to Pool** is on.
- Each Sentinel Shrine purchase.
- Each Weapon Mastery Challenge.

The automap marks each Archipelago pickup with a `?` until you collect it.
Regular health, armor and ammo pickups work as usual. The commander in Hebeth sends
a check when defeated. Capacity upgrades come from the room.

**Progressive Health Upgrade**, **Progressive Armor Upgrade** and **Progressive Ammo Upgrade** each have
two levels. Each health or armor level adds 10 points to its maximum. Each ammo level
increases capacity for all six ammo types.

**Add Secret Keys to Pool** is off by default. Pick up the Secret Key in the Outer Ruins
to open the secret door in Village of Khalim. With the option on, the pickup sends
a check. Find the key in the room to reach the life sigil behind the door.
Story keys always work locally.

## Item feed

**Received** means the room sent you an item. An upgrade activates when its
base equipment arrives. Each item appears once. **Sent** names the recipient
of a confirmed check. Maykr checks interrupted deposits automatically when you
resume the same campaign.

## Extra rewards

After reserving equipment and Shrine funds, the generator fills the remaining
slots with health, armor, ammo, 10 Gold, Berserk or Speed Boost. Each ammo type
has its own refill. Ammo Refill supplies the weapons you carry.

**Trap Percentage** replaces 10% of those slots by default, rounded down.
**Imp Trap** and **Soldier Trap** spawn one enemy near a spot you just crossed.
**Ammo Drain Trap** takes some regular ammo. **BFC Drain Trap** takes one BFC
charge. Traps wait until you control the Slayer.

Use `enabled_traps: []` to disable traps. Each enabled trap starts with weight 1.
A weight of zero excludes that reward. The following example doubles the Imp
weight and excludes BFC Ammo from the extra rewards.

```yaml
'DOOM: The Dark Ages':
  trap_percentage: 10
  enabled_traps: [Imp Trap, Soldier Trap, Ammo Drain Trap]
  trap_weights: {Imp Trap: 2}
  filler_weights: {BFC Ammo: 0}
```

## Currencies and the shop

Gold, rubies and wraithstones are items. You receive them from the room and spend
them at the Sentinel Shrine as usual. A tier with two upgrades is a single purchase.

Check the purchase description or challenge title to see the item and its recipient.
Both options in a tier send the same item. Traps appear as **Mystery Item**.

Each purchase sends its item to the room when you pay. The upgrade
you would have bought is an item too, and it can come from anyone. Hebeth's 210 Gold
objective counts the original value of each pickup. Only currency items from the room
increase your balance. You can pass the Shrine without buying anything.

## Weapons and the shield

You start with the shield, the first weapon of a random class and a random melee weapon.
Every other weapon is an item.

You can always throw the shield at switches, break through barriers and use Recall Jump.
With **Split Shield Saw Capabilities** off (the default), your shield can block, parry
and deal throw damage from the start. Turn it on to shuffle **Shield Block**,
**Shield Parry** and **Shield Throw Damage** into the pool. Parry needs Block.

**Shield Charge**, **Shield Saw** and **Shield Recall Slam** are separate items
in both modes. Saw and Recall Slam need Throw Damage.

A weapon's last upgrade is its Weapon Mastery item and unlocks the Weapon Mastery Challenge.
Completing the challenge sends a check. You keep the golden skin.

For testing, enter `noclip` in the console during play. Enter it again to turn it off.

## DeathLink

**DeathLink** shares deaths while you control the Slayer on regular difficulties.
It stays off in Pandemonium, Ultra-Nightmare and the Atlan.

- **Soft**: a life sigil saves you from a DeathLink, as it would from any death.
- **Hardcore**: a DeathLink kills you even with a life sigil.

## Items you receive offline

If you lose the connection, keep playing. Maykr saves your checks and sends them
when you reconnect. Items sent while the game was closed arrive when you return
to the same room. The game shows what you found, received or sent to another player.
An upgrade can wait for its weapon. A randomized Secret Key waits for Village of Khalim.

## If the host restores an older save

Reconnect to the same room and slot and choose **Continue** on your usual save.
Maykr resends missing checks and keeps track of items you already received, even
if you spent them. This also works when the host restarts the same seed ZIP with
only the starting inventory. In a multiworld, other players may need to reconnect
to restore their checks.

If Maykr reports a mismatch, check the room and slot. Ask the host to restore
the matching `.apsave` and relaunch from the client. Keep your game save and
local campaign files.
