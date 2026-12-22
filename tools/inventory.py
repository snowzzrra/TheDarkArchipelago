"""Draft a chapter inventory from an Atlan extraction. No game or server required."""

import argparse
from collections import Counter, defaultdict
from itertools import groupby
import json
from math import dist
from pathlib import Path
import re
import tomllib

from build_content import CONTENT, edit_map
from playtest import destinations


MARKERS = {
    "gold_bar": "Gold", "gold_stack": "Gold", "gold_chest": "Gold Chest",
    "extra_life": "Life Sigil", "collectable_toy": "Toy", "codex": "Codex",
    "collectable_weaponskin": "Skin", "key_keysecret": "Secret Key",
    "ruby_small": "Ruby", "ruby_large": "Wraithstone", "weapon_altar": "Shrine",
}
POD_ITEMS = {"Gauntlet": "Power Gauntlet", "Blackjack": "Shredder", "Shield Teeth": "Shield Saw",
             "Railspike Harpoon": "Impaler", "Plasma": "Cycler", "Choke": "Ravager",
             "Grendade Launcher": "Grenade Launcher"}
MAP_RECIPES = CONTENT / "recipes/mapentities"


def read(path):
    return path.read_text("utf-8")


def value(text, key):
    match = re.search(rf'\b{key} = "([^"]+)";', text)
    return match[1] if match else None


def point(text):
    # A spawn target can also contain the editor positions of its AI templates.
    match = re.search(r"^\t{3}spawnPosition = \{([^}]*)}", text, re.M)
    if match:
        xyz = dict(re.findall(r"([xyz]) = ([^;]+);", match[1]))
        return [float(xyz.get(axis, 0)) for axis in "xyz"]


def entities(text):
    sectors = dict(re.findall(r'item\[(\d+)] = "([^"]+)"', text.partition("\n}")[0]))
    result = {}
    for block in text.split("\nentity ")[1:]:
        header, sep, body = block.partition("\tentityDef ")
        if sep:
            name = body.split(" ", 1)[0]
            if name == "world":
                continue
            if name in result:
                raise ValueError(f"Duplicate entity {name}")
            result[name] = (sectors[header.split()[0]], body)
    return result


def enums(extract, path):
    return dict(re.findall(r'id = (\d+);\s+name = "([^"]+)"', read(extract / (path + ".decl"))))


def enum_values(body):
    return re.findall(r"valueId = \{\s+value = (\d+);", body)


def activations(body):
    return {key: targets for key, block in re.findall(r'name = "([^"]+)";(.*?)(?=name = "|$)', body, re.S)
            if key.lower().startswith("activate") and
            (targets := re.findall(r'item\[\d+] = "([^"]+)";', block))}


def clusters(points, radius):
    todo = dict(points)
    while todo:
        group = [next(iter(todo))]
        for name in group:
            p = todo.pop(name)
            group.extend(k for k, q in todo.items() if k not in group and dist(p, q) <= radius)
        yield group


def recipes(text, rows):
    templates = tomllib.loads(read(next(MAP_RECIPES.glob("*@m2_hebeth.mapentities.toml"))))["group"]
    chest = next(g["entities"][0] for g in templates if g.get("pickup_item") == "gold_large")
    prefix, suffix = chest.split("target_melee_gold_large_melee")
    changes = defaultdict(list)
    for row in rows:
        if row["category"] == "Gold Chest":
            for i, group in enumerate(templates):
                source = group["entities"][0]
                if source.startswith(prefix) and source.endswith(suffix):
                    changes[i].append(row["entity"].replace("target_melee_gold_large_melee",
                                                           source[len(prefix):-len(suffix)]))
        elif row.get("model"):
            for i, group in enumerate(templates):
                if group.get("pickup_model") == row["model"]:
                    changes[i].append(row["entity"])
                    break
    groups = [dict(templates[i], entities=names) for i, names in changes.items()]
    if groups:
        edit_map(text, [g.copy() for g in groups])
    return groups


def names(rows, groups, chapter, areas):
    by_entity = {r["entity"]: r for r in rows}
    singles = set(by_entity)
    for group in groups:
        singles.difference_update(group["members"])
    labels = defaultdict(list)
    for row in [*groups, *(r for r in rows if r["entity"] in singles)]:
        cp = row["checkpoint"]
        source = row["members"][0] if "members" in row else row["entity"]
        area = areas.get(source) or re.sub(r"^cp_\d+[a-z]*_?", "", cp).replace("_", " ").title() or "Entrance"
        kind = {"Equipment": "Weapon Pod" if "mobile_armament_pod" in source else "Weapon",
                "Essence": "Demonic Essence"}.get(row["category"], row["category"])
        labels[f"{chapter} - {kind} - {area}"].append(row)
    for label, entries in labels.items():
        for index, row in enumerate(entries, 1):
            row["name"] = label if len(entries) == 1 else f"{label} {index}"
            for j, member in enumerate(row.get("members", []), 1):
                by_entity[member]["name"] = f"{row['name']} {j}"


