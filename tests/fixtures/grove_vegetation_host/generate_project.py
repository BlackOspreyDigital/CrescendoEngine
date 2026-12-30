#!/usr/bin/env python3
"""Generate a small native Grove instanced-rendering project using the stdlib."""

import json
import math
from pathlib import Path
import sys
from runpy import run_path


def main():
    root = Path(sys.argv[1])
    fixture_mode = sys.argv[2] if len(sys.argv) > 2 else ""
    helpers = run_path(Path(__file__).resolve().parent.parent / "grove_foliage_host" / "generate_project.py")
    geometry = helpers["make_geometry"]()
    buffer_type = helpers["GltfBuffer"]
    write_json = helpers["write_json"]
    assets = root / "assets"
    assets.mkdir(parents=True, exist_ok=True)
    helpers["make_frond"](assets / "frond.png")
    wood, leaves, ground, _witness = geometry

    tree_buffer = buffer_type()
    tree_primitives = [tree_buffer.primitive(wood, 0), tree_buffer.primitive(leaves, 1)]
    bark = {
        "name": "Bark",
        "pbrMetallicRoughness": {
            "baseColorFactor": [0.224, 0.104, 0.041, 1],
            "metallicFactor": 0,
            "roughnessFactor": 0.92,
        },
    }
    frond = {
        "name": "Frond",
        "alphaMode": "MASK",
        "alphaCutoff": 0.55,
        "doubleSided": True,
        "pbrMetallicRoughness": {
            "baseColorFactor": [1, 1, 1, 1],
            "baseColorTexture": {"index": 0},
            "metallicFactor": 0,
            "roughnessFactor": 0.92,
        },
    }
    write_json(assets / "tree.gltf", {
        "asset": {"version": "2.0", "generator": "Crescendo Grove vegetation fixture"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"name": "tree", "mesh": 0}],
        "meshes": [{"name": "Grove tree", "primitives": tree_primitives}],
        "materials": [bark, frond],
        "images": [{"uri": "frond.png"}],
        "textures": [{"source": 0}],
        "buffers": [{"uri": "tree.bin", "byteLength": len(tree_buffer.data)}],
        "bufferViews": tree_buffer.views,
        "accessors": tree_buffer.accessors,
    })
    (assets / "tree.bin").write_bytes(tree_buffer.data)

    stage_buffer = buffer_type()
    stage_material = {
        "name": "Ground",
        "pbrMetallicRoughness": {
            "baseColorFactor": [0.52, 0.53, 0.49, 1],
            "metallicFactor": 0,
            "roughnessFactor": 0.92,
        },
    }
    write_json(assets / "stage.gltf", {
        "asset": {"version": "2.0"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"name": "ground", "mesh": 0}],
        "meshes": [{"name": "Ground", "primitives": [stage_buffer.primitive(ground, 0)]}],
        "materials": [stage_material],
        "buffers": [{"uri": "stage.bin", "byteLength": len(stage_buffer.data)}],
        "bufferViews": stage_buffer.views,
        "accessors": stage_buffer.accessors,
    })
    (assets / "stage.bin").write_bytes(stage_buffer.data)

    write_json(assets / "oak.tree", {
        "schema_version": 1,
        "id": "grove_oak",
        "seed": 12791343,
        "variants": 3,
        "root": "tree",
        "collision": {"radius": 0.25, "height": 3.0},
        "parts": [{
            "id": "tree",
            "lods": ["assets/tree.gltf", "assets/tree.gltf", "assets/tree.gltf"],
        }],
    })

    entities = [
        {"TargetName": "Sky", "ClassName": "env_sky",
         "Material": {"Albedo": [0.38, 0.49, 0.60]}, "Volume": {"AttColor": [0.31, 0.30, 0.28]}},
        {"TargetName": "Sun", "ClassName": "light_directional",
         "Material": {"Albedo": [1.0, 0.97, 0.90], "Emission": 3.0},
         "Transform": {"Position": [0, 0, 0], "Rotation": [50, 65, 0], "Scale": [1, 1, 1]}},
        {"TargetName": "Ground", "ClassName": "prop_static", "ModelPath": "assets/stage.gltf",
         "Mesh": 0, "Primitive": 0,
         "Transform": {"Position": [0, 0, 0], "Rotation": [90, 0, 0], "Scale": [1, 1, 1]}},
        {"TargetName": "Spawn", "ClassName": "spawn_point",
         "Transform": {"Position": [0, -22, 1], "Rotation": [0, 0, 0], "Scale": [1, 1, 1]}},
    ]
    def occluder(name, position, rotation, scale):
        return {
            "TargetName": name,
            "ClassName": "prop_static",
            "ModelPath": "assets/stage.gltf",
            "Mesh": 0,
            "Primitive": 0,
            "Transform": {"Position": position, "Rotation": rotation, "Scale": scale},
        }

    if fixture_mode == "hiz_occluders":
        # Two opaque panels leave a narrow 1 m gap at x=0 so the centre tree
        # remains visible while side trees are fully occluded.
        entities.extend([
            occluder("HiZ_WallLeft", [-6.25, -10.0, 4.0], [0, 0, 180],
                     [11.5 / 26.0, 8.0 / 24.0, 1.0]),
            occluder("HiZ_WallRight", [6.25, -10.0, 4.0], [0, 0, 180],
                     [11.5 / 26.0, 8.0 / 24.0, 1.0]),
            occluder("HiZ_ThinPost", [7.75, -8.0, 3.0], [0, 0, 180],
                     [0.18 / 26.0, 6.0 / 24.0, 1.0]),
            occluder("HiZ_Diagonal", [-7.0, -6.0, 3.0], [0, 28, 180],
                     [2.2 / 26.0, 5.0 / 24.0, 1.0]),
        ])
    placements = []
    if fixture_mode != "benchmark":
        for index in range(9):
            x = (index % 3 - 1) * 8.0
            y = (index // 3 - 1) * 8.0
            placements.append({
                "Id": "tree_%d" % index,
                "Species": "assets/oak.tree",
                "Variant": index % 3,
                "Position": [x, y, 0],
                "YawDegrees": (index * 37) % 360,
                "Scale": 1.0,
                "Tint": [1, 1, 1, 1],
                "WindPhase": (index * 0.7) % 6.283185307,
            })
    vegetation = {
        "SchemaVersion": 1,
        "CellSize": 64.0,
        "LodDistances": [35.0, 90.0],
        "MaxDistance": 500.0,
        "ShadowDistance": 120.0,
        "HysteresisMeters": 1.5,
        "MaxVisibleInstances": 8192,
        "MaxShadowInstances": 8192,
        "CastShadows": True,
        "Collision": True,
        "CrossfadeMeters": 0.0,
        "Wind": {
            "Enabled": True,
            "Direction": [1.0, 0.35],
            "Strength": 0.08,
            "GustStrength": 0.05,
            "Frequency": 0.45,
            "FlutterFrequency": 2.5,
            "FlutterAmplitude": 0.06,
        },
        "Species": ["assets/oak.tree"],
        "Placements": placements,
        "Scatter": [{
            "Id": "verge_mix",
            "Species": "assets/oak.tree",
            "Seed": 42,
            "DensityPerHectare": 20.0,
            "CellSize": 64.0,
            "MinSpacing": 4.0,
            "MaxSlopeDegrees": 35.0,
            "MinHeight": -100.0,
            "MaxHeight": 200.0,
            "RoadShoulder": 2.0,
            "RoadSafetySetback": 1.0,
            "TreeRadius": 0.5,
            "ScaleMin": 0.8,
            "ScaleMax": 1.2,
            "IncludeRoadBarriers": True,
            "Enabled": True,
            "Exclusions": [
                {"Shape": "Circle", "Center": [0.0, 0.0], "Radius": 2.0, "Margin": 0.5},
                {"Shape": "Polygon", "Points": [[-1, -1], [1, -1], [1, 1], [-1, 1]],
                 "Margin": 0.25},
            ],
        }],
    }
    if fixture_mode == "benchmark":
        (root / "species.tree").write_text((assets / "oak.tree").read_text())
        open_entities = [e for e in entities if e["TargetName"] not in ("HiZ_WallLeft", "HiZ_WallRight",
            "HiZ_ThinPost", "HiZ_Diagonal")]
        full_wall = occluder("BenchmarkFullWall", [0.0, -20.0, 400.0], [0, 0, 180],
                             [4000.0 / 26.0, 1.0, 800.0 / 24.0])
        partial_wall = occluder("BenchmarkPartialWall", [-150.0, -20.0, 400.0], [0, 0, 180],
                                [300.0 / 26.0, 1.0, 800.0 / 24.0])
        write_json(root / "open_scene.json", {
            "SceneName": "Grove Benchmark Open Landscape",
            "Entities": open_entities,
            "Vegetation": vegetation,
        })
        write_json(root / "occluded_scene.json", {
            "SceneName": "Grove Benchmark Occluded Forest",
            "Entities": list(open_entities) + [full_wall],
            "Vegetation": vegetation,
        })
        write_json(root / "partial_scene.json", {
            "SceneName": "Grove Benchmark Partial Occlusion",
            "Entities": list(open_entities) + [partial_wall],
            "Vegetation": vegetation,
        })
        (root / "project.crescendo").write_text('[Project]\nname = "Grove Benchmark"\nstartup_scene = "open_scene.json"\n')
    else:
        write_json(root / "scene.json", {
            "SceneName": "Grove Vegetation Render Test",
            "Entities": entities,
            "Vegetation": vegetation,
        })
        (root / "project.crescendo").write_text('[Project]\nname = "Grove Vegetation Render Test"\nstartup_scene = "scene.json"\n')


if __name__ == "__main__":
    main()
