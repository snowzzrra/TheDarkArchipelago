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
   slot and type `/launch` in chat to start the game through Steam.

Follow [Install and connect](docs/INSTALL.md) for the complete Windows or Linux/Proton
instructions. Leave the client open for chat and hints.

## Choose your game

Set chapter order, starting chapters and DeathLink in your player YAML before
generating the room. The [Options Creator](https://archipelago.gg/games) shows every
option with its description.

See [Gameplay and options](docs/GAMEPLAY.md) for chapter access, the shop, the shield,
currencies and DeathLink.

## 2. Player options

| Option | Default | Summary | Values |
|---|---|---|---|
| Logic Difficulty | Standard | Set the equipment expected for Hebeth. | Expert, Standard, Relaxed |
| Chapter Order | Random Order | Choose how you unlock chapters. | Linear; Chapter Access; Random Order |
| Chapter Count | All | Choose how many chapters you play. The last one is your goal. | 2–all |
| Starting Chapters | 1 | Choose how many chapters are open at the start with Chapter Access. | 1–3 |
| Goal Chapter as Item | Off | Unlock your goal chapter by finding its Access item. | Off; On |
| Trap Percentage | 10 | Replace a share of extra rewards with traps. | 0–100 |
| Enabled Traps | All | Choose enemy spawns and ammo drains. | List of traps |
| Trap Weights | Equal | Adjust how often each enabled trap appears. | 0–10000 per trap |
| Filler Weights | Mixed | Adjust how often each consumable appears. | 0–10000 per item |
| DeathLink | Off | Share deaths with other DeathLink players on regular difficulties. | Off, On |
| DeathLink Mode | Soft | Soft lets a life sigil save you from a DeathLink. Hardcore does not. | Soft; Hardcore |
| Start Inventory | none | Start with items deducted from the pool. | per-item values |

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
