"""Install the 3D pickup in Atlan's common banks or stage a development copy."""

import argparse
import ctypes
import json
import re
import shutil
import sys
from pathlib import Path
from struct import error as StructError, pack, pack_into, unpack_from
from tempfile import TemporaryDirectory

from build_logo import FILES, MATERIAL, PICKUP, encode

RESOURCES = "modarchives/common_mod.resources"
STREAMS = "modarchives/common_mod.streamdb"
MODEL = f"{MATERIAL}.lwo"
ASSET = ("rs_streamfile", f"generated/decls/modelasset/{MATERIAL}.decl")
MATERIAL_DECL = ("rs_streamfile", f"generated/decls/material2/{MATERIAL}.decl")
ALBEDO = ("image", f"{PICKUP}/archipelago_logo_atlas.tga$streamed$mtlkind=albedo")
BLOOM = ("image", f"{MATERIAL}_e.tga$bc1srgb$streamed$mtlkind=bloommask")
MAPS = ("game/sp/m1_intro/m1_intro", "game/sp/m2_hebeth/m2_hebeth")
STREAM_MAGIC = 0x61C7F32E29C2A550
MASK = (1 << 64) - 1
# Atlan assigns 1234 and 1235 to the two pickup images.
MODEL_ID = 1236


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_resources(path):
    data = path.read_bytes()
    count, deps, indices, refs, hashes, meta, size, extra = unpack_from("<8I", data, 32)
    names, end, rows, dep_table, lookup, start = unpack_from("<6Q", data, 64)
    require(unpack_from("<4sI", data) == (b"IDCL", 13) and rows == 112 and names == rows + 144 * count
            and not any((deps, indices, hashes, meta, extra)) and refs == count * 2
            and names + size == end == dep_table == lookup and lookup + refs * 8 + 4 <= start <= len(data)
            and data[lookup + refs * 8:lookup + refs * 8 + 4] == b"IDCL",
            f"Expected Atlan's IDCL v13 layout in {path}")
    total, = unpack_from("<Q", data, names)
    strings = names + 8 + total * 8
    require(strings <= end, "Invalid IDCL string table")
    table = []
    for offset in unpack_from(f"<{total}Q", data, names + 8):
        pos = strings + offset
        table.append(data[pos:data.index(0, pos, end)].decode())
    entries = {}
    for index in range(count):
        pos = rows + index * 144
        row = data[pos:pos + 144]
        require(unpack_from("<5Q", row) == (0, 1, MASK, 0, index * 2) and not any(row[132:]),
                f"Unsupported IDCL references in row {index}")
        key = tuple(table[i] for i in unpack_from("<QQ", data, lookup + 16 * index))
        offset, length, raw = unpack_from("<3Q", row, 56)
        require(key not in entries and start <= offset <= len(data) - length and length == raw and not row[112],
                f"Duplicate, compressed or invalid entry {key}")
        entries[key] = row, data[offset:offset + length]
    return data[:112], entries


def write_resources(path, header, entries):
    names, offsets, strings, refs = {}, bytearray(), bytearray(), bytearray()
    for key in entries:
        for name in key:
            if name not in names:
                names[name] = len(names)
                offsets += pack("<Q", len(strings))
                strings += name.encode() + b"\0"
            refs += pack("<Q", names[name])
    table = pack("<Q", len(names)) + offsets + strings + bytes(-len(strings) % 8)
    count = len(entries)
    names_at = 112 + count * 144
    lookup = names_at + len(table)
    start = lookup + len(refs) + 8
    head = bytearray(header)
    pack_into("<8I6Q", head, 32, count, 0, 0, count * 2, 0, 0, len(table), 0,
              names_at, lookup, 112, lookup, lookup, start)
    with path.open("wb") as out:
        out.write(head)
        offset = start
        for i, (row, data) in enumerate(entries.values()):
            row = bytearray(row)
            pack_into("<Q", row, 32, 2 * i)
            pack_into("<3Q", row, 56, offset, len(data), len(data))
            out.write(row)
            offset += len(data) + 8 - len(data) % 8
        out.write(table)
        out.write(refs)
        out.write(b"IDCL")
        for _, data in entries.values():
            out.write(bytes(8 - out.tell() % 8))
            out.write(data)


