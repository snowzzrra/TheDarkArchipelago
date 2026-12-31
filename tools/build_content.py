import argparse
from copy import deepcopy
import json
from zlib import crc32
import re
import shutil
import subprocess
import tempfile
import tomllib
from pathlib import Path
from textwrap import indent
from zipfile import BadZipFile, ZipFile

ROOT = Path(__file__).resolve().parents[1]
CONTENT = ROOT / "content"
OUTPUT = ROOT / "build" / "content"
MOD = "TheDarkArchipelago"


def replace(text, old, new, count=1):
    found = text.count(old)
    if not old or found != count:
        raise ValueError(f"expected {count} match(es) for {old[:120]!r}, found {found}")
    return text.replace(old, new)


def field(text, name, depth=None):
    tabs = r"\t*" if depth is None else "\t" * depth
    pattern = rf"^({tabs}){re.escape(name)} = \{{\n.*?^\1\}}\n"
    matches = list(re.finditer(pattern, text, re.MULTILINE | re.DOTALL))
    if len(matches) != 1:
        raise ValueError(f"expected one {name} block, found {len(matches)}")
    return matches[0][0]


def edit(text, changes):
    for args in changes.pop("replace", []):
        text = replace(text, *args)
    for name in changes.pop("drop", []):
        text = replace(text, field(text, name), "")
    if changes:
        raise ValueError(f"unknown instructions: {', '.join(changes)}")
    return text


def edit_pickup(entity, component):
    marker = re.findall(r'automapPropertiesDecl = "automapProperties/[^"]+";', entity)
    if len(marker) != 1:
        raise ValueError("expected one automap marker")
    entity = replace(entity, marker[0], 'automapPropertiesDecl = "automapProperties/archipelago/pickup";')
    entity = replace(entity, 'sendNotableItemTelemetryEvent = true;',
                     'thinkComponentDecl = "propCoopRotateBob/bob_rotate";')
    for key in ("useableComponentDecl", "useableComponentDeclUltraNightmare"):
        values = re.findall(rf'{key} = "([^"]+)";', entity)
        if not values and key.endswith("UltraNightmare"):
            continue
        if len(values) != 1:
            raise ValueError(f"expected one {key}")
        entity = replace(entity, f'{key} = "{values[0]}";', f'{key} = "propItem/propitem/archipelago/{component}";')
    return entity.replace("equipOnPickup = true;", "equipOnPickup = false;")


def pickups(rows):
    templates = tomllib.loads((CONTENT / "pickups.toml").read_text("utf-8"))
    for row in rows:
        if row.get("event") != "EntityOnPickUp" or row["category"] == "Secret Key":
            continue
        name = row["entity"]
        kind = row["category"]
        if "gold_small_" in name:
            amount = row["physical"]["Gold"]
            yield dict(templates["gold_small"], entities=[name], pickup_item=f"gold_{amount}", amount=amount)
            continue
        if kind in ("Gold", "Gold Chest"):
            kind = "gold_large" if row["physical"].get("chests") else "gold_medium"
        if kind == "gold_large":
            for key in templates:
                if key.startswith(("info_", "func_", "sound_")):
                    yield dict(templates[key], entities=[name.replace("target_melee_gold_large_melee", key)])
        yield dict(templates["Toy" if kind == "Skin" else kind], entities=[name])


def edit_map(text, edits):
    pickup = (CONTENT / "recipes/mapentities/pickup.render").read_text("utf-8")
    pickup = indent(pickup, "\t" * 4)
    targets = {}
    for change in edits:
        for name in change.pop("entities"):
            if name in targets:
                raise ValueError(f"duplicate entity: {name}")
            targets[name] = change

    seen = set()
    bars = sum(change.get("amount", 0) for change in targets.values())
    if bars != text.count('automapPropertiesDecl = "automapProperties/automapproperties/gold_bar";'):
        raise ValueError("Gold total differs from the original bars")

    def apply(match):
        name = match[1]
        if name not in targets:
            return "" if 'automapProperties/automapproperties/gold_bar"' in match[0] else match[0]
        try:
            if name in seen:
                raise ValueError("ambiguous entity")
            seen.add(name)
            changes = targets[name].copy()
            changes.pop("amount", None)
            model = changes.pop("pickup_model", None)
            component = changes.pop("pickup_item", "check") if model else None
            entity = edit(match[0], changes)
            if model:
                entity = edit_pickup(entity, component)
                entity = replace(entity, f'\t\t\t\tmodel = "{model}";\n', pickup)
            return entity
        except ValueError as error:
            raise ValueError(f"{name}: {error}") from error

    text = re.sub(r"(?ms)^entity \d+ \{\n(?:\t(?!entityDef )[^\n]*\n)*\tentityDef (\S+) \{.*?^\t\}\n\}\n", apply, text)
    if missing := targets.keys() - seen:
        raise ValueError(f"missing entities: {', '.join(sorted(missing))}")
    return text


