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

**Chapter Pool** lists eligible chapters by number or name. Hebeth (2) has the
only Shrine and Barrier Core (3) is the goal. Both count toward **Chapter Count**.
Use `chapter_pool: [2]` to skip Khalim or `required_chapters: [1]` to include
it even at count two. **Route Balance** spaces out long and vehicle chapters
in Random Order when possible.

## Intended Logic Difficulty

Choose your difficulty and modifiers in the game. Tutorials stay off during the AP session.
**Intended Logic Difficulty** guides item placement for Slayer chapter clears and the Hebeth commander.
It leaves chapter entry and the pickups you can reach before the fight available.

You start at 23 with the standard shield or 15 with **Split Shield Saw Capabilities** on.
Each extra weapon class, capacity level or Shield Block adds 4. Other shield
abilities and extra melee weapons add 2 each. Shield abilities count once
you have their prerequisites. Two weapons of the same class count once.

- **Ultra-Violence** (default) expects 15 for Village of Khalim and 19 for Hebeth.
- **Hurt Me Plenty** adds 4 to those targets and **Aspiring Slayer** adds 8.
- These three add 4 more for a chapter outside your starting selection.
- **Nightmare** skips the rating check. Barrier Core uses its own vehicle in every mode.

With a split shield and a Hebeth start, Shield Block or one capacity upgrade
gets you to 19. The game lets you try the fight at any rating.

## Checks

These send items to the room the first time you get them:

- Mission Complete for each chapter, including Barrier Core.
- Gold in Hebeth, including the two pickups worth 50 each.
- Life sigils, demonic essences, toys, codex pages and weapon skins.
- Secret Keys when **Add Secret Keys to Pool** is on.
- Each Sentinel Shrine purchase.
- Each Weapon Mastery Challenge.

Chapter Select shows checks found and total checks for each chapter. Mission Complete,
Shrine purchases and Mastery Challenges count only toward the room total.

**Gold Pile Checks** defaults to Grouped. Hebeth has 46 small piles in 10 clusters.
Each pile clears its own marker. The last one in a cluster sends the check.
Individual sends a check per pile. Medium piles and chests always have their own checks.
Hebeth's counter shows 30 checks in Grouped and 66 in Individual.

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

The feed appears at the top of the screen. Unlocks appear before fillers.
Consecutive copies of the same filler share one line. You receive every copy. **Waiting for** names the missing item.
When a weapon activates stored upgrades, its notice shows how many.
Your own items show **Received** once. **Sent** names the other player
after the server confirms the check.

The upper left shows the checks found in your chapter and, when active, deaths left
before the next DeathLink. The counters hide with the game's HUD.

## Extra rewards

The generator reserves equipment and Shrine funds first. **Resource Profile**
defaults to Balanced. Lean favors small health and armor refills, 10 Gold and
Adaptive Ammo Cache. Generous favors large refills, power-ups and extra lives.
**Filler Weights** overrides the profile for the items you list.

- **10 Gold**, **Gold Pouch (25 Gold)** and **Gold Pouch (50 Gold)** are filler.
  **Royal Treasury (100 Gold)** is useful. Spend any of them at the Shrine.
- **Adaptive Ammo Cache** refills the ammo type with the lowest percentage left
  among weapons you own. **Life Sigil Reserve** adds one extra life.
  **Max Life Sigils** sets the carrying limit from 3 to 99 (default 99).
  At the limit, the next sigil waits until you spend one.
- **Melee Charge** restores one charge to your equipped Power Gauntlet, Flail or
  Dreadmace. **Shield Charge Boost** adds a boost to your next charge.
- **Berserk**, **Speed Boost**, **Onslaught**, **Sentinel's Blessing** and **Overdrive**
  show **READY** outside combat. Up to three waiting power-ups activate per fight.
  Further rewards wait for the next fight.

**Trap Percentage** replaces 10% of those slots by default, rounded down.
**Trap Safety** defaults on. Traps wait for combat on stable ground outside boss
fights. With safety off, you still need control of the Slayer.

- **Imp Trap**, **Soldier Trap**, **Lost Soul Delivery Trap**, **Revenant Trap** and
  **Hell Knight Trap** spawn one enemy. **Shielded Reinforcements Trap** brings
  five shield soldiers in a line.
- **Hell Surge Trap** sends three green fireballs you can parry. **Hell's Tempo Trap**
  speeds up enemy projectiles by one difficulty step for up to eight seconds.