def reconcile(chapter, rows, groups):
    locations = {r.get("spawn") or r.get("source") or r["entity"]: r
                 for r in chapter["locations"] if "entity" in r}
    found = {r["entity"]: r for r in rows if r["category"] != "Shrine"}
    by_id = {v["id"]: k for k, v in locations.items()}
    expected = {tuple(sorted(by_id[i] for i in g["members"])) for g in chapter.get("gold_groups", [])}
    proposed = {tuple(sorted(g["members"])) for g in groups}
    for group in chapter.get("gold_groups", []):
        members = {by_id[i] for i in group["members"]}
        for draft in groups:
            if set(draft["members"]) == members:
                draft.update(id=group["id"], name=group["name"])
                draft["members"] = [by_id[i] for i in group["members"]]
    for key in locations.keys() & found.keys():
        found[key].update(id=locations[key]["id"], name=locations[key]["name"])
    return {
        "missing": sorted(locations.keys() - found.keys()), "extra": sorted(found.keys() - locations.keys()),
        "shrines_changed": sorted(set(chapter.get("shrines", [])) ^
                                  {r["entity"] for r in rows if r["category"] == "Shrine"}),
        "missing_groups": sorted(expected - proposed), "extra_groups": sorted(proposed - expected),
        "differences": [{"entity": k, "field": field, "published": locations[k].get(field),
                         "draft": found[k].get(field)} for k in sorted(locations.keys() & found.keys())
                        for field in ("physical", "reward", "category")
                        if locations[k].get(field) != found[k].get(field)],
    }


def quests(extract, chapter):
    number = chapter["number"]
    info = next(p for p in (extract / "decls/mapinfo/game/sp").glob("*/*.decl")
                if f"chapterNumber = {number};" in read(p))
    data = read(info)
    if (f'maps/{value(data, "mapNameSpawn")}.map', value(data, "startingCheckpoint")) != (
            chapter["map"], chapter["checkpoint"]):
        raise ValueError(f"Inconsistent mapInfo for chapter {number}")
    base = extract / "decls/questdefs/maps/game/sp" / info.stem
    result = {"map_info": info.relative_to(extract).as_posix(), "resources": {}, "challenges": []}
    for p in sorted(base.glob("*/*.decl")):
        text = read(p)
        quest = value(text, "questId")
        threshold = re.search(r"\bthreshold = (\d+);", text)
        if p.parent.name == "resource_collection" and threshold:
            result["resources"][p.stem] = int(threshold[1])
        if quest and quest.endswith("_map_completion"):
            result["completion"] = quest
        if p.parent.name != "mission_challenges" or not quest or not threshold:
            continue
        row = dict(quest=quest, path=p.relative_to(extract).as_posix(), stat=value(text, "stat"),
                   threshold=int(threshold[1]), reward=value(text, "questRewardType"),
                   duration=value(text, "duration"), initial=value(text, "forceInitialQuestStatus"),
                   only_new="onlyTrackNewValues = true;" in text,
                   on_load="updateMapStatOnLoad = true;" in text)
        if amount := re.search(r"rewardValue = (\d+);", text):
            row["amount"] = int(amount[1])
        for field in ("title", "description"):
            key = value(text, field)
            if key:
                strings = read(extract / "decls/string" / (key + ".decl"))
                row[field] = re.search(r'"english"[^%]*<%(.*?)%>', strings, re.S)[1]
        result["challenges"].append(row)
    return result


def graph_evidence(graph):
    for match in re.finditer(r'(?ms)^(\t+)item\[\d+] = \{\n\1\tid = (\d+);\n'
                             r'(?:\1\t\w+ = [^\n]+;\n)*\1\tmodel "idLogicNodeModel(\w+)".*?^\1}', graph):
        body, kind = match[0], match[3]
        if kind == "Class_v3" and value(body, "classDecl") == "logicClass/gameplay/level_transition":
            kind = "level_transition"
        elif kind in ("UpdateQuest_v2", "UnlockQuest"):
            if not re.search(r"/(?:mission_challenges|milestones)/", body):
                continue
        elif kind not in ("PlayerInventoryCheck", "PlayerGiveItemsV2", "PlayerModifyCurrency"):
            continue
        inputs = re.findall(r'(?:value|invItem|decl|currencyStat) = "([^"]+)"', body)
        yield dict(node=int(match[2]), kind=kind, inputs=inputs,
                   amounts=[int(x) for x in re.findall(r"adjustAmount = (-?\d+);", body)])


