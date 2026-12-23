"""Run the local Dark Ages playtest with the Archipelago checkout's Python environment."""

import argparse
import asyncio
from collections import Counter
from functools import partial
import json
import logging
import math
import os
from pathlib import Path
import pickle
import re
import secrets
import sys
import zlib

ROOT = Path(__file__).resolve().parents[2]
HOST = "127.0.0.1"
SLOT = "Playtest"
TAG = "TDAPlaytest"
GEAR = {"weapon", "melee", "shield", "shield_ability", "rune", "upgrade", "essence", "secret_key"}


def destinations(extract, chapters):
    launch = (extract / "decls/maplaunchoptions/campaign/chapter_select_main.decl").read_text("utf-8")
    entries = re.findall(r'item\[\d+] = \{([^}]+)}', launch)
    result = {}
    for chapter in chapters:
        number, start = chapter["number"], chapter["checkpoint"]
        entry = entries[number - 1]
        if (f'mapName = "{chapter["map"]}";' not in entry or f'mapStartingCheckpoint = "{start}";' not in entry
                or 'gameType = "GAME_TYPE_CAMPAIGN";' not in entry):
            raise ValueError(f"Chapter {number} does not match the extracted launch options.")
        path = extract / "mapentities" / (chapter["map"].replace("/", "@") + "entities")
        text = path.read_text("utf-8")
        names = set(re.findall(r'^\s*checkpointName = "([\w.-]+)";', text, re.M))
        if start not in names:
            raise ValueError(f"Missing initial checkpoint {start} in {path.name}.")
        if "checkpoints" in chapter:
            allowed = set(chapter["checkpoints"])
            if not allowed <= names or start not in allowed:
                raise ValueError(f"Invalid checkpoints for chapter {number}.")
            names = allowed
        names.remove(start)
        targets = {loc.get("spawn") or loc.get("source") or loc["entity"]: loc["id"]
                   for loc in chapter["locations"] if "entity" in loc and loc["category"] != "Hell Fighter"}
        points = {}
        for match in re.finditer(r"^\tentityDef (\S+) \{", text, re.M):
            if match[1] not in targets:
                continue
            entity = text[match.end():text.index("\n\t}", match.end())]
            pos = re.search(r"(?m)^\t\t\tspawnPosition = \{([^}]+)}", entity)
            if pos:
                xyz = dict(re.findall(r"([xyz]) = ([^;]+);", pos[1]))
                point = [float(xyz.get(axis, 0)) for axis in "xyz"]
                if all(map(math.isfinite, point)):
                    points[targets[match[1]]] = point
        result[number] = {"checkpoints": [start, *sorted(names)], "points": points}
    return result


def generate(folder, catalog):
    import Generate
    import Main

    players = folder / "players"
    players.mkdir(parents=True)
    options = {"chapter_order": "chapter_access", "goal_chapter_as_item": True,
               "split_shield_saw_capabilities": True, "add_secret_keys_to_pool": True, "trap_percentage": 0}
    player = {"name": SLOT, "game": catalog.GAME, catalog.GAME: options}
    (players / "playtest.yaml").write_text(json.dumps(player), encoding="utf-8")
    args = Generate.mystery_argparse(["--player_files_path", str(players), "--outputpath", str(folder),
                                     "--multi", "1", "--spoiler", "0"])
    Main.main(*Generate.main(args))
    archive, = folder.glob("AP_*.zip")
    return archive