def shield_impacts(text, guards):
    original = field(text, "materialInteractionBehaviorMap", depth=3)
    entries = re.findall(r"(?ms)^\t{4}item\[\d+\] = \{\n(.*?)^\t{4}\}\n", original)
    if not entries or f"num = {len(entries)};" not in original:
        raise ValueError("unexpected shield interaction table")
    for index, material, form, perk, damage in sorted(guards, reverse=True):
        target = f'physicalType = "{material}";\nformType = "{form}";\n'
        if index >= len(entries) or not entries[index].startswith(indent(target, "\t" * 5)):
            raise ValueError(f"unexpected shield interaction at {index}")
        guard = target + f'mustNotHavePerk = "{perk}";\nperkOnlyNeedsToBeOwned = true;\nbehaviorType = "STB_DEFAULT";\n'
        for key in ("damage", "passthroughDamage", "bounceDamage", "superBounceDamage", "rejectedDamage"):
            guard += f'{key}Decl = "{damage}";\n'
        entries.insert(index, indent(guard, "\t" * 5))
    items = "".join(f"\t\t\t\titem[{i}] = {{\n{entry}\t\t\t\t}}\n" for i, entry in enumerate(entries))
    updated = f"\t\t\tmaterialInteractionBehaviorMap = {{\n\t\t\t\tnum = {len(entries)};\n{items}\t\t\t}}\n"
    return replace(text, original, updated)


def reward(name, events):
    if name not in events:
        raise ValueError(f"unknown receipt: {name}")
    return f"""completeEvent = {{
	logicEventProperties = {{
		event = {{
			decl = "idDeclLogicLibrary:archipelago/receipts";
			id = {events[name]};
			string = "logicLibrary:archipelago/receipts:{name}";
		}}
	}}
}}
"""


def edit_quest(text, quest, events):
    ident = quest.pop("id")
    if text.count(f'questId = "{ident}";') != 1:
        raise ValueError(f"missing quest: {ident}")
    if quest.pop("drop_reward", False):
        text = replace(text, field(text, "reward", depth=2), "")
    steps = field(text, "questSteps")
    entries = re.findall(r"(?ms)^\t{3}item\[\d+\] = \{\n.*?^\t{3}\}\n", steps)
    for step, event in quest.pop("purchases", {}).items():
        matches = [entry for entry in entries if f'identifier = "{step}";' in entry]
        if len(matches) != 1:
            raise ValueError(f"expected one purchase step {step}, found {len(matches)}")
        perks = field(matches[0], "perks")
        receipt = indent(reward(event, events), "\t" * 6)
        # the Arsenal reads weapon rows and alternatives from the reward list
        if ident.startswith("quest_unlockable_weapon_"):
            receipt = perks + receipt
        updated = matches[0].replace(perks, receipt)
        text = replace(text, matches[0], updated)
    if "mastery" in quest:
        anchor = "\t\treward = {\n"
        text = replace(text, anchor, anchor + indent(reward(quest.pop("mastery"), events), "\t" * 3))
    return edit(text, quest)


def mastery_variants(mod, source, text):
    quest, = re.findall(r'questId = "([^"]+)";', text)
    threshold, = re.findall(r'\bthreshold = (\d+);', field(text, "questSteps"))
    if 'inherit = "unlockable/weapons/base_weapon_mastery";' not in text or int(threshold) < 1:
        raise ValueError(f"unexpected mastery requirements for {quest}")
    for divisor in (2, 4):
        count = (int(threshold) + divisor - 1) // divisor
        variant = replace(text, f'"{quest}"', f'"ap{divisor}_{quest}"', 2)
        variant = replace(variant, f"threshold = {threshold};", f"threshold = {count};")
        asset = f"questdefs/archipelago/{source.stem}_{divisor}"
        dest = mod / "decls" / (asset + ".decl")
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(variant, encoding="utf-8", newline="\n")
        yield asset


