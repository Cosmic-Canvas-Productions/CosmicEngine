"""Run in a new background Blender process with factory settings."""
from pathlib import Path
import bpy
import sys

home = Path(sys.argv[sys.argv.index("--") + 1])
home.mkdir(parents=True, exist_ok=False)
textures = home / "maps" / "surface"
textures.mkdir(parents=True)
bpy.ops.wm.read_factory_settings(use_empty=True)
image = bpy.data.images.new("Sample", width=16, height=16)
image.generated_color = (0.25, 0.62, 0.91, 1)
image.filepath_raw = str(textures / "tint.png")
image.file_format = "PNG"
image.save()
material = bpy.data.materials.new(name="Any finish")
material.use_nodes = True
nodes = material.node_tree.nodes
paint = nodes.new("ShaderNodeTexImage")
paint.image = image
material.node_tree.links.new(paint.outputs["Color"], nodes.get("Principled BSDF").inputs["Base Color"])
bpy.ops.mesh.primitive_cube_add(size=2)
part = bpy.context.active_object
part.name = "Cube, front"
part.data.name = "TestPart"
part.data.materials.append(material)
other = part.copy()
other.location = (4, 0, 0)
bpy.context.collection.objects.link(other)
bpy.ops.object.camera_add(location=(1, 0, 6))
bpy.ops.object.light_add(type="POINT", location=(2, -2, 1))
bpy.context.object.data.energy = 20

def write(file, embedded=False, animation=False):
    bpy.ops.export_scene.fbx(filepath=str(home/file), add_leaf_bones=False, bake_anim=animation, use_tspace=True,
                             path_mode="COPY" if embedded else "RELATIVE", embed_textures=embedded)

write("Arbitrary name.fbx")
write("Embedded.fbx", embedded=True)

# The conversion must keep each PBR property on its own pixel grid.
for name, width, height in [("Roughness", 3, 5), ("Metallic", 2, 7), ("Alpha", 5, 3)]:
    channel = bpy.data.images.new(name, width=width, height=height)
    channel.generated_color = (0.25, 0.5, 0.875, 1)
    channel.filepath_raw = str(textures / (name + ".png"))
    channel.file_format = "PNG"
    channel.save()
    source = nodes.new("ShaderNodeTexImage")
    source.image = channel
    if name == "Roughness":
        uv = nodes.new("ShaderNodeTexCoord")
        mapping = nodes.new("ShaderNodeMapping")
        mapping.inputs["Scale"].default_value = (2, 3, 1)
        material.node_tree.links.new(uv.outputs["UV"], mapping.inputs["Vector"])
        material.node_tree.links.new(mapping.outputs["Vector"], source.inputs["Vector"])
    material.node_tree.links.new(source.outputs["Color"], nodes.get("Principled BSDF").inputs[name])
write("Channels.fbx")
write("EmbeddedChannels.fbx", embedded=True)

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.mesh.primitive_cube_add(size=1)
mesh = bpy.context.active_object
bpy.ops.object.armature_add()
arm = bpy.context.active_object
mesh.parent = arm
mesh.vertex_groups.new(name="Bone").add(list(range(8)), 1.0, "REPLACE")
mesh.modifiers.new(name="Deform", type="ARMATURE").object = arm
bpy.context.scene.frame_start = 1
bpy.context.scene.frame_end = 12
joint = arm.pose.bones[0]
for frame, x in [(1, 0.0), (12, 1.0)]:
    joint.location.x = x
    joint.keyframe_insert(data_path="location", frame=frame)
write("Motion.fbx", animation=True)

# A transformed parent and mesh, six active influences and one point
# outside all deforming groups. Each action moves a different joint.
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.object.armature_add(enter_editmode=True)
arm = bpy.context.active_object
arm.name = "Driver"
main = arm.data.edit_bones[0]
for index in range(5):
    extra = arm.data.edit_bones.new("Joint" + str(index))
    extra.head = (0, 0, index * 0.1)
    extra.tail = (0.25, 0, index * 0.1)
    extra.parent = main
bpy.ops.object.mode_set(mode="OBJECT")
arm.location = (1.25, 0.125, -0.75)
arm.rotation_euler = (0.35, -0.2, 0.1)
arm.scale = (1.25, 0.75, 1)
bpy.ops.mesh.primitive_cube_add(size=1)
mesh = bpy.context.active_object
mesh.parent = arm
mesh.location = (0.25, 0, 0.125)
mesh.rotation_euler = (0, -0.25, 0.3)
for index in mesh.data.polygons[0].loop_indices:
    corner = mesh.data.uv_layers.active.data[index]
    corner.uv.x = 1 - corner.uv.x
mesh.modifiers.new(name="Skin", type="ARMATURE").object = arm
for index, bone in enumerate(arm.pose.bones):
    mesh.vertex_groups.new(name=bone.name).add(list(range(1, 8)), (index + 1) / 21, "REPLACE")
arm.animation_data_create()
for action, joint_name, start, end in [("Lean", "Joint0", 1, 13), ("Reach", "Joint4", 9, 33)]:
    arm.animation_data.action = None
    joint = arm.pose.bones[joint_name]
    for frame, x in [(start, 0.0), (end, 0.75)]:
        joint.location.x = x
        joint.keyframe_insert(data_path="location", frame=frame)
    arm.animation_data.action.name = action
    arm.animation_data.action.use_fake_user = True
bpy.context.scene.frame_end = 33
bpy.context.scene.frame_set(9)
write("Multiple.fbx", animation=True)
