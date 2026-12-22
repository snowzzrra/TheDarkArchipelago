# DOOM: The Dark Ages Archipelago

> [!TIP]
> This is still an early version. Found a bug? [Open a GitHub issue](https://github.com/snowzzrra/TheDarkArchipelago/issues/new/choose).

[What gets randomized](#1-what-gets-randomized) · [Player options](#2-player-options) · [Installation](#3-installation) · [How it works](#4-how-it-works) · [Version scope](#5-version-scope) · [Credits](#6-credits) · [License](#7-license)

## 1. What gets randomized

Play DOOM: The Dark Ages in an [Archipelago](https://archipelago.gg/) multiworld.
Gold, life sigils, secrets, Sentinel Shrine purchases and
mastery challenges give items to players across the room. Their discoveries can
send weapons, shield abilities, upgrades and currency back to you. You can also
generate a solo room.

You start with a random weapon class, a random melee weapon and the shield. Play the
chapters in their original order, in a random order, or unlock them with Access items.

## Start playing

You need a Steam copy of DOOM: The Dark Ages, the
[Atlan Mod Loader](https://github.com/FlavorfulGecko5/EntityAtlan) and the matching
DOOM: The Dark Ages Archipelago release.

1. Install `doom_the_dark_ages.apworld` in Archipelago and generate your room.
2. Install the Atlan Mod Loader. Copy `mods`, `winmm.dll`, `catalog.json`,
   `ModLoaderSettings.txt`, `StageLogo.exe`, `ArchipelagoLogo.lwo` and `Apply Mods.cmd`
   into the game folder.
   Run `Apply Mods.cmd` and wait for the 3D pickup check to finish.
3. Open **DOOM The Dark Ages Client** from the Archipelago Launcher. Connect to your
   slot, start the game in Steam and select the Archipelago save under **Campaign**.

Follow [Install and connect](docs/INSTALL.md) for the complete Windows or Linux/Proton
instructions. Leave the client open for chat and hints.

## Choose your game

Set chapters, starting equipment, the shop, traps and DeathLink in your player YAML before
generating the room. The [Options Creator](https://archipelago.gg/games) shows every
option with its description.

See [Gameplay and options](docs/GAMEPLAY.md) for chapter access, the shop, the shield,
currencies and DeathLink.

## 2. Player options

| Option | Default | Summary | Values |
|---|---|---|---|
| Intended Logic Difficulty | Ultra-Violence | Set how much equipment the logic expects. Choose your real difficulty in the game. | Aspiring Slayer; Hurt Me Plenty; Ultra-Violence; Nightmare |
| Chapter Order | Random Order | Choose how you unlock chapters. | Linear; Chapter Access; Random Order |
| Chapter Count | All | Choose how many chapters you play, including the goal and a Shrine chapter. | 2–all |
| Chapter Pool | All | Choose which chapters can be included. The goal is always included. | List of chapters |
| Required Chapters | None | Always include these chapters, even if that raises Chapter Count. | List of chapters |
| Route Balance | Off | In Random Order, space out vehicle and long chapters. | Off; On |
| Starting Chapters | 1 | Choose how many chapters are open at the start with Chapter Access. | 1–3 |
| Goal Chapter as Item | Off | Unlock your goal chapter by finding its Access item. | Off; On |
| Starting Weapon Class | Random | Start with the first weapon of this class. The BFC is never picked. | Random; Shotgun; Railspike; Plasma Rifle; Skullcrusher; Launcher; Reanimator |
| Starting Melee | Random | Choose your starting melee weapon. | Random; Power Gauntlet; Flail; Dreadmace |
| First Build | Off | Favor an upgrade for your starting weapon or melee in early checks. | Off; On |
| Split Shield Saw Capabilities | Off | Shuffle Shield Block, Shield Parry and Shield Throw Damage as separate items. | Off; On |
| Early Shield Block | Off | With split shield abilities, favor Shield Block in early checks. | Off; On |
| Add Secret Keys to Pool | Off | Shuffle Secret Keys and turn their pickups into checks. | Off; On |
| Gold Pile Checks | Grouped | Collect the last small pile in each cluster for one check, or check every pile. | Grouped, Individual |
| Currency Distribution | Concentrated | Split currency into fewer large packs or more small ones. | Concentrated; Balanced; Scattered |
| Extra Resources | 20 | Add extra Gold, Rubies and Wraithstones, as a percentage of all Shrine costs. | 0–100 |
| Useful Shrine Rewards | 75 | Reserve a share of Shrine purchases for useful or progression items. | 0–100 |
| Useful Mastery Rewards | 50 | Reserve a share of Mastery Challenges for useful or progression items. | 0–100 |
| Mastery Requirements | Original | Set how many repetitions a Weapon Mastery Challenge needs. | Original; Half; Quarter |
| Mastery Progression | On | Allow progression items on Weapon Mastery Challenges. | Off; On |
| Mission Challenge Progression | On | Allow progression items on Mission Challenges. | Off; On |
| Max Life Sigils | 99 | Set how many Life Sigils you can carry. Use 3 for the standard limit. | 3–99 |
| Resource Profile | Balanced | Lean favors small refills and Adaptive Ammo Cache. Generous favors large refills, power-ups and extra lives. | Lean; Balanced; Generous |
| Filler Weights | Mixed | Adjust how often each consumable appears. | 0–10000 per item |
| Trap Percentage | 10 | Replace a share of extra rewards with traps. | 0–100 |
| Trap Safety | On | Hold traps until you are in combat on stable ground, outside boss fights. | Off; On |
| Enabled Traps | All | Choose which traps can appear. | List of traps |
| Trap Weights | Equal | Adjust how often each enabled trap appears. | 0–10000 per trap |
| DeathLink | Off | Share deaths with other DeathLink players on regular difficulties. | Off, On |
| DeathLink Mode | Soft | Soft lets a life sigil save you from a DeathLink. Hardcore does not. | Soft; Hardcore |
| Deaths Before Sending | 1 | Send one DeathLink every this many deaths. | 1–99 |
| Start Inventory | none | Start with items deducted from the pool. | per-item values |

You can change Deaths Before Sending during play with `/deaths_before_sending 3` in the client.

## 3. Installation

See the [Windows and Linux/Proton installation guide](docs/INSTALL.md).

## 4. How it works

For development, read [Content and builds](docs/DEVELOPMENT.md) and
[Build a release](docs/RELEASING.md).

The mod is the same for every room. Maykr Core, loaded by the game, connects to
the Archipelago server, sends your checks and gives you the items you receive.
Each room keeps its own progress, so a new room never touches your other campaigns.

## 5. Version scope

### 0.1.x — First chapters — Current

- Village of Khalim, Hebeth and Barrier Core with every base system: shop purchases
  as checks, currencies as items, split shield abilities, random starting loadout,
  the three chapter orders, mastery challenges, consumables, traps and DeathLink.
- Patches add the remaining chapters, up to Reckoning.

### 0.2.x — Revelations

- The DLC campaign and the Chain Spear in the base campaign.
- Chapter Select in your room's order, and Continue for replayed chapters.
- Soft logic balance ranks each level, so random campaigns are still fair.

### 0.3.x — Killsanity and Enemizer

- Randomize Enemies along the campaign regardless of level, offering standard presets
  or a customizable option creator.
- Enhance Combat Logic to better balance enemy randomization with the player's loadout.
- Add in checks per each milestone of enemy kills, customizable.

### 0.4.x — Final content

- Universal Tracker support, additional victory requirements, progressive weapons
  and DeathLink on every difficulty.
- After this release, only stability fixes until 1.0.

## 6. Credits

- The Archipelago project and contributors for the multiworld framework, protocol
  and server.
- black-sliver for [apclientpp](https://github.com/black-sliver/apclientpp) and
  [wswrap](https://github.com/black-sliver/wswrap).
- FlavorfulGecko5 and the EntityAtlan contributors for the
  [Atlan modding tools](https://github.com/FlavorfulGecko5/EntityAtlan).
- Tsuda Kageyu for [MinHook](https://github.com/TsudaKageyu/minhook).
- The DOOM Modding community for the wiki material and general knowledge.
- Special thanks for Zwip-Zwap Zapony and Alby for the initial guidance
  while I was working in DOOM Eternal AP, which continues to be the base
  this project builds upon.
- Meta (from the AP After Dark Discord server) for the Archipelago Logo 3D model.
- Everyone who played, tested and gave feedback on DOOM Eternal AP. This one exists 
  because of you.

## 7. License

This project is distributed under the [MIT License](docs/LICENSE).
