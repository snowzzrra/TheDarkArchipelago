# Installing DOOM: The Dark Ages Archipelago

You need DOOM: The Dark Ages on Steam, [Archipelago](https://github.com/ArchipelagoMW/Archipelago/releases),
the [Atlan Mod Loader](https://github.com/FlavorfulGecko5/EntityAtlan/releases/tag/ModLoader) and this
mod's release ZIP. Close the game before installing.

## Install

1. Double-click `doom_the_dark_ages.apworld` to add the game to Archipelago.
2. Extract the Atlan Mod Loader into the game folder (the one with `DOOMTheDarkAges.exe`).
3. Copy `mods`, `winmm.dll`, `catalog.json`, `StageLogo.exe`, `ArchipelagoLogo.lwo`,
   `Apply Mods.cmd` and `ModLoaderSettings.txt` into the game folder.
   When updating, replace the entire `mods/TheDarkArchipelago`
   folder. If you have your own Atlan Mod Manager settings, keep them and set
   `:NOLAUNCH=1` in `ModLoaderSettings.txt`.
4. Close DOOM and run `Apply Mods.cmd` from the game folder. It runs Atlan with
   `--nolaunch`, then runs `StageLogo.exe` to install and verify the 3D pickup
   in the new archives. Keep `ArchipelagoLogo.lwo` beside the executable.
   Run this script every time you apply mods. You don't need Python.

On Linux, also set the game's Steam launch options to `WINEDLLOVERRIDES="winmm=n,b" %command%`.

## Play

1. Open the Archipelago Launcher and choose **DOOM The Dark Ages Client**.
2. Enter the server address and click **Connect**.
3. Follow the prompts for your room password (if needed) and slot name.
4. Once connected, type `/launch` in chat to start the game through Steam.
   Leave the client open for chat and hints.
5. Choose **New Game** in an empty campaign slot. Maykr links it to your room
   automatically. Choose any difficulty and adjust the modifiers you like.
6. On later visits, connect to the same room and choose **Continue** on that save.

Keep a separate save for each active room and leave your regular campaigns alone.
Deleting a save in the game frees that slot for **New Game** in any room.
Maykr keeps each room's Archipelago progress separately. It cannot restore a
deleted game save.

## Uninstall

Remove `mods/TheDarkArchipelago`, `winmm.dll`, `catalog.json`, `StageLogo.exe`,
`ArchipelagoLogo.lwo` and `Apply Mods.cmd`.
Remove `ModLoaderSettings.txt` if you copied it from the release.
Restore your Atlan settings and verify the game files in Steam.

## Problems

If the pickup check fails, keep DOOM closed. A missing or stale archive means
Atlan didn't rebuild all three files. Check `modloader_log.txt` for missing
or disabled assets, then run `Apply Mods.cmd` again. Steam file verification
restores the original archive references and mask.

If the game never connects, check `%LOCALAPPDATA%\TheDarkArchipelago\maykr.log`
in your Windows or Proton profile. Look for `Connected. Campaign history verified.`
If the log is missing, check the location of `winmm.dll` and the launch option on Linux.
When [reporting a problem](https://github.com/snowzzrra/TheDarkArchipelago/issues/new/choose),
include the relevant lines from `maykr.log` and `modloader_log.txt`. Keep `connection.json`
private because it can contain your room password.
