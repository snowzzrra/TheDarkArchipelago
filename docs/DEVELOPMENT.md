# Developing DOOM: The Dark Ages Archipelago

The project lives in two repositories:

- **[ModernDoomAPWorld](https://github.com/snowzzrra/ModernDoomAPWorld)**, branch
  `doom_the_dark_ages`: the APWorld and the **DOOM The Dark Ages Client** component.
  Its `catalog.json` is the only list of items, locations and their IDs.
- **This repository**: Maykr Core (`maykr/`) and the mod (`content/`).

Clone both side by side:

```
ModernDoomAPWorld/        (branch doom_the_dark_ages)
TheDarkArchipelago/
```

## Getting started

You need Windows, the MSVC build tools with CMake and vcpkg, Python 3.12 or newer,
a Steam copy of DOOM: The Dark Ages and the
[Atlan tools](https://github.com/FlavorfulGecko5/EntityAtlan) (Resource Extractor,
Mod Packager and Mod Loader).

### Game files for content work

The repository doesn't ship any game file. Extract your own copy once with the
Atlan Resource Extractor, pointing `input_folder` to your game install and
`output_folder` anywhere outside the repository. Extract again after every game update.

## How the pieces fit

1. The APWorld generates the room and sends the game its options through slot data.
2. The client uses Archipelago's text interface and connects with the `TextOnly` tag.
   Once authenticated, it listens on a random port on `127.0.0.1`.
   The private `%LOCALAPPDATA%\TheDarkArchipelago\client.json` in the Windows or
   Proton profile holds the port and a session key. Maykr authenticates with
   HMAC-SHA256 over a fresh challenge and the port. The client signs its reply
   and sends the server, slot and password over that socket. Keep the client
   open for chat and hints. The optional `/launch` command opens Steam.
3. The mod marks pickups, Shrine steps, mastery challenges and chapter exits.
   Maykr verifies the payment for each Shrine step and the completion quest for each exit.
4. The `winmm.dll` proxy forwards multimedia calls for the launcher, Steam and the game.
   Maykr checks the game build and requires one match
   for each signature before installing hooks. It waits for the local client, connects with
   apclientpp, sends checks and gives received items in the game.

The Campaign menu builds one button from the room's reserved slot or an empty
`AUTOSAVE0`. The game copies the name into the button. Maykr restores the menu
model after the list is built. New Game checks the slot again before reserving it.
Only the bound room can use Continue or Chapter Select. The game owns the native save.

Two chapters can share one map, like both parts of Siege. The mod runs `tda_part <chapter>`
when the map loads, using the starting checkpoint. In the menu, Maykr reads the map and
the starting checkpoint from the save. Replay needs a chapter the save has opened before,
so Chapter Select enters the others through Continue and changes the map from there.

Each room keeps its state in
`%LOCALAPPDATA%\TheDarkArchipelago\campaigns\<SteamID>\<seed>\<team>-<slot>\`.
Checks made offline wait there and are sent on reconnect.

Maykr saves checks in play order and waits for each confirmation before sending
the next one. After a rollback it matches receipts by source player, location,
item and flags. Local indices keep delivery steps and wallet credits attached
to the same receipts even when MultiServer changes their order. Only confirmed
receipts advance. A conflicting location or missing starting item stops the session.

### How a check works in the game

A pickup runs `tda_check <entity>` without granting its usual reward. Maykr asks the
game to compile the edited graphs and also watches for successful pickups by the
player. Both paths look up the same chapter and entity in `catalog.json`, so the
campaign records the location once. `maykr.log` shows which path fired, when Maykr
sent the check and when the server confirmed it.

In the linked campaign, Maykr checks the nearest available pickup within a horizontal
radius of 0.80 m against the player's feet and view height. The game decides
whether to accept the pickup. Noclip skips this contact check. Each Archipelago
pickup uses the small gold sound.

Maykr saves the Shrine step and balance before payment. After an interruption,
it checks the native step and settled balance before resuming deposits.
Only a debit matching the catalog price earns a check.

The content build derives Half and Quarter from each main mastery quest's
`threshold`, rounding up. Maykr unlocks the variant selected by
`mastery_requirements` and the original counter quests. Missing values
select Original. All variants share the same check and skin.

The campaign tracks each received item by index and saves each step of a delivery.
The in-game writer serializes snapshots off the game thread. Delivery waits for
the saved intent and rechecks the player and wallet before applying an effect.
After loading a checkpoint, Maykr checks for missing permanent unlocks. It skips
consumables, temporary effects, traps and wallet credits during that check.
Traps check their conditions before saving an intent. Each member of a
formation has its own delivery step.
Maykr saves the expected balance before a deposit, subtracts confirmed purchases
and waits for the native stat queue to clear. Only the missing part of that receipt
can be credited again. A pending deposit holds other deposits to that wallet.

Use `noclip`, `killai` and `notarget` only in a disposable test campaign.
`tda_recover <index> applied` and `tda_recover <index> retry` override recovery
for testing. A retry can repeat an effect if the game already applied it.

Maykr fills the passive tip's title and body before display and draws counters
separately. It groups filler notices by consecutive receipt indices. The client stores the DeathLink
interval in `deathlink.json` beside `client.json`. Maykr reads it once a
second while connected to a DeathLink room and saves the count per campaign.

The Shrine uses the paid quest step for each tier. Equipment panels use the
player's perks. Maykr restores native descriptions on return to equipment or play.
Weapon base recipes disable first-equip inspections for every source.

Rooms with `mission_complete_checks` use the chapter's Mission Complete ID
when the local exit and completed quest agree. Keep the route event separate.

The world sends shield and key options as booleans in slot data. With
`split_shield_saw_capabilities` off, the starting inventory includes the shield's
base capabilities from the catalog. With `add_secret_keys_to_pool` off, Maykr
leaves the native key pickup intact and excludes its check. Slots without these
fields use the split shield and randomized keys.

### Inspect the 3D pickup offline

Keep `ArchipelagoLogo_prepared.obj` next to `archipelago_logo_atlas.png`.
To build the 1.60 m pickup on its own, run this from the project root.

```powershell
python tools/build_logo.py "<path-to-obj>" --gamedir "<game-folder>"
```

The script writes the v81 model under `build/logo/model/` and both textures under
`build/logo/image/`. The [release build](RELEASING.md) runs the same converter.
It places the textures in the loose mod for Atlan and names the model
`ArchipelagoLogo.lwo` beside `StageLogo.exe`.

To inspect a fresh set of banks, unpack the release into a disposable game copy.
From that folder, run the loader and choose a new output folder outside the copy.

```powershell
.\AtlanModLoader.exe --nolaunch --gamedir "$PWD"
.\StageLogo.exe --output "<staging-folder>"
```

`--output` leaves the input files untouched. The helper checks the map references,
the container mask, both textures and the decompressed geometry. Keep the staged
archives private. With the pickup already installed, the helper verifies it and
exits without writing files.

## Where things are

| Path | What it is |
|---|---|
| `maykr/src/` | Maykr Core: hooks, AP session, campaign state, catalog, config |
| `maykr/bootstrap/` | The `winmm.dll` proxy that loads Maykr |
| `maykr/tools/client.cpp` | `maykr-client`, the AP session without the game (use `--local` for the running client) |
| `maykr/tools/stage_logo.cpp` | Installs and verifies the 3D pickup in Atlan's banks |
| `maykr/tools/atlan_banks.cpp` | Resource and stream tables and the container mask |
| `maykr/third_party/` | apclientpp, wswrap, websocketpp and MinHook |
| `content/files/` | Our own mod files, shipped as they are |
| `content/recipes/` | Changes to game files, applied on top of your extraction |
| `tools/build_content.py` | Builds and packages the mod |
| `tools/build_logo.py` | Converts the prepared OBJ and atlas into pickup files |

## Building

### Maykr Core

From a **x64 Native Tools** prompt:

```
chcp 65001
cmake -S maykr -B build/maykr -G Ninja -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake
cmake --build build/maykr
```

Use the same console encoding for configuration and compilation. If Ninja misses
headers in localized MSVC output, configure in a fresh build directory and rebuild
all targets before packaging the DLL.

vcpkg installs asio, nlohmann-json, valijson, OpenSSL and zlib from `maykr/vcpkg.json`.
The build puts `StageLogo.exe` and the world's `catalog.json` next to `winmm.dll`.
If your world clone isn't beside this one, pass `-DMAYKR_CATALOG=<path to catalog.json>`.
Rebuild `StageLogo` after editing the pickup's model or material declarations.
It embeds both declarations to check the banks against the mod sources.

### The mod

```
python tools/build_content.py --extract <your extraction> --packager <AtlanModPackager.exe>
```

It copies `content/files/`, applies every recipe from `content/recipes/` to the matching
file of your extraction and packages the result in `build/content/`. If a recipe can't
find its text, the game changed that file: fix the recipe before building again.

### A recipe

A recipe has the same path as the game file it changes, plus `.toml`, and lists text
replacements:

```toml
replace = [
    ['''text in the game file''', '''new text'''],
]
```

Keep each replacement as small as it can be while still matching one place only.

## Writing code

- Few files per area. Split a file when it has two jobs, not when it gets long.
- Comments only for what the code can't say: a decision that isn't obvious, a game
  quirk, a real risk. One short line.
- Player text is English.
- Any new location or item goes in the world's `catalog.json` first, with a new ID.
  IDs are never reused.

## Testing without the game

From the APWorld repository with its Python environment active (PowerShell):

```powershell
$env:AP_TEST_WORLDS = "doom_the_dark_ages"
python -m pytest -q worlds/doom_the_dark_ages/test test/general/test_ids.py
```

From this repository after configuring Maykr:

```
cmake --build build/maykr --target maykr-tests
ctest --test-dir build/maykr -C Release --output-on-failure
```

The tests use disposable profiles, an in-memory AP connection and a simulated game.
Verify Shrine payments and native checkpoints in the game.

`maykr-client` runs the same AP session as the game, with a fake engine. Point it to a
local Archipelago server to try connecting, checks, received items, offline checks and
DeathLink without starting DOOM.
