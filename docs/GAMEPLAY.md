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
**Logic Difficulty** only changes what the generator expects you to have for the
Hebeth commander and the end of Hebeth.

- **Expert** assumes you can win with your starting equipment.
- **Standard** expects one capacity upgrade of any kind.
- **Relaxed** expects Shield Block and one upgrade each for health, armor and ammo.

## Checks

These send items to the room the first time you get them:

- Gold in Hebeth, including the two pickups worth 50 each.
- Life sigils, demonic essences, secret keys, toys, codex pages and weapon skins.
- Each Sentinel Shrine purchase.
- Each Weapon Mastery Challenge.

The automap marks each Archipelago pickup with a `?` until you collect it.
Regular health, armor and ammo pickups work as usual. The commander in Hebeth sends
a check when defeated. Capacity upgrades come from the room.

**Progressive Health**, **Progressive Armor** and **Progressive Ammo** each have
two levels. Each health or armor level adds 10 points to its maximum. Each ammo level
increases capacity for all six ammo types.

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

The shield always does what the map needs from it, like breaking the way forward.
Its combat abilities are items: you receive them as the room plays.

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
An upgrade can wait for its weapon. The secret key waits for Village of Khalim.
