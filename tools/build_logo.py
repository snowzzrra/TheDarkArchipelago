"""Build the static pickup from ArchipelagoLogo_prepared.obj and its atlas."""

import argparse
import ctypes
import hashlib
import re
from math import hypot
from pathlib import Path
from struct import pack, unpack

ROOT = Path(__file__).resolve().parents[1]
FILES = ROOT / "content" / "files"
OUTPUT = ROOT / "build" / "logo"
PICKUP = "art/pickups/archipelago"
MATERIAL = f"{PICKUP}/logo"
ALBEDO = f"image/{PICKUP}/archipelago_logo_atlas.tga$streamed$mtlkind=albedo~FMT_BC1_SRGB~TMK_ALBEDO"
BLOOM = f"image/{PICKUP}/logo_e.tga$bc1srgb$streamed$mtlkind=bloommask~FMT_BC1_SRGB~TMK_BLOOMMASK"
HEIGHT = 1.60
LIFT = 0.50 + HEIGHT / 2
KRAKEN = 8


def subtract(a, b):
    return tuple(x - y for x, y in zip(a, b))


def unit(v):
    length = hypot(*v)
    if not length:
        raise ValueError("Degenerate vector in pickup mesh")
    return tuple(x / length for x in v)


def read_obj(path):
    positions, uvs, normals, faces = [], [], [], []
    for line in path.read_text("utf-8").splitlines():
        fields = line.partition("#")[0].split()
        if not fields:
            continue
        kind, *values = fields
        if kind == "v":
            positions.append(tuple(map(float, values)))
        elif kind == "vt":
            u, v = map(float, values)
            uvs.append((u, 1 - v))
        elif kind == "vn":
            normals.append(unit(tuple(map(float, values))))
        elif kind == "f":
            if len(values) != 3:
                raise ValueError("Use the triangulated OBJ with atlas UVs")
            face = []
            for corner in values:
                p, t, n = map(int, corner.split("/"))
                if not (1 <= p <= len(positions) and 1 <= t <= len(uvs) and 1 <= n <= len(normals)):
                    raise ValueError(f"Invalid OBJ corner {corner}")
                face.append((p - 1, t - 1, n - 1))
            faces.append(face)
    if not faces or not all(0 <= x <= 1 for uv in uvs for x in uv):
        raise ValueError("Expected a mesh with UVs inside one atlas")

    bounds = [(min(axis), max(axis)) for axis in zip(*positions)]
    scale = HEIGHT / (bounds[2][1] - bounds[2][0])
    center = [(lo + hi) / 2 for lo, hi in bounds]
    # keep the pickup trigger at its authored position while the mesh floats above it
    positions = [((x - center[0]) * scale, (y - center[1]) * scale, (z - center[2]) * scale + LIFT)
                 for x, y, z in positions]
    return positions, uvs, normals, faces


def density(samples):
    # the native pickups approximate the 20th percentile by surface area
    remaining = sum(area for _, area in samples) / 5
    for value, area in sorted(samples):
        remaining -= area
        if remaining <= 0:
            return value


def triangle_basis(face, positions, uvs):
    a, b, c = (positions[p] for p, _, _ in face)
    ta, tb, tc = (uvs[t] for _, t, _ in face)
    e, f = subtract(b, a), subtract(c, a)
    u, v = subtract(tb, ta), subtract(tc, ta)
    det = u[0] * v[1] - u[1] * v[0]
    area = hypot(e[1] * f[2] - e[2] * f[1], e[2] * f[0] - e[0] * f[2], e[0] * f[1] - e[1] * f[0])
    if not det or not area:
        raise ValueError("Degenerate triangle or UVs")
    du = [(x * v[1] - y * u[1]) / det for x, y in zip(e, f)]
    dv = [(y * u[0] - x * v[0]) / det for x, y in zip(e, f)]
    return du, dv, area, det < 0