def part_switch(chapters):
    first, *others = sorted(chapters, key=lambda chapter: chapter["number"])
    switch = crc32(b"AP checkpoint")
    loaded = crc32(b"AP map loaded")
    # the game opens the first part when the checkpoint is empty or unknown
    default = crc32(b"AP first part")
    nodes = [(default, 9000, "ExecuteConsoleCommand", f"tda_part {first['number']}")]
    cases, links = [], []
    for chapter in others:
        command = f"tda_part {chapter['number']}"
        target = crc32(command.encode())
        nodes.append((target, 9000 + 240 * len(nodes), "ExecuteConsoleCommand", command))
        for name in chapter["checkpoints"]:
            pin = crc32(name.encode())
            cases.append(f"""item[{len(cases)}] = {{
    id = {pin};
    value "idLogicVariableModelAtomicString" {{
        value = "{name}";
    }}
}}
""")
            # each case leaves the switch through pin id * 4 + 3
            links.append((crc32(f"{pin} {target}".encode()), switch, (pin * 4 + 3) & 0xffffffff, target, 0))
    if len({link[2] for link in links}) != len(links):
        raise ValueError("Overlapping chapter checkpoints")
    links.extend([(loaded + 1, loaded, 0, default, 0), (default + 1, default, 1, switch, 1),
                  (loaded + 2, loaded, 2, switch, 2)])
    body = f'    typeName = "AtomicString";\n    cases = {{\n        num = {len(cases)};\n'
    body += indent("".join(cases), "        ") + "    }\n"
    nodes.extend([(loaded, 9000, "MapLoaded_v2", ""), (switch, 9000, "Switch", body)])
    return dict(nodes=nodes, links=links)


def node(node_id, y, model, value):
    if model in {"MapLoaded_v2", "Switch"}:
        return f'id = {node_id};\nmodel "idLogicNodeModel{model}" {{\n{value}}}\n'

    command = model == "ExecuteConsoleCommand"
    pin = {"EntityOnActivated": 1, "EntityOnPickUp": 2, "ExecuteConsoleCommand": 2}[model]
    return f"""id = {node_id};
model "idLogicNodeModel{model}" {{
}}
pos = {{
	x = {980 if command else 0};
	y = {y};
}}
pins = {{
	num = 1;
	item[0] = {{
		id = {pin};
		variableModel "idLogicVariableModel{'String' if command else 'Entity'}" {{
			value = "{value}";
		}}
	}}
}}
"""


def link(link_id, origin, out_pin, target, in_pin):
    return f"""id = {link_id};
fromNodeId = {origin};
fromPinId = {out_pin};
toNodeId = {target};
toPinId = {in_pin};
"""


def graph_array(key, entries):
    items = "".join(f"\t\t\titem[{i}] = {{\n{entry}\t\t\t}}\n" for i, entry in enumerate(entries))
    return f"\t\t{key} = {{\n\t\t\tnum = {len(entries)};\n{items}\t\t}}\n"


def edit_graph(text, graph):
    for link_id, origin, out_pin, old, pin, new, new_pin in graph.pop("redirect", []):
        match = re.search(rf"(?m)^(\t+)id = {link_id};$", text)
        if not match:
            raise ValueError(f"missing link {link_id}")
        before = link(link_id, origin, out_pin, old, pin)
        after = link(link_id, origin, out_pin, new, new_pin)
        text = replace(text, indent(before, match[1]), indent(after, match[1]))

    # links use node IDs, but Atlan expects consecutive item indices
    for key, render in (("nodes", node), ("links", link)):
        original = field(text, key, depth=2)
        entries = re.findall(r"(?ms)^\t{3}item\[\d+\] = \{\n(.*?)^\t{3}\}\n", original)
        if not entries or original != graph_array(key, entries):
            raise ValueError(f"unexpected {key} array")
        if key == "nodes":
            entries = [entry for entry in entries if 'model "idLogicNodeModelComment"' not in entry]
            for node_id in graph.pop("remove_nodes", []):
                entry, = (e for e in entries if e.lstrip().startswith(f"id = {node_id};"))
                entries.remove(entry)
        else:
            for link_id in graph.pop("remove_links", []):
                matches = [entry for entry in entries if entry.startswith(f"\t\t\t\tid = {link_id};\n")]
                if len(matches) != 1:
                    raise ValueError(f"expected one link {link_id}, found {len(matches)}")
                entries.remove(matches[0])
        entries.extend(indent(render(*row), "\t" * 4) for row in graph.pop(key, []))
        text = replace(text, original, graph_array(key, entries))
    return edit(text, graph)


