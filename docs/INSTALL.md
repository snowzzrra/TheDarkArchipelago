# Installing DOOM: The Dark Ages Archipelago

This guide takes you from a fresh download to playing in an Archipelago room.
If something goes wrong, jump to [Common problems](#common-problems) at the end.

## What you need

- **DOOM: The Dark Ages on Steam.**
- **This mod's release ZIP**, the same version as the APWorld used to make the room.
- **[Atlan Mod Loader](https://github.com/FlavorfulGecko5/EntityAtlan/releases/tag/ModLoader)** 10.1 or newer.
- **[Archipelago](https://github.com/ArchipelagoMW/Archipelago/releases)** installed, for the client and the Text Client.
- **Your room details**: server address (like `archipelago.gg:38281`), your player
  name, and the password if the room has one.
- **The game closed** while you install or update anything.

## Step 1 — Get a room

If someone already made the room, skip to [Step 2](#step-2--install-the-mod).

1. Install `doom_the_dark_ages.apworld`: double-click it, or open it from the
   Archipelago Launcher, then restart the Archipelago Launcher.
2. Make your player YAML with the [Options Creator](https://archipelago.gg/games)
   or from the template the Archipelago Launcher generates.
3. Generate the room in Archipelago with that file, or send it to whoever hosts.

Your options are fixed when the room is generated. Changing the YAML later doesn't
change a room that already exists.

## Step 2 — Install the mod

You do this once. The mod is the same for every room.

1. Extract the Atlan Mod Loader into the game folder (the one with `DOOMTheDarkAges.exe`).
2. From this release, copy the `TheDarkArchipelago` folder into the game's `mods` folder
   and `winmm.dll` and `catalog.json` next to `DOOMTheDarkAges.exe`.
3. Run `AtlanModLoader.exe` and wait for it to finish.

The loader changes `DOOMTheDarkAges.exe`. To go back to the unmodded game, remove
`winmm.dll`, `catalog.json` and the mod, then verify the game files in Steam.

### On Linux (Steam + Proton)

Do the same steps inside the game folder, running `AtlanModLoader.exe` through Proton.
Then, in Steam, open the game's **Properties** and set the launch options to:

```
WINEDLLOVERRIDES="winmm=n,b" %command%
```

Without that line the game ignores `winmm.dll` and never connects.

## Step 3 — Connect and play

1. Open the Archipelago Launcher and choose **DOOM The Dark Ages Client**.
2. Type the server, your player name and the password (if any), then **Play**.
3. The game starts through Steam and connects by itself.

Use the Archipelago **Text Client** for chat and hints.

### Your saves

Each room has its own progress, kept apart from your normal campaigns. Coming back to
a room continues where you left off, and items you received while offline arrive when
you load in.

## Common problems

- **The game starts but never connects.** Check that `winmm.dll` is next to
  `DOOMTheDarkAges.exe` and, on Linux, that the launch option above is set.
- **The client says the game was not found.** Start the game once through Steam, then
  open the client again.
- **The loader refuses the game version.** A game update came out. Wait for a matching
  Atlan Mod Loader and mod release.
- **Something else.** [Open a GitHub issue](https://github.com/snowzzrra/TheDarkArchipelago/issues/new/choose)
  and attach `modloader_log.txt` from the game folder.
