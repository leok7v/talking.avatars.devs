# Transplant our 29-bone sauropod rig + its five clips (Attack/Idle/Jump/
# Run/Walk) from DinoKing.glb onto the new high-res dinosaur mesh, the way
# build_character.py fitted the rig to the Hunyuan dino: per-axis bbox
# remap of every bone, then auto-weight bind. Same anti-tear recipe as the
# others: import the new mesh with merge_vertices=True. The new mesh's
# baked albedo becomes DinoSkin.png; the GLB ships a white material for
# the matte Metal renderer.
#   blender -b --python rig_dino.py
import bpy
import mathutils

# The rig source is the retired DinoKing.glb (29-bone armature + 5 clips),
# kept in tmp/ for transplant only - restore with:
#   git show b5df951^:Resources/DinoKing.glb > glb/dino_rig.glb
NEW = "/Users/leo/code/dino/glb/dinosaur/dinosaur.glb"
RIG = "/Users/leo/code/dino/glb/dino_rig.glb"
GLB_OUT = "/Users/leo/code/dino/Resources/Dino.glb"
SKIN_OUT = "/Users/leo/code/dino/Resources/DinoSkin.png"
TARGET_FACES = 12000


def world_bounds(obj):
    lo = mathutils.Vector((1e9, 1e9, 1e9))
    hi = mathutils.Vector((-1e9, -1e9, -1e9))
    for v in obj.data.vertices:
        w = obj.matrix_world @ v.co
        for i in range(3):
            lo[i] = min(lo[i], w[i])
            hi[i] = max(hi[i], w[i])
    return lo, hi


def iter_fcurves(act):
    if hasattr(act, "fcurves"):
        for fc in act.fcurves:
            yield fc
    for layer in getattr(act, "layers", []):
        for strip in layer.strips:
            for slot in act.slots:
                cb = strip.channelbag(slot)
                if cb is not None:
                    for fc in cb.fcurves:
                        yield fc


bpy.ops.wm.read_factory_settings(use_empty=True)

# The new dinosaur mesh (welded so skinning will not tear).
bpy.ops.import_scene.gltf(filepath=NEW, merge_vertices=True)
new_objs = list(bpy.context.scene.objects)
mesh = max((o for o in new_objs if o.type == "MESH"),
           key=lambda o: len(o.data.vertices))

img = None
for m in mesh.data.materials:
    if m and m.use_nodes:
        for n in m.node_tree.nodes:
            if n.type == "TEX_IMAGE" and n.image:
                img = n.image
                break
if img is not None:
    if max(img.size) > 1024:
        img.scale(1024, 1024)
    img.filepath_raw = SKIN_OUT
    img.file_format = "PNG"
    img.save()
    print("skin ->", SKIN_OUT)

bpy.context.view_layer.objects.active = mesh
bpy.ops.object.select_all(action="DESELECT")
mesh.select_set(True)
bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
if len(mesh.data.polygons) > TARGET_FACES:
    dec = mesh.modifiers.new("dec", "DECIMATE")
    dec.ratio = TARGET_FACES / len(mesh.data.polygons)
    bpy.ops.object.modifier_apply(modifier="dec")
bpy.ops.object.shade_smooth()
print("new mesh", len(mesh.data.vertices), "verts")

# The rig source: DinoKing's armature + its mesh (used only for bounds).
before = set(bpy.data.objects)
bpy.ops.import_scene.gltf(filepath=RIG)
added = [o for o in bpy.data.objects if o not in before]
arm = next(o for o in added if o.type == "ARMATURE")
src_mesh = max((o for o in added if o.type == "MESH"),
               key=lambda o: len(o.data.vertices))

# Per-axis bbox remap (build_character.refit_and_bind), source = DinoKing
# mesh bounds, target = the new dinosaur mesh.
alo, ahi = world_bounds(src_mesh)
aspan = ahi - alo
acen = (alo + ahi) * 0.5
hlo0, hhi0 = world_bounds(mesh)
mesh.scale = (aspan.z / (hhi0 - hlo0).z,) * 3
bpy.context.view_layer.update()
hlo, hhi = world_bounds(mesh)
mesh.location = mesh.location + (acen - (hlo + hhi) * 0.5)
bpy.context.view_layer.update()
hlo, hhi = world_bounds(mesh)
hspan = hhi - hlo
ratio = mathutils.Vector(hspan[i] / aspan[i] for i in range(3))
mw = arm.matrix_world
inv = mw.inverted()