def check_nodes(graph, rows, event):
    redirects = {row[5] for row in graph.get("redirect", [])}
    nodes, links = [], []
    for i, row in enumerate(rows):
        if row.get("event") in (None, "giveEssence") or row["category"] == "Secret Key":
            continue
        if event is not True and row["event"] != event:
            continue
        name = row["entity"]
        y = 9000 + 240 * i
        pickup = row["event"] == "EntityOnPickUp"
        model = "EntityOnPickUp" if pickup else "EntityOnActivated"
        command = crc32(f"ExecuteConsoleCommand tda_check {name}".encode())
        if command not in redirects:
            source = crc32(f"{model} {name}".encode())
            pin = 1 if pickup else 3
            edge = crc32(f"{source} {pin} {command} 0".encode())
            nodes.append((source, y, model, name))
            links.append((edge, source, pin, command, 0))
        nodes.append((command, y, "ExecuteConsoleCommand", f"tda_check {name}"))
    graph.update(nodes=nodes, links=links)


def assemble(extract, mod, catalog):
    shutil.copytree(CONTENT / "files", mod)
    library = (mod / "logicLibrary/archipelago/receipts.decl").read_text("utf-8")
    events = {name: key for key, name in re.findall(r'id = (\d+);\s+name = "([^"]+)";', library)}
    recipes = CONTENT / "recipes"
    masteries = []
    campaign = next(c for c in catalog["campaigns"] if c["key"] == "campaign/main")
    maps = {}
    parts = {}
    for chapter in campaign["chapters"]:
        if chapter["number"] <= campaign["published_through"]:
            name = chapter["map"].removeprefix("maps/").removesuffix(".map")
            maps.setdefault(name, []).extend(chapter["locations"])
            if "checkpoints" in chapter:
                parts.setdefault(Path(name).parent, []).append(chapter)
    targets = {path.relative_to(recipes).with_suffix(""): tomllib.loads(path.read_text("utf-8"))
               for path in sorted(recipes.rglob("*.toml"))}
    instances = {path.stem: targets.pop(path) for path in list(targets)
                 if path.parent == Path("logicEntity/archipelago")}
    resources = assets = ""
    amounts = set()
    for name, rows in maps.items():
        changes = list(pickups(rows))
        amounts.update(change["amount"] for change in changes if "amount" in change)
        extra = sorted({"propItem/propitem/archipelago/" + change["pickup_item"]
                        for change in changes if "pickup_item" in change})
        for row in rows:
            if row.get("funds"):
                target = Path("decls/questdefs") / (row["decl"] + ".decl")
                targets[target] = dict(quest=dict(id=row["quest"], drop_reward=True))
            kind = "leader" if row["category"] == "Essence" else row.get("event")
            if kind not in instances:
                continue
            recipe = deepcopy(instances[kind])
            original = recipe["source"].removesuffix(".decl")
            asset = f"logicEntity/archipelago/{kind}_{row['id']}"
            extra.append(asset)
            entities = row.get("templates", [row.get("source", row["entity"])])
            changes.append(dict(entities=entities, replace=[[original, asset, recipe.pop("references", 1)]]))
            graph = recipe["graph"]
            commands = recipe.pop("commands")
            graph["nodes"] = [[key, 9000 + i * 240, "ExecuteConsoleCommand", "tda_check " + row["entity"]]
                              for i, key in enumerate(commands)]
            targets[Path(asset + ".decl")] = recipe
        if not changes:
            continue
        target = Path("mapentities") / ("maps@" + name.replace("/", "@") + ".mapentities")
        targets[target] = {"edits": changes}
        resources += f'    "{name}" {{\n        pickups\n'
        if extra:
            key = name.split("/")[-1]
            resources += f"        {key}\n"
            assets += f"    {key} {{\n" + "".join(f'        "{a}"\n' for a in extra) + "    }\n"
        resources += "    }\n"
    gold = Path("decls/propitem/propitem/archipelago/gold_small.decl")
    template = targets.pop(gold)
    for amount in amounts:
        count = f"count = {amount};\n\t\t\t\t"
        targets[gold.with_stem(f"gold_{amount}")] = dict(template, replace=[
            *template["replace"], ["currencyStat = ", count + "currencyStat = ", 2]])
    for target, recipe in targets.items():
        try:
            graph = recipe.get("graph", {})
            if graph.pop("parts", False):
                graph.update(part_switch(parts[Path(*target.parts[2:5])]))
            if event := graph.pop("checks", False):
                folder = Path(*target.parts[2:5])
                rows, = [rows for name, rows in maps.items() if Path(name).parent == folder]
                check_nodes(graph, rows, event)
            mastery = "mastery" in recipe.get("quest", {})
            source = extract / recipe.pop("source", target)
            if not source.is_file():
                raise ValueError(f"missing extracted resource: {source}")
            text = source.read_text("utf-8")
            if target.parent == Path("logicEntity/archipelago"):
                original = source.relative_to(extract / "logicEntity").with_suffix("").as_posix()
                text = text.replace(original, target.relative_to("logicEntity").with_suffix("").as_posix())
            if "edits" in recipe:
                text = edit_map(text, recipe.pop("edits"))
            if "quest" in recipe:
                text = edit_quest(text, recipe.pop("quest"), events)
            if "graph" in recipe:
                text = edit_graph(text, recipe.pop("graph"))
            if "shield_impacts" in recipe:
                text = shield_impacts(text, recipe.pop("shield_impacts"))
            if target.suffix == ".decl":
                text = re.sub(r"(?m)^\t*comments? = .*?;\n", "", text)
            text = edit(text, recipe)
            dest = mod / target
            if dest.exists():
                raise ValueError("file supplied both as a recipe and as a complete asset")
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_text(text, encoding="utf-8", newline="\n")
            if mastery:
                masteries.extend(mastery_variants(mod, target, text))
        except (KeyError, TypeError, ValueError, OSError) as error:
            raise ValueError(f"{target}: {error}") from error
    manifest = mod / "darkagesmod.txt"
    shared = "    shared {\n"
    text = replace(manifest.read_text("utf-8"), "}\nassets =", resources + "}\nassets =")
    text = text.removesuffix("}\n") + assets + "}\n"
    assets = "".join(f'        "{name}"\n' for name in masteries)
    manifest.write_text(replace(text, shared, shared + assets), encoding="utf-8", newline="\n")


