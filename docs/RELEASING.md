# Building a release

A release is one ZIP with everything a player copies into the game, plus the APWorld.

## 1. Check the sources

- `ModernDoomAPWorld` on `doom_the_dark_ages` and this repository on `main`, both clean.
- The world and this repository use the same release version.
- Your game extraction matches the current Steam build. Extract again if the game updated.

## 2. Build the APWorld

From `ModernDoomAPWorld`, run Archipelago's **Build APWorlds** and take
`doom_the_dark_ages.apworld` from `build/apworlds/`.

## 3. Build Maykr Core

Build Release as in [Developing](DEVELOPMENT.md#maykr-core). Use the same world commit
as the APWorld.

## 4. Build the release ZIP

From this repository, point `--maykr-build` at the CMake Release folder containing
`winmm.dll`, `StageLogo.exe` and `catalog.json`. The logo OBJ and its matching
`archipelago_logo_atlas.png` belong in the same directory. The default source is
`../DoomEternal-AP-Mod/assets/source/archipelago_logo/ArchipelagoLogo_prepared.obj`.
Use `--logo-obj` to select another copy.

```
python tools/build_release.py --version <version> ^
  --extract "<your extraction>" --packager "<path to AtlanModPackager.exe>" ^
  --gamedir "<game directory>" ^
  --maykr-build build/maykr/Release ^
  --apworld ../ModernDoomAPWorld/build/apworlds/doom_the_dark_ages.apworld
```

The script checks that both copies of `catalog.json` match byte for byte. It runs
`build_logo.py` to generate the v81 model and the two pickup textures, builds the
mod with those textures and writes the package to `build/release/`.
`maykr/LICENSES.txt` goes in the ZIP. Update it when a library in Maykr changes.

```
DOOM-The-Dark-Ages-Archipelago-<version>.zip
  mods/TheDarkArchipelago/
  Apply Mods.cmd
  StageLogo.exe
  ArchipelagoLogo.lwo
  ModLoaderSettings.txt
  winmm.dll
  catalog.json
  LICENSES.txt
  doom_the_dark_ages.apworld
```

## 5. Check the package before publishing

1. Install it on a clean game copy as a player would, following [INSTALL](INSTALL.md).
   Check that `Apply Mods.cmd` runs Atlan with `--nolaunch` and that `StageLogo.exe`
   verifies every pickup map. Run `StageLogo.exe` again and check that `base/meta.resources`
   and both `base/modarchives/common_mod.*` files stay byte for byte identical.
2. Generate a room with the APWorld from the package and connect through the client.
3. Make a check, receive an item, close the game, open it again and confirm nothing
   was lost or given twice.
4. On Linux, repeat the connection with the Proton launch option.