def geometry(positions, uvs, normals, faces):
    vertices, tangents, indices = {}, [], bytearray()
    density_u, density_v = [], []
    for face in faces:
        du, dv, area, negative = triangle_basis(face, positions, uvs)
        density_u.append((1 / hypot(*du), area))
        density_v.append((1 / hypot(*dv), area))
        tangent = unit(du)
        triangle = []
        for corner in face:
            key = (*corner, negative)
            if key not in vertices:
                if len(vertices) >= 65536:
                    raise ValueError("The pickup must fit in one surface with 16-bit indices")
                vertices[key] = len(vertices)
                tangents.append((0, 0, 0))
            index = vertices[key]
            tangents[index] = tuple(x + y for x, y in zip(tangents[index], tangent))
            triangle.append(index)
        # idTech uses clockwise front faces
        i, j, k = triangle
        indices += pack("<3H", i, k, j)

    low = tuple(map(min, zip(*positions)))
    high = tuple(map(max, zip(*positions)))
    span = max(1.0, *subtract(high, low))
    uv_low = tuple(map(min, zip(*uvs)))
    xyz, frames, texcoords = bytearray(), bytearray(), bytearray()
    for (p, t, n, negative), index in vertices.items():
        xyz += pack("<4H", *(round(x * 65535 / span) for x in subtract(positions[p], low)), 0)
        normal, tangent = normals[n], tangents[index]
        projection = sum(x * y for x, y in zip(normal, tangent))
        tangent = unit(tuple(x - projection * y for x, y in zip(tangent, normal)))
        frames += bytes(round((x + 1) * 127.5) for x in normal) + b"\0"
        frames += bytes(128 + round(x * 127) for x in tangent) + bytes([128 if negative else 0])
        texcoords += pack("<2H", *(round(x * 65535) for x in subtract(uvs[t], uv_low)))

    stream = xyz + frames + texcoords + b"\xff" * (4 * len(vertices)) + indices
    transform = (*low, *high, *low, span, *uv_low, 1, 0, density(density_u), density(density_v))
    return bytes(stream), len(vertices), len(faces) * 3, transform


def compress(raw, gamedir):
    dll = ctypes.CDLL(str((gamedir / "oo2core_9_win64.dll").resolve()))
    capacity = dll.OodleLZ_GetCompressedBufferSizeNeeded(KRAKEN, len(raw))
    buf = ctypes.create_string_buffer(capacity)
    size = dll.OodleLZ_Compress(KRAKEN, raw, len(raw), buf, 4, None, None, None, None, 0)
    if not 0 < size <= capacity:
        raise ValueError("Oodle compression failed")
    return buf.raw[:size]


def model_header(material, vertex_count, index_count, transform, raw_size, packed_size):
    name = MATERIAL.encode("ascii")
    digest = hashlib.md5(material.replace(b"\r", b"")).digest()
    a, b, c, d = unpack("<4I", digest)
    header = pack("<12xII20xII", 5, 1, 1, len(name))
    header += name + pack("<IiI", a ^ b ^ c ^ d, -1, 0)
    header += pack("<ii6I", 0, -5, vertex_count, index_count, 0, 4, 0, 0x0102003C)
    header += pack("<16f4s", *transform, b"BMLr")
    # only the first of the five LOD slots has geometry
    header += pack("<I", 1) * 4
    header += pack("<25xB2x5B", 1, 1, 0, 0, 0, 0)
    header += pack("<4I", 4, raw_size, packed_size, 0)
    header += pack("<4I", 3, 0, 0, packed_size) * 4
    return header


def encode(obj, gamedir, material):
    raw, vertices, indices, transform = geometry(*read_obj(obj))
    stream = compress(raw, gamedir)
    model = model_header(material, vertices, indices, transform, len(raw), len(stream))
    header = pack("<4sIIIQQ", b"ATDB", 1, 81, 1, len(model), len(model))
    # the highest detail stream uses key (4, 0), even with a single LOD
    entry = pack("<QQ40xII", 4, 0, len(header) + 64 + len(model), len(stream))
    return header + entry + model + stream, vertices, indices


def build(obj, gamedir, output=OUTPUT):
    atlas = (obj.parent / "archipelago_logo_atlas.png").read_bytes()
    if atlas != (FILES / ALBEDO).read_bytes():
        raise ValueError("The OBJ atlas differs from the AP pickup atlas")
    material = (FILES / f"decls/material2/{MATERIAL}.decl").read_bytes()
    material = re.sub(rb"\s*multiblendalbedoscale\s*=\s*\{[^{}]*\}", b"", material)
    material = material.replace(b"surfaceemissivescale = 2;", b"surfaceemissivescale = 0.5;")
    atdb, vertices, indices = encode(obj, gamedir, material)
    for image in (ALBEDO, BLOOM):
        (output / image).parent.mkdir(parents=True, exist_ok=True)
        (output / image).write_bytes(atlas)
    target = output / f"model/{MATERIAL}.lwo"
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(atdb)
    print(f"Built {target} ({vertices} vertices, {indices // 3} triangles)")
    return target


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("obj", type=Path, help="ArchipelagoLogo_prepared.obj next to its atlas PNG")
    parser.add_argument("--gamedir", type=Path, required=True, help="Game directory containing oo2core_9_win64.dll")
    args = parser.parse_args()
    build(args.obj, args.gamedir)