def remap(p):
    frac = mathutils.Vector((p[i] - alo[i]) / aspan[i] for i in range(3))
    return mathutils.Vector(hlo[i] + frac[i] * hspan[i] for i in range(3))


bpy.context.view_layer.objects.active = arm
bpy.ops.object.mode_set(mode="EDIT")
for eb in arm.data.edit_bones:
    eb.head = inv @ remap(mw @ eb.head)
    eb.tail = inv @ remap(mw @ eb.tail)
bpy.ops.object.mode_set(mode="OBJECT")
for act in bpy.data.actions:
    for fc in iter_fcurves(act):
        if fc.data_path.endswith(".location"):
            r = ratio[fc.array_index]
            for kp in fc.keyframe_points:
                kp.co.y *= r
                kp.handle_left.y *= r
                kp.handle_right.y *= r
bpy.data.objects.remove(src_mesh, do_unlink=True)
bpy.ops.object.select_all(action="DESELECT")
mesh.select_set(True)
arm.select_set(True)
bpy.context.view_layer.objects.active = arm
bpy.ops.object.parent_set(type="ARMATURE_AUTO")
print("bound", len(mesh.vertex_groups), "groups; clips",
      [a.name for a in bpy.data.actions])

import math
from mathutils import Euler, Vector
import numpy as np

# Add a Jaw bone at the snout and weight the lower jaw, so the dino can
# open its mouth for a real Talk (the transplanted rig has none).
Vw = np.array([list(mesh.matrix_world @ v.co) for v in mesh.data.vertices])
glo, ghi = Vw.min(0), Vw.max(0)
gext = ghi - glo
headz = (arm.matrix_world @ arm.data.bones["Head"].head_local).z
snout = (Vw[:, 2] > headz - 0.18 * gext[2]) & \
        (Vw[:, 1] < glo[1] + 0.40 * gext[1])
mouth_z = float(np.median(Vw[snout, 2]))
jhead = Vector((0.0, float(np.percentile(Vw[snout, 1], 55)), mouth_z))
jtail = Vector((0.0, glo[1] + 0.02 * gext[1], mouth_z - 0.05 * gext[2]))
inv = arm.matrix_world.inverted()
bpy.context.view_layer.objects.active = arm
bpy.ops.object.mode_set(mode="EDIT")
jb = arm.data.edit_bones.new("Jaw")
jb.head = inv @ jhead
jb.tail = inv @ jtail
jb.parent = arm.data.edit_bones["Head"]
bpy.ops.object.mode_set(mode="OBJECT")
jvg = mesh.vertex_groups.new(name="Jaw")
for vi in range(len(Vw)):
    if snout[vi] and Vw[vi, 2] < mouth_z + 0.02 * gext[2]:
        depth = (mouth_z - Vw[vi, 2]) / (0.10 * gext[2])
        w = 0.85 * max(0.0, min(1.0, depth + 0.3))
        if w > 0:
            v = mesh.data.vertices[vi]
            others = [(g.group, g.weight) for g in v.groups]
            osum = sum(x for _, x in others)
            scale = (1.0 - w) / osum if osum > 1e-6 else 0.0
            for gi, ow in others:
                mesh.vertex_groups[gi].add([vi], ow * scale, "REPLACE")
            jvg.add([vi], w, "REPLACE")
print("added Jaw + weighted lower jaw")


def keyb(pb, frame, rot=None, loc=None):
    if rot is not None:
        pb.rotation_mode = "XYZ"
        pb.rotation_euler = Euler(
            tuple(math.radians(a) for a in rot), "XYZ")
        pb.keyframe_insert("rotation_euler", frame=frame)
    if loc is not None:
        pb.location = Vector(loc)
        pb.keyframe_insert("location", frame=frame)


