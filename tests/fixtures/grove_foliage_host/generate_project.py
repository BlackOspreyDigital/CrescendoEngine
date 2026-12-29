#!/usr/bin/env python3
"""Generate the standalone Grove fixture project with only the Python standard library."""

import argparse
import json
import math
from pathlib import Path
import struct
import zlib


SIZE = 512
TREES = (
    ("Witness tree", (0.0, 0.0, 0.0), 0, 1.0),
    ("West tree", (-3.65, 1.75, 0.0), -26, 0.92),
    ("East tree", (3.60, 1.30, 0.0), 31, 1.08),
)


def add(a, b):
    return tuple(x + y for x, y in zip(a, b))


def mul(v, scale):
    return tuple(x * scale for x in v)


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def unit(v):
    return mul(v, 1.0 / math.hypot(*v))


def to_gltf(v):
    # Construct in Crescendo's Z-up basis; export to right-handed, Y-up glTF.
    x, y, z = v
    return (x, z, -y)


class Geometry:
    def __init__(self):
        self.positions = []
        self.normals = []
        self.uvs = []
        self.colors = []
        self.wind = []
        self.indices = []

    def vertex(self, p, n, uv=(0, 0), shade=1, wind=None):
        index = len(self.positions)
        self.positions.append(to_gltf(p))
        self.normals.append(to_gltf(n))
        self.uvs.append(uv)
        self.colors.append((shade,) * 3)
        self.wind.append(max(0.0, min(1.0, p[2] / 4.0)) if wind is None else max(0.0, min(1.0, wind)))
        return index

    def quad(self, points, normal):
        i = len(self.positions)
        for p, uv in zip(points, ((0, 1), (1, 1), (1, 0), (0, 0))):
            self.vertex(p, normal, uv)
        self.indices.extend((i, i + 1, i + 2, i, i + 2, i + 3))

    def branch(self, start, tip, base_radius, tip_radius, sides):
        axis = unit(add(tip, mul(start, -1)))
        ref = (0, 0, 1) if abs(axis[2]) < 0.95 else (0, 1, 0)
        u = unit(cross(ref, axis))
        v = cross(axis, u)
        taper = (base_radius - tip_radius) / math.dist(start, tip)
        caps = ((start, base_radius, mul(axis, -1)), (tip, tip_radius, axis))
        centers = tuple(self.vertex(p, n) for p, _, n in caps)
        rings = ([], [])
        rims = ([], [])
        for i in range(sides):
            angle = math.tau * i / sides
            radial = add(mul(u, math.cos(angle)), mul(v, math.sin(angle)))
            normal = unit(add(radial, mul(axis, taper)))
            shade = 0.73 + 0.22 * (0.5 + 0.5 * math.sin(i * 2.4 + start[2]))
            for ring, rim, (p, radius, cap_normal) in zip(rings, rims, caps):
                pos = add(p, mul(radial, radius))
                ring.append(self.vertex(pos, normal, shade=shade))
                rim.append(self.vertex(pos, cap_normal, shade=0.82))
        a, b = rings
        bottom, top = rims
        for i in range(sides):
            j = (i + 1) % sides
            self.indices.extend((a[i], a[j], b[j], a[i], b[j], b[i]))
            self.indices.extend((centers[0], bottom[j], bottom[i], centers[1], top[i], top[j]))

    def card(self, center, width, height, yaw, lean=0):
        angle = math.radians(yaw)
        across = (math.cos(angle), math.sin(angle), 0)
        tilt = math.radians(lean)
        up = (-across[1] * math.sin(tilt), across[0] * math.sin(tilt), math.cos(tilt))
        half_w, half_h = mul(across, width / 2), mul(up, height / 2)
        self.quad([add(center, add(mul(half_w, u), mul(half_h, v)))
                   for u, v in ((-1, -1), (1, -1), (1, 1), (-1, 1))], cross(across, up))

    def box(self, low, high):
        mid = mul(add(low, high), 0.5)
        half = add(high, mul(mid, -1))
        for axis in range(3):
            u, v = (axis + 1) % 3, (axis + 2) % 3
            for direction in (-1, 1):
                normal = tuple(direction if i == axis else 0 for i in range(3))
                center = add(mid, mul(normal, half[axis]))
                corners = []
                for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                    point = list(center)
                    point[u] += a * half[u] * direction
                    point[v] += b * half[v]
                    corners.append(point)
                self.quad(corners, normal)


