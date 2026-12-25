"""Generate animation, static, overlapping and masked FBX shape keys in a fresh Blender instance."""
from pathlib import Path
import json
import sys

import bpy

root = Path(sys.argv[sys.argv.index("--") + 1])
root.mkdir(parents=True, exist_ok=False)
bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.render.fps = 24
scene.frame_start = 13
scene.frame_end = 37
bpy.ops.mesh.primitive_cube_add(size=2)
part = bpy.context.object
part.name = "Shaped panel"
part.data.name = "Split finish"
for name in ("Front", "Back"):
    part.data.materials.append(bpy.data.materials.new(name))
for face in part.data.polygons:
    face.material_index = face.index % 2

part.shape_key_add(name="Basis")
initial = [0.25, 0.125, -0.5, 0.75, 0.0, 1.25, 0.4]
channels = []
for i in range(len(initial)):
    shape = part.shape_key_add(name=f"Fold {i} Ω", from_mix=False)
    shape.slider_min, shape.slider_max = -3, 3
    shape.value = initial[i]
    shape.data[i].co[i % 3] += (i + 1) / 32
    shape.data[7].co[(i + 1) % 3] -= (i + 1) / 64
    channels.append(shape)
mask = part.vertex_groups.new(name="Fan")
mask.add([6], 0.625, "REPLACE")
mask.add([7], 0.125, "REPLACE")
channels[-1].vertex_group = mask.name

def write(name, animated):
    bpy.ops.export_scene.fbx(
        filepath=str(root / (name + ".fbx")),
        add_leaf_bones=False, bake_anim=animated, use_mesh_modifiers=False, use_tspace=True,
        bake_anim_use_nla_strips=False, bake_anim_use_all_actions=False,
        bake_anim_simplify_factor=0, bake_anim_step=1.0,
    )
    frames = range(scene.frame_start, scene.frame_end + 1) if animated else [scene.frame_start]
    rows = []
    for frame in frames:
        scene.frame_set(frame)
        graph = bpy.context.evaluated_depsgraph_get()
        evaluated = part.evaluated_get(graph)
        vertices = []
        for vertex in evaluated.data.vertices:
            p = evaluated.matrix_world @ vertex.co
            vertices.append([p.x, p.z, -p.y])
        rows.append({"time": (frame - scene.frame_start) / scene.render.fps,
                     "weights": {shape.name: shape.value for shape in channels}, "positions": vertices})
    (root / (name + ".json")).write_text(json.dumps(rows, indent=2), encoding="utf-8")
    scene.frame_set(scene.frame_start)

write("Rest", False)

for i, shape in enumerate(channels):
    for frame, value in [(13, initial[i]), (17 + i, 1.5 - i / 2), (37, i / 8 - 0.25)]:
        shape.value = value
        shape.keyframe_insert(data_path="value", frame=frame)

copy = part.copy()
copy.name = "Linked panel"
copy.location.x = 4
bpy.context.collection.objects.link(copy)
scene.frame_set(scene.frame_start)
write("Linked", True)
bpy.data.objects.remove(copy, do_unlink=True)

bpy.ops.object.armature_add()
arm = bpy.context.object
arm.name = "Weld"
part.parent = arm
part.vertex_groups.new(name="Bone").add(list(range(8)), 1.0, "REPLACE")
part.modifiers.new(name="Armature", type="ARMATURE").object = arm
for frame, x in [(13, 0), (23, -0.5), (37, 1.0)]:
    bone = arm.pose.bones[0]
    bone.rotation_mode = "YXZ"
    bone.location.x = x
    bone.rotation_euler = (x * .26, -.4 * x, .5 * x)
    bone.scale = (1 + x * .2, 1, 1 - x * .15)
    for attribute in ("location", "rotation_euler", "scale"):
        bone.keyframe_insert(data_path=attribute, frame=frame)
scene.frame_set(scene.frame_start)
write("Skin", True)