async def play(args):
    import MultiServer as ap
    import websockets
    from worlds.doom_the_dark_ages import catalog
    from worlds.doom_the_dark_ages.client import DarkAgesContext, lock_profile

    class Room(ap.Context):
        def save(self, now=False):
            data = self.get_save()
            del data["game_options"]
            temp = self.path.with_suffix(".tmp")
            temp.write_bytes(zlib.compress(pickle.dumps(data)))
            temp.replace(self.path)
            return True

        def give(self, name):
            items = catalog.items
            received = self.start_inventory[1] + ap.get_received_items(self, 0, 1, True)
            owned = Counter(item.item for item in received)
            grants = []
            for label, item in items.items():
                gear = item["action"] in GEAR
                if name != label and not (name == "all" and gear):
                    continue
                count = 1
                if gear or item["action"] == "chapter_access":
                    remaining = item.get("tiers", 1) - owned[item["id"]]
                    count = remaining if name == "all" else min(remaining, 1)
                for _ in range(count):
                    grants.append(ap.NetworkItem(item["id"], -1, 0))
            if grants:
                ap.send_items_to(self, 0, 1, *grants)
                self.save()
                ap.send_new_items(self)
            logging.info("Playtest sent %d items for %s.", len(grants), name)

    class Client(DarkAgesContext):
        tags = DarkAgesContext.tags | {TAG}

        def connection_details(self):
            return {**super().connection_details(), "playtest": self.playtest_token}

        async def connect(self, address=None):
            if address != url:
                logging.warning("This client only connects to its playtest server.")
                return
            await super().connect(address)

        def on_package(self, cmd, packet):
            super().on_package(cmd, packet)
            if cmd == "Connected":
                if not self.listening() or self.server_seed_name != room.seed_name:
                    self.exit_event.set()
                    return
                print(f"Playtest ready at {url} ({room.seed_name}).", flush=True)
            if cmd == "Bounced" and TAG in packet.get("tags", ()):
                data = packet.get("data")
                if not isinstance(data, dict) or data.get("token") != self.playtest_token or reset.is_set():
                    return
                if data.get("reset") is True:
                    reset.set()
                elif isinstance(name := data.get("give"), str) and (name == "all" or name in catalog.items):
                    room.give(name)

    url = f"ws://{HOST}:{args.port}"
    # MultiServer logs the full Connect packet on refusal.
    server_log = logging.getLogger("playtest.server")
    server_log.disabled = True
    maps = destinations(args.extract, catalog.chapters)
    active = args.folder / "active.json"
    lock = lock_profile(active)
    client = Client()
    reset = asyncio.Event()
    try:
        reuse = not args.new and active.exists()
        if not reuse:
            archive = generate(args.folder / secrets.token_hex(8), catalog)
            run = secrets.token_hex(16)
            print(f"Generated {archive.name}.", flush=True)
        else:
            state = json.loads(active.read_text("utf-8"))
            archive = (args.folder / state["archive"]).resolve()
            run = state["run"]
            if not archive.is_relative_to(args.folder) or not re.fullmatch("[0-9a-f]{32}", run):
                raise ValueError("Invalid playtest state.")
            print(f"Reusing {archive.name}.", flush=True)
        while not client.exit_event.is_set():
            room = Room(HOST, args.port, "", secrets.token_hex(24), 1, 10, False, logger=server_log)
            room.load(str(archive))
            if room.connect_names != {SLOT: (0, 1)} or list(room.slot_data[1]["chapters"]) != list(maps):
                raise ValueError("Incompatible playtest room. Use --new.")
            room.seed_name = "tda-" + run
            room.path = archive.parent / (run + ".apsave")
            if room.path.exists():
                room.set_save(ap.restricted_loads(zlib.decompress(room.path.read_bytes())))
            elif reuse:
                raise ValueError("Missing playtest save. Use --new.")
            for ch in catalog.chapters:
                room.start_inventory[1].append(ap.NetworkItem(ch["access"]["id"], -2, 0))
            room.slot_data[1]["starting_chapters"] = [next(ch["number"] for ch in catalog.chapters if ch.get("slayer"))]
            client.playtest_token = secrets.token_hex(32)
            room.slot_data[1]["tda_playtest"] = {"token": client.playtest_token, "maps": maps}
            async with websockets.serve(partial(ap.server, ctx=room), HOST, args.port) as room.server:
                room.save()
                temp = active.with_suffix(".tmp")
                temp.write_text(json.dumps({"archive": str(archive.relative_to(args.folder)), "run": run}), "utf-8")
                temp.replace(active)
                reset.clear()
                client.username, client.password = SLOT, room.password
                await client.connect(url)
                if not client.ui_task and not args.nogui:
                    try:
                        client.run_gui()
                    except ImportError as error:
                        args.nogui = True
                        print(f"GUI unavailable ({error}). Using the console client.", flush=True)
                if not client.input_task:
                    client.run_cli()
                pending = [asyncio.create_task(event.wait()) for event in (reset, client.exit_event)]
                await asyncio.wait(pending, return_when=asyncio.FIRST_COMPLETED)
                for task in pending:
                    task.cancel()
                await client.disconnect()
            if reset.is_set():
                reuse = False
                run = secrets.token_hex(16)
                print("Playtest reset. Restart the game to mount the empty save.", flush=True)
    finally:
        await client.shutdown()
        lock.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--new", action="store_true", help="Generate a different room.")
    parser.add_argument("--port", type=int, default=38491)
    parser.add_argument("--folder", type=Path, default=ROOT / "work/playtest/room")
    parser.add_argument("--world", type=Path, default=ROOT / "DarkAges-AP-World")
    parser.add_argument("--extract", type=Path, default=ROOT / "work/da-extract/atlan")
    parser.add_argument("--nogui", action="store_true", help="Use the Archipelago console client.")
    args = parser.parse_args()
    if not 1 <= args.port <= 65535:
        parser.error("Invalid port.")
    args.folder = args.folder.resolve()
    (args.folder / "worlds").mkdir(parents=True, exist_ok=True)
    os.environ.update(SKIP_REQUIREMENTS_UPDATE="1", KIVY_NO_ARGS="1", KIVY_HOME=str(args.folder / "kivy"))
    sys.path.insert(0, str(args.world.resolve()))
    sys.dont_write_bytecode = True
    # the fork scopes world imports only in a test process
    import unittest
    os.environ["AP_TEST_WORLDS"] = "doom_the_dark_ages"
    import Utils
    Utils.user_path.cached_path = str(args.folder)
    logging.basicConfig(level=logging.INFO, format="%(message)s")
    logging.getLogger("websockets").setLevel(logging.WARNING)
    asyncio.run(play(args))


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