def make_geometry():
    wood, leaves, ground, witness = (Geometry() for _ in range(4))
    for start, tip, base, end, sides in (
        ((0, 0, -0.035), (0.04, 0.02, 1.15), 0.24, 0.17, 10),
        ((0.04, 0.02, 1.11), (-0.06, 0.05, 2.53), 0.173, 0.10, 10),
        ((-0.06, 0.05, 2.50), (0.13, 0.16, 4.04), 0.103, 0.026, 10),
        ((0.01, 0.04, 1.52), (-0.80, 0.06, 2.56), 0.113, 0.060, 8),
        ((-0.78, 0.06, 2.54), (-1.47, 0.27, 2.95), 0.061, 0.020, 8),
        ((-0.78, 0.06, 2.53), (-1.03, -0.25, 3.42), 0.052, 0.017, 8),
        ((-0.03, 0.05, 2.03), (0.82, -0.22, 2.75), 0.090, 0.043, 8),
        ((0.80, -0.22, 2.73), (1.35, -0.42, 3.38), 0.045, 0.014, 8),
        ((-0.01, 0.08, 2.83), (0.96, 0.52, 3.61), 0.074, 0.019, 8),
    ):
        wood.branch(start, tip, base, end, sides)

    # Three fixed cards (the first faces the front camera and overlaps the orange witness).
    leaves.card((0.63, -0.48, 2.78), 2.13, 1.86, 0)
    leaves.card((-1.20, 0.38, 2.66), 1.55, 1.50, -33, 13)
    leaves.card((0.90, 0.74, 2.97), 1.49, 1.55, 58, -14)
    for center, width, height, yaw in (
        ((-1.09, -0.06, 3.37), 1.88, 1.60, -16),
        ((0.88, 0.43, 3.71), 1.90, 1.46, 23),
        ((0.07, 0.11, 4.19), 1.67, 1.37, 9),
    ):
        leaves.card(center, width, height, yaw, 11)
        leaves.card(center, width, height, yaw + 90, -11)

    ground.quad(((-13, -12, 0), (13, -12, 0), (13, 12, 0), (-13, 12, 0)), (0, 0, 1))
    # Leave part of the fixed card outside this opaque panel so it stays visible from behind.
    witness.box((0.72, 0.12, 1.92), (1.74, 0.24, 3.63))
    witness.box((1.53, 0.16, 0), (1.65, 0.26, 1.92))
    return wood, leaves, ground, witness