def inventory(extract, chapters, campaign, radius, areas):
    first = chapters[0]
    path = extract / "mapentities" / (first["map"].replace("/", "@") + "entities")
    text = read(path)
    entities_by_name = entities(text)
    launch = destinations(extract, chapters)
    checkpoints, excluded = {}, []
    for name, (_, body) in entities_by_name.items():
        if "checkpointName =" not in body:
            continue
        cp = value(body, "checkpointName")
        spot = value(body, "playerSpawnSpot")
        if not cp.startswith("cp_") or "press_tour" in cp or spot not in entities_by_name:
            excluded.append(cp)
            continue
        owner = max((ch for ch in chapters if ch["checkpoint"] <= cp),
                    key=lambda ch: ch["checkpoint"], default=first)
        number = owner["number"]
        if cp not in launch[number]["checkpoints"]:
            raise ValueError(f"Unknown checkpoint {cp}")
        checkpoints[cp] = dict(chapter=number, entity=name, spawn=spot, position=point(entities_by_name[spot][1]))
    rows, gates, unresolved, graphs = [], [], [], {}
    pod = enums(extract, "logicLibrary/game/progression/mobile_armament_pod_lib")
    card = enums(extract, "logicLibrary/interacts/keycards_lib")
    door = enums(extract, "logicLibrary/interacts/door")
    perks = enums(extract, "logicEntity/game/ai_scripts/leader")
    weapons = {i["key"]: i["name"] for i in campaign["items"] if i["action"] == "weapon"}

    def add(name, category, target=rows, **extra):
        sector, body = entities_by_name[name]
        xyz = point(body)
        if xyz is None:
            raise ValueError(f"No position for {name}")
        cp = min(checkpoints, key=lambda c: dist(xyz, checkpoints[c]["position"]))
        target.append(dict(category=category, entity=name, position=xyz, sector=sector,
                           checkpoint=cp, chapter=checkpoints[cp]["chapter"], **extra))

    for name, (_, body) in entities_by_name.items():
        marker = (value(body, "automapPropertiesDecl") or "").split("/")[-1]
        if marker in MARKERS:
            category = MARKERS[marker]
            if category in ("Ruby", "Wraithstone", "Shrine"):
                proxy = re.sub(r"info_automap_(?:ruby_(?:small|large)|1)_", "volume_use_proxy_1_", name)
                if proxy not in entities_by_name:
                    unresolved.append(name)
                    continue
                suffix = "_" + name.rsplit("_", 1)[1]
                logic, = [k for k, (_, v) in entities_by_name.items() if k.endswith(suffix)
                          and "logicEntity/maps/prefabs/gameplay/progression/" in v]
                definition = entities_by_name[logic][1]
                add(proxy, category, marker=name, logic=logic, decl=value(definition, "decl"),
                    targets=activations(definition))
            else:
                extra = {}
                if category.startswith("Gold"):
                    extra["physical"] = {"Gold": {"gold_bar": 1, "gold_stack": 8, "gold_chest": 50}[marker]}
                    if marker == "gold_chest":
                        extra["physical"]["chests"] = 1
                if category == "Life Sigil":
                    extra["reward"] = category
                add(name, category, model=value(body, "model"), component=value(body, "useableComponentDecl"),
                    event="EntityOnPickUp", **extra)
        if 'inherit = "entityDef/info/logic";' in body[:400]:
            decl = value(body, "decl") or ""
            if decl.startswith(("logicEntity/maps/game/", "logicEntity/maps/prefabs/gameplay/progression/")):
                if decl not in graphs:
                    graphs[decl] = list(graph_evidence(read(extract / (decl + ".decl"))))
            if "/mobile_armament_pod/" in decl:
                weapon = pod[enum_values(body)[0]]
                add(name, "Equipment", reward=POD_ITEMS.get(weapon, weapon), targets=activations(body), decl=decl)
            elif "/keycards/" in decl and "info_logic_keycard" in name:
                add(name, "Story Key", color=card[enum_values(body)[0]], targets=activations(body), decl=decl)
            elif "/doors/" in decl and "logicLibrary/interacts/door" in body:
                keys = [door.get(i) for i in enum_values(body)]
                if keys and keys[0] and keys[0].startswith("needs key"):
                    add(name, "Door", gates, key=keys[1], decl=decl)
            elif re.search(r"/(bash_|shield_|armored_door|chain_|wolf_statue|artillery_cannon|gore_portal)", decl):
                add(name, "Traversal", gates, decl=decl)
            elif decl in graphs:
                give = {v.removeprefix("weapon/") for node in graphs[decl] if node["kind"] == "PlayerGiveItemsV2"
                        for v in node["inputs"]} & weapons.keys()
                if len(give) == 1:
                    add(name, "Equipment", reward=weapons[give.pop()], targets=activations(body), decl=decl)
                elif give:
                    unresolved.append(dict(entity=name, weapons=sorted(give)))
        if "logicEntity/game/ai_scripts/leader" in body and 'name = "Perk";' in body:
            perk = perks[enum_values(body.split('name = "Perk";')[1])[0]]
            for spawn, (_, data) in entities_by_name.items():
                if "entityDef/target/spawn" not in data or f'"{name}"' not in data:
                    continue
                managers = [k for k, (_, b) in entities_by_name.items()
                            if "entityDef/encounter/manager" in b and f'"{spawn}"' in b]
                if not managers:
                    unresolved.append(dict(template=name, spawn=spawn, perk=perk))
                for manager in managers:
                    add(spawn, "Essence", manager=manager, template=name, perk=perk,
                        reward=f"Progressive {perk.split('_')[0].title()} Upgrade")

    changes = {"group": recipes(text, rows), "graphs": {k: v for k, v in graphs.items() if v}}
    for row in rows:
        if row.get("event") == "EntityOnPickUp" and row["category"] != "Secret Key":
            if not any(row["entity"] in g["entities"] for g in changes["group"]):
                unresolved.append(dict(entity=row["entity"], model=row.get("model")))
    for chapter in chapters:
        number = chapter["number"]
        local = [r for r in rows if r["chapter"] == number]
        piles = {r["entity"]: r["position"] for r in local if r.get("physical") == {"Gold": 1}}
        groups = []
        for members in clusters(piles, radius):
            if len(members) > 1:
                cp = Counter(r["checkpoint"] for r in local if r["entity"] in members).most_common(1)[0][0]
                groups.append(dict(category="Gold", members=members, checkpoint=cp))
        names(local, groups, chapter["name"], areas)
        for row in local:
            if row["category"] == "Gold Chest":
                row["category"] = "Gold"
            if row["category"] == "Secret Key":
                row["reward"] = f"Secret Key {chapter['name']}"
        data = dict(chapter=number, map=chapter["map"], **quests(extract, chapter), sources=local,
                    gold_groups=groups, gates=[g for g in gates if g["chapter"] == number],
                    checkpoints={k: v for k, v in checkpoints.items() if v["chapter"] == number},
                    excluded_checkpoints=excluded, unresolved=unresolved)
        if number <= campaign["published_through"]:
            data["comparison"] = reconcile(chapter, local, groups)
        yield data, changes


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("extract", "catalog", "output"):
        parser.add_argument("--" + arg, type=Path, required=True)
    parser.add_argument("--chapters", type=int, nargs="+", required=True)
    parser.add_argument("--radius", type=float, default=8)
    parser.add_argument("--areas", type=Path, help="JSON mapping source entity or first pile to a reviewed area")
    args = parser.parse_args()
    areas = json.loads(read(args.areas)) if args.areas else {}
    campaign = next(c for c in json.loads(read(args.catalog))["campaigns"] if c["key"] == "campaign/main")
    if set(args.chapters) - {ch["number"] for ch in campaign["chapters"]}:
        parser.error("Unknown chapter")
    args.output.mkdir(parents=True, exist_ok=True)

    def save(name, obj):
        (args.output / f"{name}.json").write_text(json.dumps(obj, indent=2, ensure_ascii=False) + "\n", "utf-8")

    for path, group in groupby(campaign["chapters"], key=lambda c: c["map"]):
        chapters = list(group)
        if not any(ch["number"] in args.chapters for ch in chapters):
            continue
        for data, changes in inventory(args.extract, chapters, campaign, args.radius, areas):
            if data["chapter"] in args.chapters:
                save(f"chapter-{data['chapter']:02}", data)
        save(Path(path).stem + "-recipe", changes)


if __name__ == "__main__":
    main()
