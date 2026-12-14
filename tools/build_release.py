import argparse
import json
import re
import subprocess
import tempfile
from io import BytesIO
from pathlib import Path
from zipfile import ZIP_DEFLATED, BadZipFile, ZipFile

import build_content

WORLD = "doom_the_dark_ages"
OUTPUT = build_content.ROOT / "build" / "release"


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


def build(version, extract, packager, maykr_build, apworld, output, gamedir=None):
    dll = read_required(maykr_build / "winmm.dll")
    catalog = read_required(maykr_build / "catalog.json")
    world = read_required(apworld)
    check_world(world, catalog, version)

    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output) as temp:
        stage = Path(temp)
        build_content.build(extract.resolve(), packager.resolve(), stage, gamedir)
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
            package.writestr("Apply Mods.cmd", '@echo off\r\ncd /d "%~dp0" || exit /b 1\r\n'
                                              '".\\AtlanModLoader.exe" --nolaunch\r\n')
            package.writestr("ModLoaderSettings.txt", ":NOLAUNCH=1\r\n")
            package.writestr("winmm.dll", dll)
            package.writestr("catalog.json", catalog)
            package.writestr(f"{WORLD}.apworld", world)
        destination = archive.replace(output / archive.name)
        print(f"Built {destination}")


def main():
    parser = argparse.ArgumentParser(description="Build The Dark Archipelago release ZIP.")
    parser.add_argument("--version", required=True, help="Release version, e.g. 0.1.0")
    parser.add_argument("--extract", type=Path, required=True, help="Atlan Resource Extractor output")
    parser.add_argument("--packager", type=Path, required=True, help="Atlan Mod Packager executable")
    parser.add_argument("--gamedir", type=Path, help="Game directory if the Packager is installed elsewhere")
    parser.add_argument("--maykr-build", type=Path, required=True, help="Folder containing winmm.dll and catalog.json")
    parser.add_argument("--apworld", type=Path, required=True, help="Path to doom_the_dark_ages.apworld")
    parser.add_argument("--output", type=Path, default=OUTPUT, help="Destination folder (default: build/release)")
    args = parser.parse_args()
    try:
        build(args.version, args.extract, args.packager, args.maykr_build, args.apworld, args.output.resolve(),
              args.gamedir)
    except (ValueError, OSError, BadZipFile, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Release failed: {error}\n")


if __name__ == "__main__":
    main()