def png_chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def make_frond(path):
    pixels = bytearray(bytes((66, 126, 39, 0)) * SIZE * SIZE)

    def put(x, y, distance, color):
        alpha = max(0, min(255, round(255 * (distance + 0.5))))
        offset = 4 * (y * SIZE + x)
        if alpha and alpha >= pixels[offset + 3]:
            pixels[offset:offset + 4] = bytes((*color, alpha))

    def area(base, tip, width):
        padding = math.ceil(width) + 1
        return (range(max(0, math.floor(min(base[0], tip[0])) - padding),
                      min(SIZE, math.ceil(max(base[0], tip[0])) + padding)),
                range(max(0, math.floor(min(base[1], tip[1])) - padding),
                      min(SIZE, math.ceil(max(base[1], tip[1])) + padding)))

    def stem(base, tip, root_radius, tip_radius):
        dx, dy = add(tip, mul(base, -1))
        length2 = dx * dx + dy * dy
        xs, ys = area(base, tip, max(root_radius, tip_radius))
        for y in ys:
            for x in xs:
                t = max(0, min(1, ((x + 0.5 - base[0]) * dx + (y + 0.5 - base[1]) * dy) / length2))
                distance = math.hypot(x + 0.5 - base[0] - t * dx, y + 0.5 - base[1] - t * dy)
                put(x, y, root_radius + t * (tip_radius - root_radius) - distance, (129, 154, 58))

    def leaflet(base, tip, width, index, large_holes=()):
        dx, dy = add(tip, mul(base, -1))
        length = math.hypot(dx, dy)
        dx, dy = dx / length, dy / length
        xs, ys = area(base, tip, width)
        fine_holes = () if width < 10 else ((0.36, -0.35, 2.1), (0.49, 0.49, 3.6), (0.68, -0.30, 2.8))
        holes = large_holes + fine_holes
        tint = (index * 13) % 29
        for y in ys:
            for x in xs:
                px, py = x + 0.5 - base[0], y + 0.5 - base[1]
                along, across = px * dx + py * dy, -px * dy + py * dx
                t = along / length
                if not 0 < t < 1:
                    continue
                edge = width * math.sin(math.pi * t) ** 0.8 - abs(across)
                edge -= min(2.0, width * 0.12) * abs((along / 5.8) % 1.0 - 0.5) * 2.0
                if edge <= -0.5:
                    continue
                for a, b, radius in holes:
                    edge = min(edge, math.hypot(along - a * length, across - b * width) - radius)
                vein = max(0.0, 1.0 - abs(across) / 1.8)
                striation = 0.5 + 0.5 * math.sin(along * 0.31 + abs(across) * 0.57)
                color = (64 + tint + round(33 * vein + 8 * striation),
                         133 + tint + round(19 * vein + 10 * striation),
                         42 + round(9 * vein + 6 * striation))
                put(x, y, edge, color)

    # Branchlet silhouette: broad gaps between lobes, plus nibbled edges and pinholes.
    stem((198, 479), (238, 321), 4.6, 3.4)
    stem((238, 321), (269, 171), 3.5, 2.4)
    stem((269, 171), (303, 40), 2.4, 0.9)
    stem((229, 356), (92, 284), 3.0, 0.8)
    stem((247, 280), (408, 226), 2.8, 0.8)
    stem((262, 203), (140, 131), 2.5, 0.8)
    for i, (base, tip, width) in enumerate((
        ((212, 427), (108, 397), 21), ((215, 412), (341, 430), 21),
        ((229, 354), (150, 317), 20), ((131, 304), (43, 242), 22),
        ((153, 316), (103, 346), 13), ((240, 316), (365, 331), 29),
        ((249, 274), (168, 224), 26), ((297, 264), (395, 275), 19),
        ((328, 252), (466, 203), 25), ((329, 253), (389, 167), 18),
        ((262, 205), (208, 164), 16), ((195, 163), (96, 111), 23),
        ((181, 155), (143, 206), 14), ((272, 161), (354, 105), 29),
        ((282, 119), (211, 65), 19), ((292, 82), (316, 20), 17),
        ((139, 310), (66, 306), 10), ((219, 365), (167, 390), 8),
        ((387, 232), (430, 251), 7), ((279, 139), (335, 63), 11),
        ((169, 145), (123, 73), 11), ((234, 340), (294, 365), 12),
    )):
        large_holes = ((0.58, 0.01, 12.5), (0.80, -0.33, 6.0)) if i in (5, 8, 13) else ()
        leaflet(base, tip, width, i, large_holes)

    stride = 4 * SIZE
    rows = b"".join(b"\x00" + pixels[i:i + stride] for i in range(0, len(pixels), stride))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", struct.pack(">IIBBBBB", SIZE, SIZE, 8, 6, 0, 0, 0))
                     + png_chunk(b"sRGB", b"\x00") + png_chunk(b"IDAT", zlib.compress(rows, 9))
                     + png_chunk(b"IEND", b""))


class GltfBuffer:
    def __init__(self):
        self.data = bytearray()
        self.views = []
        self.accessors = []

    def accessor(self, values, kind, components, target, bounds=False, float_component=False):
        self.data.extend(b"\0" * (-len(self.data) % 4))
        offset = len(self.data)
        code, component_type = ("f", 5126) if float_component or kind != "SCALAR" else ("H", 5123)
        pack = struct.Struct("<" + code * components).pack
        for value in values:
            self.data.extend(pack(*value))
        view = len(self.views)
        self.views.append(dict(buffer=0, byteOffset=offset, byteLength=len(self.data) - offset, target=target))
        accessor = dict(bufferView=view, componentType=component_type, count=len(values), type=kind)
        if bounds:
            axes = tuple(zip(*values))
            # The accessor bounds must match the float32 position stream.
            vector = struct.Struct("<" + code * components)
            accessor.update(min=vector.unpack(vector.pack(*(min(axis) for axis in axes))),
                            max=vector.unpack(vector.pack(*(max(axis) for axis in axes))))
        self.accessors.append(accessor)
        return len(self.accessors) - 1

    def primitive(self, mesh, material):
        return dict(attributes=dict(
            POSITION=self.accessor(mesh.positions, "VEC3", 3, 34962, bounds=True),
            NORMAL=self.accessor(mesh.normals, "VEC3", 3, 34962),
            TEXCOORD_0=self.accessor(mesh.uvs, "VEC2", 2, 34962),
            COLOR_0=self.accessor(mesh.colors, "VEC3", 3, 34962),
            _GROVE_WIND=self.accessor([(v,) for v in mesh.wind], "SCALAR", 1, 34962,
                                      float_component=True)),
            indices=self.accessor([(i,) for i in mesh.indices], "SCALAR", 1, 34963), material=material)


