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
2. Enter the server address and click **Connect**.
3. Follow the prompts for your room password (if needed) and slot name.
4. Once connected, type `/launch` in chat to start the game through Steam.
   Leave the client open for chat and hints.

Each room has its own progress, apart from your normal campaigns.

## Uninstall

Delete `mods/TheDarkArchipelago`, `winmm.dll` and `catalog.json`, then verify the game files in Steam.

## Problems

If the game never connects, check `%LOCALAPPDATA%\TheDarkArchipelago\maykr.log`
in your Windows or Proton profile. Look for `Connected. Campaign history verified.`
If the log is missing, check the location of `winmm.dll` and the launch option on Linux.
When [reporting a problem](https://github.com/snowzzrra/TheDarkArchipelago/issues/new/choose),
include the relevant lines from `maykr.log` and `modloader_log.txt`. Keep `connection.json`
private because it can contain your room password.
