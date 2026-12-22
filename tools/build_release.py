import argparse
import json
import re
import subprocess
import tempfile
from io import BytesIO
from pathlib import Path
from zipfile import ZIP_DEFLATED, BadZipFile, ZipFile

import build_content
import build_logo

WORLD = "doom_the_dark_ages"
OUTPUT = build_content.ROOT / "build" / "release"
LICENSES = build_content.ROOT / "maykr" / "LICENSES.txt"
OBJ = build_content.ROOT.parent / "DoomEternal-AP-Mod/assets/source/archipelago_logo/ArchipelagoLogo_prepared.obj"
APPLY = r"""@echo off
setlocal
cd /d "%~dp0" || exit /b 1
for %%F in (AtlanModLoader.exe StageLogo.exe ArchipelagoLogo.lwo) do (
    if not exist ".\%%F" (
        echo Missing %%F in the game folder. Check the Atlan and Archipelago installation.
        pause
        exit /b 1
    )
)
set "stamp=.archipelago-%RANDOM%-%RANDOM%.tmp"
type nul > "%stamp%" || exit /b 1
".\AtlanModLoader.exe" --nolaunch --gamedir "%CD%"
if errorlevel 1 goto failed
echo Installing and verifying the 3D Archipelago pickup...
".\StageLogo.exe" --since "%stamp%"
if errorlevel 1 goto failed
del "%stamp%"
exit /b 0
:failed
del "%stamp%"
echo Apply Mods failed. Check the error above and modloader_log.txt before launching DOOM.
pause
exit /b 1
"""


def read_required(path):
    data = path.read_bytes()
    if not data:
        raise ValueError(f"Empty file: {path}")
    return data


def check_world(data, catalog, version):
    with ZipFile(BytesIO(data)) as world:
        for name in ("catalog.json", "archipelago.json", "__init__.py", "client.py"):
            if world.namelist().count(f"{WORLD}/{name}") != 1:
                raise ValueError(f"Expected one {WORLD}/{name} in the APWorld.")
        if world.read(f"{WORLD}/catalog.json") != catalog:
            raise ValueError("The catalog.json beside winmm.dll differs from the one in the APWorld.")
        manifest = json.loads(world.read(f"{WORLD}/archipelago.json"))
        if manifest.get("world_version") != version:
            raise ValueError(f"The APWorld version must match {version}.")
        bad = world.testzip()
        if bad:
            raise ValueError(f"Corrupt APWorld entry: {bad}")


def build(version, extract, packager, maykr_build, apworld, output, gamedir=None, logo_obj=OBJ):
    dll = read_required(maykr_build / "winmm.dll")
    helper = read_required(maykr_build / "StageLogo.exe")
    catalog = read_required(maykr_build / "catalog.json")
    world = read_required(apworld)
    licenses = read_required(LICENSES)
    check_world(world, catalog, version)

    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output) as temp:
        stage = Path(temp)
        logo = stage / "logo"
        model = build_logo.build(logo_obj, gamedir or packager.parent, logo)
        build_content.build(extract.resolve(), packager.resolve(), stage, json.loads(catalog), gamedir, logo)
        mod = stage / build_content.MOD
        manifest = (mod / "darkagesmod.txt").read_text("utf-8")
        match = re.search(r'^\s*version\s*=\s*"([\w.+-]+)"', manifest, re.MULTILINE)
        if not match or match[1] != version:
            raise ValueError(f"The version in darkagesmod.txt must match {version}.")

        archive = stage / f"DOOM-The-Dark-Ages-Archipelago-{version}.zip"
        with ZipFile(archive, "w", ZIP_DEFLATED) as package:
            for path in sorted(mod.rglob("*")):
                if path.is_file():
                    package.write(path, Path("mods") / path.relative_to(stage))
            package.writestr("Apply Mods.cmd", APPLY.replace("\n", "\r\n"))
            package.writestr("StageLogo.exe", helper)
            package.write(model, "ArchipelagoLogo.lwo")
            package.writestr("ModLoaderSettings.txt", ":NOLAUNCH=1\r\n")
            package.writestr("winmm.dll", dll)
            package.writestr("catalog.json", catalog)
            package.writestr("LICENSES.txt", licenses)
            package.writestr(f"{WORLD}.apworld", world)
        destination = archive.replace(output / archive.name)
        print(f"Built {destination}")


def main():
    parser = argparse.ArgumentParser(description="Build The Dark Archipelago release ZIP.")
    parser.add_argument("--version", required=True, help="Release version, e.g. 0.1.1")
    parser.add_argument("--extract", type=Path, required=True, help="Atlan Resource Extractor output")
    parser.add_argument("--packager", type=Path, required=True, help="Atlan Mod Packager executable")
    parser.add_argument("--gamedir", type=Path, help="Game directory if the Packager is installed elsewhere")
    parser.add_argument("--maykr-build", type=Path, required=True,
                        help="Folder containing winmm.dll, StageLogo.exe and catalog.json")
    parser.add_argument("--apworld", type=Path, required=True, help="Path to doom_the_dark_ages.apworld")
    parser.add_argument("--logo-obj", type=Path, default=OBJ, help="Prepared Archipelago OBJ beside its atlas")
    parser.add_argument("--output", type=Path, default=OUTPUT, help="Destination folder (default: build/release)")
    args = parser.parse_args()
    try:
        build(args.version, args.extract, args.packager, args.maykr_build, args.apworld, args.output.resolve(),
              args.gamedir, args.logo_obj)
    except (ValueError, OSError, BadZipFile, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Release failed: {error}\n")


if __name__ == "__main__":
    main()