def make(name, painter, bones):
    if arm.animation_data is None:
        arm.animation_data_create()
    act = bpy.data.actions.new(name)
    arm.animation_data.action = act
    for pb in arm.pose.bones:
        pb.rotation_mode = "XYZ"
        pb.rotation_euler = (0, 0, 0)
        pb.location = (0, 0, 0)
    pbs = arm.pose.bones
    for bn in bones:
        keyb(pbs[bn], 1, rot=(0, 0, 0))
        keyb(pbs[bn], 48, rot=(0, 0, 0))
    painter(pbs)
    tr = arm.animation_data.nla_tracks.new()
    tr.name = name
    tr.strips.new(name, 1, act)
    arm.animation_data.action = None
    print("clip", name)


# Wag: the head/neck bob + tail swish (what used to be mislabelled Talk).
def wag(pbs):
    for f, a in ((1, 0), (4, -6), (12, 4), (22, -8), (33, 3), (44, -6),
                 (48, 0)):
        keyb(pbs["Head"], f, rot=(a, 0, 0))
    for f, a in ((1, 0), (4, 4), (22, 5), (44, 4), (48, 0)):
        keyb(pbs["Neck"], f, rot=(a, 0, 0))
    for bn in ("Tail1", "Tail2", "Tail3"):
        for f, a in ((1, 0), (12, 16), (24, 0), (36, -16), (48, 0)):
            keyb(pbs[bn], f, rot=(0, 0, a))


# Talk: a wide jaw open (the mouth clearly opens) plus a gentle neck bob
# so the motion reads at the full-body distance the app shows - jaw-only
# is invisible on a small far head. The mouth now opens, so the bob reads
# as talking, not as a bobbing nose.
def talk(pbs):
    syl = ((4, 32), (8, 5), (12, 22), (16, 4), (22, 38), (27, 6),
           (33, 20), (38, 4), (44, 30), (48, 0))
    keyb(pbs["Jaw"], 1, rot=(0, 0, 0))
    for f, a in syl:
        keyb(pbs["Jaw"], f, rot=(a, 0, 0))
    for f, a in ((1, 0), (6, 5), (16, -3), (26, 6), (36, -3), (46, 4),
                 (48, 0)):
        keyb(pbs["Neck"], f, rot=(a, 0, 0))


make("Wag", wag, ("Head", "Neck", "Tail1", "Tail2", "Tail3"))
make("Talk", talk, ("Jaw", "Neck"))

# The transplanted Jump/Run tuck every leg up above the shoulders on this
# mesh. Scale the leg rotations right down so the legs stay low (the
# Walk-like read the user asked for), and ease the Jump's body rear.
import re

LEGS = {
    "FrontUpLeg.L", "FrontUpLeg.R", "FrontLowLeg.L", "FrontLowLeg.R",
    "FrontLeg.L", "FrontLeg.R", "FrontFoot.L", "FrontFoot.R",
    "BackUpLeg.L", "BackUpLeg.R", "BackLowLeg.L", "BackLowLeg.R",
    "BackLeg.L", "BackLeg.R", "BackFoot.L", "BackFoot.R"}
SPINE = {"root", "Body", "Hips", "Torso", "Shoulders", "Back", "Neck",
         "Head", "Tail1", "Tail2", "Tail3", "Tail4", "Tail5"}


def scale_clip(name, factor, bones):
    act = bpy.data.actions.get(name)
    if act is None:
        return
    for fc in iter_fcurves(act):
        if not (fc.data_path.endswith(".rotation_euler")
                or fc.data_path.endswith(".location")):
            continue
        mb = re.search(r'pose\.bones\["([^"]+)"\]', fc.data_path)
        if not mb or mb.group(1) not in bones:
            continue
        for kp in fc.keyframe_points:
            kp.co.y *= factor
            kp.handle_left.y *= factor
            kp.handle_right.y *= factor


scale_clip("Jump", 0.22, LEGS)
scale_clip("Jump", 0.5, SPINE)
scale_clip("Run", 0.25, LEGS)
print("tamed Jump + Run legs")

mesh.data.materials.clear()
white = bpy.data.materials.new("skin")
white.use_nodes = True
mesh.data.materials.append(white)
for p in mesh.data.polygons:
    p.material_index = 0

bpy.ops.object.select_all(action="DESELECT")
mesh.select_set(True)
arm.select_set(True)
bpy.context.view_layer.objects.active = arm
bpy.ops.export_scene.gltf(
    filepath=GLB_OUT, export_format="GLB", use_selection=True,
    export_animations=True, export_skins=True)
print("exported", GLB_OUT)