- **Shield Jam Trap** weakens Shield Charge lock-on for six seconds.
  **Rusty Armor Trap** slows movement for four seconds. Parry to clear it early.
- **Ammo Drain Trap** leaves a reserve of regular ammo. **BFC Drain Trap** takes
  one BFC charge. Traps never spend Shrine currency.

Use `enabled_traps: []` to disable traps. Each enabled trap starts with weight 1.
A weight of zero excludes that reward. The following example doubles the Imp
weight and excludes Adaptive Ammo Cache from the extra rewards.

```yaml
'DOOM: The Dark Ages':
  trap_percentage: 10
  trap_safety: true
  enabled_traps: [Imp Trap, Soldier Trap, Ammo Drain Trap]
  trap_weights: {Imp Trap: 2}
  filler_weights: {Adaptive Ammo Cache: 0}
```

## Currencies and the shop

Gold, rubies and wraithstones are items. You receive them from the room and spend
them at the Sentinel Shrine as usual. A tier with two upgrades is a single purchase.
**Currency Distribution** sets pack sizes. Concentrated uses the fewest checks.
Balanced and Scattered split packs when space permits. Grouped uses larger packs
to fit the same 5,925 Gold, 33 Rubies and 11 Wraithstones into fewer checks.
If starting currency leaves more packs than checks, you start with the excess packs.
**Extra Resources** adds 20% on top of that budget by default. Set it from 0 to 100.

**Useful Shrine Rewards** and **Useful Mastery Rewards** reserve a percentage
of checks for useful or progression items, rounded up. They default to 75% and 50%. Turn off **Mastery
Progression** or **Mission Challenge Progression** to keep progression items
out of those challenges. Mission Challenges start in chapter 4.

At the Shrine, the title names the native upgrade. **AP sends** and **To** show the item and recipient.
Mastery Challenge details also identify the reward. Viewing a reward creates a hint for it.
Both options in a tier send the same item. Traps appear as **Mystery Item**.

Your loadout shows the upgrades you own. You can still pay for a tier after
receiving its upgrade. Paying sends the check and leaves your loadout alone.

Hebeth's 210 Gold objective counts the original value of each pickup.
Only currency items from the room increase your balance. You can pass the Shrine without buying anything.

## Weapons and the shield

**Starting Weapon Class** and **Starting Melee** default to Random. You start
with the shield, the first weapon in that class and the selected melee weapon.
The BFC stays in the pool. **First Build** favors an upgrade for a starting
weapon in the first reachable checks across the room. With split shield
abilities, **Early Shield Block** does the same for Block.

You can always throw the shield at switches, break through barriers and use
Recall Jump at green traversal points.
With **Split Shield Saw Capabilities** off (the default), your shield can block, parry
and deal throw damage from the start. Turn it on to shuffle **Shield Block**,
**Shield Parry** and **Shield Throw Damage** into the pool. You can raise the
shield and parry with Parry alone. Block absorbs damage from ordinary hits.
For **Hebeth - Gold - West Facility**, parry the turret wave back down the vent.

**Shield Charge**, **Shield Saw** and **Shield Recall Slam** are separate items
in both modes. Saw and combat Recall Slam need Throw Damage.

A weapon's last upgrade is its Weapon Mastery item and unlocks the Weapon Mastery Challenge.
Completing the challenge sends a check. You keep the golden skin.
**Mastery Requirements** sets repetitions to Original, Half or Quarter, rounded up.

For testing, enter `noclip` in the console during play. Enter it again to turn it off.

## DeathLink

**DeathLink** shares deaths while you control the Slayer on regular difficulties.
It stays off in Pandemonium, Ultra-Nightmare and the Atlan.

- **Soft**: a life sigil saves you from a DeathLink, as it would from any death.
- **Hardcore**: a DeathLink kills you even with a life sigil.

**Deaths Before Sending** sends one DeathLink every so many local deaths,
from 1 to 99 (default 1). Type `/deaths_before_sending 3` in the client to change
it during play. Omit the number to check your setting. Changing it resets the count. Each campaign saves its own progress.
Incoming DeathLinks skip the count.

## Items you receive offline

If you lose the connection, keep playing. Maykr saves your checks and sends them
when you reconnect. Items sent while the game was closed arrive when you return
to the same room. **Synced** shows checks sent and items received while away.
Maykr checks interrupted deposits automatically when you resume the campaign.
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