def stream_key(resource_id, level, part=0):
    def mix(n):
        n = n * 0xFF51AFD7ED558CCD & MASK
        n = (n ^ (n >> 33)) * 0xC4CEB9FE1A85EC53 & MASK
        return n ^ (n >> 33)

    def combine(a, b):
        return a ^ ((b + 0x9E3779B9 + (a << 6) + (a >> 2)) & MASK)

    return combine(resource_id, combine(mix(level), mix(part)))


def read_streams(path):
    data = path.read_bytes()
    magic, start, reserved, count, version = unpack_from("<3QII", data)
    require(magic == STREAM_MAGIC and version == 3 and not reserved and start == 40 + 16 * count
            and data[start - 8:start] == pack("<II", 0, 8), "Expected Atlan's v3 stream table")
    streams = {}
    for index in range(count):
        key, blocks, size = unpack_from("<QII", data, 32 + 16 * index)
        offset = blocks * 16
        require(key not in streams and start <= offset <= len(data) - size and size,
                f"Duplicate or invalid stream {key:#x}")
        streams[key] = data[offset:offset + size]
    require(list(streams) == sorted(streams), "Unsorted stream table")
    return streams


def write_streams(path, streams):
    start = 40 + 16 * len(streams)
    with path.open("wb") as out:
        out.write(pack("<3QII", STREAM_MAGIC, start, 0, len(streams), 3))
        offset = start
        for key, data in sorted(streams.items()):
            offset += -offset % 16
            out.write(pack("<QII", key, offset // 16, len(data)))
            offset += len(data)
        out.write(pack("<II", 0, 8))
        for _, data in sorted(streams.items()):
            out.write(bytes(-out.tell() % 16))
            out.write(data)


def map_resources(data, add=False):
    pos = 0

    def number(fmt=">I"):
        nonlocal pos
        value, = unpack_from(fmt, data, pos)
        pos += 4
        return value

    def string():
        nonlocal pos
        size = number("<I")
        pos += size
        return data[pos - size:pos].decode()

    for _ in range(number()):
        string()
    require(number() == 0, "Unsupported MapResources layer table")
    types = [string() for _ in range(number())]
    count_at = pos
    count = number()
    found = set()
    insert = None
    for _ in range(count):
        row = pos
        item = types[number()], string()
        if item == ("modelAsset", MATERIAL):
            require(insert is None, "Duplicate pickup modelAsset in MapResources")
            insert = row
        found.add(item)
        pos += 24
    require(pos == len(data) and insert is not None and {("material2", MATERIAL), ALBEDO, BLOOM} <= found,
            "Missing pickup dependencies in MapResources")
    if add:
        require(("model", MODEL) not in found, "Model already registered in MapResources")
        model = pack(">I", types.index("model")) + pack("<I", len(MODEL)) + MODEL.encode()
        model += bytes(23) + b"\x80"
        return data[:count_at] + pack(">I", count + 1) + data[count_at + 4:insert] + model + data[insert:]
    require(("model", MODEL) in found, "Missing pickup model in MapResources")


def index_hash(data):
    # FarmHash Fingerprint64 for IDCL indices, always longer than 64 bytes.
    k0, k1, k2 = 0xC3A5C85C97CB3127, 0xB492B66FBE98F273, 0x9AE16A3B2F90404F

    def rotate(n, bits):
        n &= MASK
        return (n >> bits) | ((n << (64 - bits)) & MASK)

    def mix(n):
        n &= MASK
        return n ^ (n >> 47)

    def pair(a, b):
        h = mix((a ^ b) * mul)
        return mix((b ^ h) * mul) * mul & MASK

    def block(a, b, c, d, u, v):
        u += a
        v = rotate(v + u + d, 21)
        return (u + b + c + d) & MASK, (v + rotate(u + b + c, 44) + u) & MASK

    x = 81 * k2 + unpack_from("<Q", data)[0]
    y = (81 * k1 + 113) & MASK
    z = mix(y * k2 + 113) * k2 & MASK
    v0 = v1 = w0 = w1 = 0
    mul, factor = k1, 1
    end = (len(data) - 1) // 64 * 64
    for pos in range(0, end + 1, 64):
        if pos == end:
            pos = len(data) - 64
            mul, factor = k1 + 2 * (z & 255), 9
            w0 += (len(data) - 1) % 64
            v0 += w0
            w0 += v0
        a, b, c, d, e, f, g, h = unpack_from("<8Q", data, pos)
        x = (rotate(x + y + v0 + b, 37) * mul ^ (w1 * factor)) & MASK
        y = (rotate(y + v1 + g, 42) * mul + v0 * factor + f) & MASK
        z = rotate(z + w0, 33) * mul & MASK
        v0, v1 = block(a, b, c, d, v1 * mul, x + w0)
        w0, w1 = block(e, f, g, h, z + w1, y + c)
        x, z = z, x
    return pair(pair(v0, w0) + mix(y) * k0 + z, pair(v1, w1) + x)


def bank_hash(path):
    with path.open("rb") as bank:
        header = bank.read(112)
        lookup, = unpack_from("<Q", header, 96)
        refs, = unpack_from("<I", header, 44)
        return index_hash(bank.read(lookup + 8 * refs + 4 - 112))


def check_registration(base):
    spec = json.loads((base / "packagemapspec.json").read_bytes())
    require(set(MAPS) <= {m["name"] for m in spec["maps"]}, "Missing pickup maps in PackageMapSpec")
    common = [spec["files"][ref["file"]]["name"] for ref in spec["mapFileRefs"]
              if spec["maps"][ref["map"]]["name"] == "common"]
    require(common.count(RESOURCES) == common.count(STREAMS) == 1, "Apply the Atlan mod first")


def mask_slot(base, index):
    _, meta = read_resources(base / "meta.resources")
    row, mask = meta["file", "generated/buildgame/container.mask"]
    key = bank_hash(base / RESOURCES)
    count, = unpack_from("<I", mask)
    pos = 4
    matches = []
    for _ in range(count):
        current, words = unpack_from("<QI", mask, pos)
        if current == key:
            require(index < words * 64 and mask[pos + 12 + index // 8] & (1 << (index % 8)),
                    "No enabled slot for the model in the Atlan mask")
            matches.append(unpack_from("<Q", row, 56)[0] + pos)
        pos += 12 + words * 8
    require(pos == len(mask) and len(matches) == 1, "Missing or ambiguous common_mod mask")
    return matches[0]


def resource_id(row):
    return unpack_from("<Q", row, 96)[0]


def use_atlas(entries, streams):
    atlas_row, atlas = entries[ALBEDO]
    bloom_row, bloom = entries[BLOOM]
    # Both images use the same BC1 atlas, with different material kinds.
    require(atlas[:8] == b"BIM\x1a" + bytes(4) and atlas[:8] == bloom[:8] and atlas[12:64] == bloom[12:64]
            and unpack_from("<3I", atlas, 8) == (1, 256, 256) and unpack_from("<I", bloom, 8) == (8,)
            and unpack_from("<I", atlas, 60) == (3,), "Expected the two 256px AP pickup images")
    entries[BLOOM] = bloom_row, bloom[:12] + atlas[12:]
    for mip in range(3):
        level = 2 - mip
        src = stream_key(resource_id(atlas_row), level)
        dst = stream_key(resource_id(bloom_row), level)
        require(src != dst and len(streams[src]) == unpack_from("<I", atlas, 92 + mip * 36)[0]
                and len(streams[dst]) == unpack_from("<I", bloom, 92 + mip * 36)[0], "Unexpected AP mip size")
        streams[dst] = streams[src]


def add_model(entries, streams, atdb):
    magic, fmt, version, count, size, raw = unpack_from("<4sIIIQQ", atdb)
    level, part, offset, length = unpack_from("<QQ40xII", atdb, 32)
    require((magic, fmt, version, count, level, part) == (b"ATDB", 1, 81, 1, 4, 0)
            and raw == size == offset - 96 and offset + length == len(atdb), "Expected a single v81 LOD")
    key = stream_key(MODEL_ID, level, part)
    require(("model", MODEL) not in entries and key not in streams
            and all(resource_id(row) != MODEL_ID for row, _ in entries.values()),
            "Model name, resource ID or stream key already in use")
    row = pack("<QQq56xqqQI20xI12x", 0, 1, -1, -1, -1, MODEL_ID, version, 2)
    entries["model", MODEL] = row, atdb[96:offset]
    streams[key] = atdb[offset:]


def verify(base, gamedir, atdb, expected, expected_streams):
    _, entries = read_resources(base / RESOURCES)
    mask_slot(base, len(entries) - 1)
    streams = read_streams(base / STREAMS)
    require(entries.keys() == expected.keys() and streams == expected_streams, "Bank index mismatch")
    for key, (row, data) in entries.items():
        old, original = expected[key]
        require(data == original and row[:32] == old[:32] and row[40:56] == old[40:56] and row[80:] == old[80:],
                f"Resource mismatch for {key}")
    for name in MAPS:
        map_resources(entries["file", f"generated/buildgame/{name}.mapresources"][1])
        require(f"{MATERIAL}.idasset".encode() in entries["mapentities", f"maps/{name}"][1],
                f"No pickup in {name}")
    asset = entries[ASSET][1]
    paths = re.findall(rb'\bmodel\s*=\s*"([^"]+)"', asset)
    require(paths == [MODEL.encode()] and b'type = "NONE"' in asset, "Unexpected modelAsset")
    row, model = entries["model", paths[0].decode()]
    name_size, = unpack_from("<I", model, 44)
    require(unpack_from("<I", row, 104) == (81,) and model[48:48 + name_size] == MATERIAL.encode(),
            "Wrong model version or material")
    mode, raw, size, offset = unpack_from("<4I", model, len(model) - 80)
    key = stream_key(resource_id(row), 4)
    packed = streams[key]
    vertices, indices = unpack_from("<II", model, 68 + name_size)
    require(mode == 4 and not offset and size == len(packed) and model + packed == atdb[96:]
            and raw == vertices * 24 + indices * 2, "Invalid geometry stream")
    dll = ctypes.CDLL(str(gamedir / "oo2core_9_win64.dll"))
    buf = ctypes.create_string_buffer(raw)
    length = dll.OodleLZ_Decompress(packed, size, buf, raw, 1, 0, 0, None, 0, None, None, None, 0, 3)
    require(length == raw and max(unpack_from(f"<{indices}H", buf, vertices * 24)) < vertices,
            "Invalid Oodle payload or vertex index")
    print(f"Verified {MODEL} in both maps, {vertices} vertices, {indices // 3} triangles, stream {key:#018x}")


def logo_material(material):
    material = re.sub(rb"\s*multiblendalbedoscale\s*=\s*\{[^{}]*\}", b"", material)
    return material.replace(b"surfaceemissivescale = 2;", b"surfaceemissivescale = 0.5;")


def build_model(obj, gamedir):
    atlas = FILES / f"image/{ALBEDO[1]}~FMT_BC1_SRGB~TMK_ALBEDO"
    require(atlas.read_bytes() == (obj.parent / "archipelago_logo_atlas.png").read_bytes(),
            "The OBJ atlas differs from the AP pickup atlas")
    material = FILES / MATERIAL_DECL[1].removeprefix("generated/")
    return encode(obj, gamedir, logo_material(material.read_bytes()))[0]


def stage(atdb, gamedir, output, files=FILES):
    base = gamedir / "base"
    check_registration(base)
    header, entries = read_resources(base / RESOURCES)
    streams = read_streams(base / STREAMS)
    installed = ("model", MODEL) in entries
    for key in (ASSET, MATERIAL_DECL):
        source = (files / key[1].removeprefix("generated/")).read_bytes().replace(b"\r", b"")
        if installed:
            source = (source.replace(b"models/system/box_50cm.lwo", MODEL.encode())
                      if key == ASSET else logo_material(source))
        require(entries[key][1].replace(b"\r", b"") == source, f"Unexpected pickup decl {key[1]}")
    if installed:
        require(resource_id(entries["model", MODEL][0]) == MODEL_ID, "Unexpected pickup model ID")
        verify(base, gamedir, atdb, entries, streams)
        return False
    slot = mask_slot(base, len(entries))
    row, asset = entries[ASSET]
    entries[ASSET] = row, asset.replace(b"models/system/box_50cm.lwo", MODEL.encode())
    row, material = entries[MATERIAL_DECL]
    entries[MATERIAL_DECL] = row, logo_material(material)
    use_atlas(entries, streams)
    for name in MAPS:
        key = "file", f"generated/buildgame/{name}.mapresources"
        row, data = entries[key]
        entries[key] = row, map_resources(data, add=True)
    add_model(entries, streams, atdb)
    output.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=output.parent) as temp:
        staged = Path(temp) / "base"
        (staged / "modarchives").mkdir(parents=True)
        write_resources(staged / RESOURCES, header, entries)
        write_streams(staged / STREAMS, streams)
        meta = bytearray((base / "meta.resources").read_bytes())
        pack_into("<Q", meta, slot, bank_hash(staged / RESOURCES))
        (staged / "meta.resources").write_bytes(meta)
        verify(staged, gamedir, atdb, entries, streams)
        staged.rename(output)
    print(f"Staged meta.resources and both common_mod banks in {output}")
    return True


def install(gamedir, marker):
    base = gamedir / "base"
    bundle = Path(__file__).resolve().parent
    for name in (RESOURCES, STREAMS, "meta.resources"):
        path = base / name
        require(path.is_file() and path.stat().st_size and
                (marker is None or path.stat().st_mtime_ns >= marker.stat().st_mtime_ns),
                f"Atlan did not generate {path}. Check modloader_log.txt and run Apply Mods.cmd again.")
    with TemporaryDirectory(dir=base) as temp:
        staged = Path(temp) / "new"
        if not stage((bundle / "logo.atdb").read_bytes(), gamedir, staged, bundle):
            return
        replaced = []
        try:
            for name in (STREAMS, RESOURCES, "meta.resources"):
                dest = base / name
                backup = Path(temp) / dest.name
                shutil.copyfile(dest, backup)
                (staged / name).replace(dest)
                replaced.append((backup, dest))
        except OSError:
            for backup, dest in reversed(replaced):
                backup.replace(dest)
            raise
    print("Archipelago pickup installed.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    frozen = getattr(sys, "frozen", False)
    if frozen:
        parser.add_argument("--since", type=Path)
    else:
        parser.add_argument("obj", type=Path, help="ArchipelagoLogo_prepared.obj next to its atlas PNG")
        parser.add_argument("--gamedir", type=Path, required=True)
        parser.add_argument("--output", type=Path, required=True, help="New staging directory outside the game")
    args = parser.parse_args()
    try:
        if frozen:
            install(Path(sys.executable).parent, args.since)
        else:
            game, output = args.gamedir.resolve(), args.output.resolve()
            require(not output.is_relative_to(game) and not output.exists(), "Choose a new folder outside the game")
            stage(build_model(args.obj, game), game, output)
    except (OSError, ValueError, StructError, KeyError, IndexError, TypeError) as error:
        parser.exit(1, f"Cannot install the 3D pickup: {error}\n")
