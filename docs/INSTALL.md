# Installing DOOM: The Dark Ages Archipelago

You need DOOM: The Dark Ages on Steam, [Archipelago](https://github.com/ArchipelagoMW/Archipelago/releases),
the [Atlan Mod Loader](https://github.com/FlavorfulGecko5/EntityAtlan/releases/tag/ModLoader) and this
mod's release ZIP. Close the game before installing.

## Install

1. Double-click `doom_the_dark_ages.apworld` to add the game to Archipelago.
2. Extract the Atlan Mod Loader into the game folder (the one with `DOOMTheDarkAges.exe`).
3. Copy `mods`, `winmm.dll` and `catalog.json` from this release into the same folder.
4. Run `AtlanModLoader.exe`.

On Linux, also set the game's Steam launch options to `WINEDLLOVERRIDES="winmm=n,b" %command%`.

## Play

1. Open the Archipelago Launcher and choose **DOOM The Dark Ages Client**.
2. Enter the server, your name and the password, then **Play**.

Each room has its own progress, apart from your normal campaigns.

## Uninstall

Delete `mods/TheDarkArchipelago`, `winmm.dll` and `catalog.json`, then verify the game files in Steam.

## Problems

If the game never connects, check that `winmm.dll` is next to `DOOMTheDarkAges.exe` (and the
launch option on Linux). For anything else, [open an issue](https://github.com/snowzzrra/TheDarkArchipelago/issues/new/choose)
with `modloader_log.txt` from the game folder.
