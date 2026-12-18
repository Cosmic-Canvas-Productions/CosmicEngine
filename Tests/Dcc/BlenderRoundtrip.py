"""Headless DCC fidelity fixture. Run with Blender --factory-startup --background.
Supply -- <external Lantern.glb> <new directory>. Never writes the input.
"""
from pathlib import Path
import hashlib
import json
import sys
import bpy

source_file, destination = map(Path, sys.argv[sys.argv.index("--") + 1:])
if hashlib.sha256(source_file.read_bytes()).hexdigest() != "a79458c4b02d695187a952f23a63b8bf278e7bc3d316a3c2a314f2d6974181f1":
    raise ValueError("Use the unchanged Khronos sample Lantern.")
destination.mkdir(parents=True, exist_ok=False)
bpy.ops.wm.read_factory_settings(use_empty=True)
if "FINISHED" not in bpy.ops.import_scene.gltf(filepath=str(source_file.resolve())):
    raise RuntimeError("Blender import failed")
objects = sorted([obj for obj in bpy.context.scene.objects if obj.type == "MESH"], key=lambda obj: obj.name)
if len(objects) != 3:
    raise RuntimeError("Expected three Lantern meshes")

def export_snapshot(name):
    folder = destination / name
    folder.mkdir()
    target = folder.resolve() / "Beacon.gltf"
    if "FINISHED" not in bpy.ops.export_scene.gltf(filepath=str(target), export_format="GLTF_SEPARATE",
            export_texcoords=True, export_materials="EXPORT", export_normals=True, export_animations=False):
        raise RuntimeError("Blender export failed")
    metadata = json.loads(target.read_text(encoding="utf-8"))
    metrics = []
    for obj in objects:
        obj.data.calc_loop_triangles()
        points = [obj.matrix_world @ vertex.co for vertex in obj.data.vertices]
        metrics.append(dict(name=obj.name, triangles=len(obj.data.loop_triangles), uv=len(obj.data.uv_layers),
            slots=[slot.material.name for slot in obj.material_slots],
            minimum=[min(p[i] for p in points) for i in range(3)], maximum=[max(p[i] for p in points) for i in range(3)]))
    return dict(generator=metadata["asset"]["generator"], version=bpy.app.version_string, objects=metrics,
        files={str(f.relative_to(folder)): hashlib.sha256(f.read_bytes()).hexdigest() for f in folder.rglob("*") if f.is_file()})

before = export_snapshot("First")
# A real geometry edit in Blender. Keep topology, UVs and names identical.
body = next(obj for obj in objects if obj.name.endswith("_Body"))
for vertex in body.data.vertices:
    vertex.co.x *= 1.125
body.data.update()
bpy.context.view_layer.update()
after = export_snapshot("Second")
(destination / "Fidelity.json").write_text(json.dumps(dict(before=before, after=after), indent=2), encoding="utf-8")