def build(extract, packager, output, catalog, gamedir=None, logo=None):
    if not packager.is_file():
        raise ValueError(f"Atlan Mod Packager not found: {packager}")
    if not packager.with_name("oo2core_9_win64.dll").is_file():
        raise ValueError("Place oo2core_9_win64.dll beside Atlan Mod Packager for offline builds.")
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output) as temp:
        mod = Path(temp) / MOD
        assemble(extract, mod, catalog)
        if logo:
            shutil.copytree(logo / "image", mod / "image", dirs_exist_ok=True)
        archive = mod.with_suffix(".zip")
        command = [packager, "--input", mod, "--output", archive]
        if gamedir:
            command.extend(["--gamedir", gamedir.resolve()])
        subprocess.run(command, cwd=temp, check=True)
        if not archive.is_file():
            raise ValueError("Atlan created no ZIP. Check --gamedir and packager_log.txt.")
        with ZipFile(archive) as package:
            bad = package.testzip()
            if bad or "darkagesmod.txt" not in package.namelist():
                raise ValueError(f"invalid package entry: {bad or 'darkagesmod.txt'}")
            manifest = package.read("darkagesmod.txt").decode("utf-8")
            # Atlan can skip an image and still exit successfully
            for name in re.findall(r'"(image/[^"]+)"', manifest):
                if name not in package.namelist() or not package.read(name).startswith(b"ATIM"):
                    raise ValueError(f"Atlan failed to encode {name}. Check packager_log.txt.")
        dest = output / MOD
        if dest.exists():
            for path in dest.rglob("*"):
                if path.is_file() and not (mod / path.relative_to(dest)).is_file():
                    raise ValueError(f"unexpected file in build folder: {path}")
        shutil.copytree(mod, dest, dirs_exist_ok=True)
        archive.replace(output / archive.name)
        print(f"Built {output / archive.name}")


def main():
    parser = argparse.ArgumentParser(
        description="Build and package The Dark Archipelago with Atlan.",
        formatter_class=argparse.ArgumentDefaultsHelpFormatter,
    )
    parser.add_argument("--extract", type=Path, required=True, help="Atlan Resource Extractor output for your game install")
    parser.add_argument("--catalog", type=Path, required=True)
    parser.add_argument("--packager", type=Path, required=True,
                        help="Atlan Mod Packager executable")
    parser.add_argument("--gamedir", type=Path, help="Game directory if the Packager is installed elsewhere")
    parser.add_argument("--output", type=Path, default=OUTPUT, help="Destination for the mod folder and ZIP")
    args = parser.parse_args()
    try:
        build(args.extract.resolve(), args.packager.resolve(), args.output.resolve(), json.loads(args.catalog.read_bytes()), args.gamedir)
    except (ValueError, OSError, BadZipFile, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Build failed: {error}\n")


if __name__ == "__main__":
    main()