def write_json(path, value):
    path.write_bytes((json.dumps(value, indent=2) + "\n").encode("utf-8"))


def write_project(root):
    assets = root / "assets"
    assets.mkdir(parents=True, exist_ok=True)
    geometry = make_geometry()
    buffer = GltfBuffer()
    wood, leaves, ground, witness = (buffer.primitive(mesh, i) for i, mesh in enumerate(geometry))

    def pbr(color):
        return dict(baseColorFactor=[*color, 1], metallicFactor=0, roughnessFactor=0.92)

    materials = [
        dict(name="Bark", pbrMetallicRoughness=pbr((0.224, 0.104, 0.041))),
        dict(name="Frond", alphaMode="MASK", alphaCutoff=0.55, doubleSided=True,
             pbrMetallicRoughness=dict(pbr((1, 1, 1)), baseColorTexture=dict(index=0))),
        dict(name="Shadow receiver", pbrMetallicRoughness=pbr((0.52, 0.53, 0.49))),
        dict(name="Opaque amber witness", pbrMetallicRoughness=pbr((0.97, 0.23, 0.034)),
             emissiveFactor=[0.15, 0.028, 0.003]),
    ]
    nodes = []
    entities = [dict(TargetName="Sky", ClassName="env_sky")]

    def drawable(name, mesh, primitive, position, yaw, scale):
        return dict(TargetName=name, ClassName="prop_static", ModelPath="assets/grove.gltf",
                    Mesh=mesh, Primitive=primitive,
                    Transform=dict(Position=position, Rotation=[90, 0, yaw], Scale=[scale] * 3))

    for name, position, yaw, scale in TREES:
        angle = math.radians(yaw * 0.5)
        nodes.append(dict(name=name, mesh=0, translation=to_gltf(position),
                          rotation=[0, math.sin(angle), 0, math.cos(angle)], scale=[scale] * 3))
        entities.extend(drawable(f"{name} / {part}", 0, index, position, yaw, scale)
                        for index, part in enumerate(("wood", "cards")))
    nodes.append(dict(name="Validation stage", mesh=1))
    entities.extend(drawable(part, 1, index, (0, 0, 0), 0, 1)
                    for index, part in enumerate(("Ground shadow receiver", "Opaque witness")))

    document = dict(asset=dict(version="2.0", generator="Crescendo Grove fixture"), scene=0,
                    scenes=[dict(nodes=list(range(len(nodes))))], nodes=nodes,
                    meshes=[dict(name="Shared tree", primitives=[wood, leaves]),
                            dict(name="Validation stage", primitives=[ground, witness])],
                    materials=materials, images=[dict(uri="frond.png")],
                    samplers=[dict(magFilter=9729, minFilter=9987, wrapS=33071, wrapT=33071)],
                    textures=[dict(source=0, sampler=0)],
                    buffers=[dict(uri="grove.bin", byteLength=len(buffer.data))],
                    bufferViews=buffer.views, accessors=buffer.accessors)
    (assets / "grove.bin").write_bytes(buffer.data)
    write_json(assets / "grove.gltf", document)
    make_frond(assets / "frond.png")
    (root / "project.crescendo").write_bytes(b'[Project]\nname = "Grove Foliage Validation"\nstartup_scene = "scene.json"\n')
    write_json(root / "scene.json", dict(SceneName="Grove Foliage Validation", Entities=entities))
    print(f"Grove project: {root} ({len(TREES)} trees, {len(geometry[1].indices) // 6} cards per tree)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="directory for the loose fixture project")
    write_project(parser.parse_args().output)


if __name__ == "__main__":
    main()
