# Shared sitting-critter rig for the cuddly avatars (kitten, hamster,
# puppy, teddybear) - they share one big-head, arms-forward, sitting body,
# so one ~12-bone armature + Idle/Talk/Blink/Wiggle serves all four.
# Same recipe as the frog: import with merge_vertices=True (weld the
# glTF UV-seam duplicate verts so skinning does not tear into holes),
# keep the baked albedo as the skin, plain white material for the matte
# Metal renderer, bone positions as upright-bbox fractions (Z up, ground
# at lo.z, face toward -Y).
#   blender -b --python rig_critter.py -- <name>
import bpy
import sys
import math
from mathutils import Vector, Euler

NAME = sys.argv[-1]
GLB_IN = f"/Users/leo/code/dino/glb/{NAME}/{NAME}.glb"
CAP = NAME.capitalize()
GLB_OUT = f"/Users/leo/code/dino/Resources/{CAP}.glb"
SKIN_OUT = f"/Users/leo/code/dino/Resources/{CAP}Skin.png"
TARGET_FACES = 11000
FPS = 24

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.context.scene.render.fps = FPS
bpy.ops.import_scene.gltf(filepath=GLB_IN, merge_vertices=True)
mesh = max((o for o in bpy.data.objects if o.type == "MESH"),
           key=lambda o: len(o.data.vertices))
for o in [o for o in bpy.data.objects if o is not mesh]:
    bpy.data.objects.remove(o, do_unlink=True)
bpy.context.view_layer.objects.active = mesh
bpy.ops.object.select_all(action="DESELECT")
mesh.select_set(True)
bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)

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

if len(mesh.data.polygons) > TARGET_FACES:
    dec = mesh.modifiers.new("dec", "DECIMATE")
    dec.ratio = TARGET_FACES / len(mesh.data.polygons)
    # Symmetric decimation keeps the mesh mirror-symmetric across X, so
    # auto-weights (and the mouth open) come out symmetric instead of
    # lopsided on a detailed muzzle.
    dec.use_symmetry = True
    dec.symmetry_axis = "X"
    bpy.ops.object.modifier_apply(modifier="dec")
print("mesh", len(mesh.data.vertices), "verts")
bpy.ops.object.shade_smooth()

ws = [mesh.matrix_world @ v.co for v in mesh.data.vertices]
lo = Vector((min(p[i] for p in ws) for i in range(3)))
hi = Vector((max(p[i] for p in ws) for i in range(3)))
W, D, H = hi.x - lo.x, hi.y - lo.y, hi.z - lo.z
gz, fy = lo.z, lo.y


def at(x, y, z):
    return Vector((x * W, fy + y * D, gz + z * H))


# Big head (top ~half), small sitting body, arms forward, feet at the
# base, ears on the crown - a generic cuddly sitting critter.
BONES = {
    "root":     (at(0, 0.5, 0.0),      at(0, 0.5, 0.08),     None),
    "Body":     (at(0, 0.5, 0.14),     at(0, 0.45, 0.42),    "root"),
    "Head":     (at(0, 0.45, 0.46),    at(0, 0.35, 0.80),    "Body"),
    "Jaw":      (at(0, 0.30, 0.50),    at(0, 0.12, 0.46),    "Head"),
    "Eye.L":    (at(0.18, 0.28, 0.66), at(0.18, 0.28, 0.74), "Head"),
    "Eye.R":    (at(-0.18, 0.28, 0.66), at(-0.18, 0.28, 0.74), "Head"),
    "Ear.L":    (at(0.22, 0.5, 0.84),  at(0.30, 0.5, 0.98),  "Head"),
    "Ear.R":    (at(-0.22, 0.5, 0.84), at(-0.30, 0.5, 0.98), "Head"),
    "Arm.L":    (at(0.30, 0.40, 0.34), at(0.34, 0.28, 0.16), "Body"),
    "Arm.R":    (at(-0.30, 0.40, 0.34), at(-0.34, 0.28, 0.16), "Body"),
    "Foot.L":   (at(0.24, 0.40, 0.10), at(0.30, 0.26, 0.03), "Body"),
    "Foot.R":   (at(-0.24, 0.40, 0.10), at(-0.30, 0.26, 0.03), "Body"),
}

arm_data = bpy.data.armatures.new("Armature")
arm = bpy.data.objects.new("Armature", arm_data)
bpy.context.scene.collection.objects.link(arm)
bpy.context.view_layer.objects.active = arm
bpy.ops.object.mode_set(mode="EDIT")
ebones = {}
for name, (head, tail, parent) in BONES.items():
    eb = arm_data.edit_bones.new(name)
    eb.head, eb.tail = head, tail
    if parent:
        eb.parent = ebones[parent]
    ebones[name] = eb
bpy.ops.object.mode_set(mode="OBJECT")
bpy.ops.object.select_all(action="DESELECT")
mesh.select_set(True)
arm.select_set(True)
bpy.context.view_layer.objects.active = arm
bpy.ops.object.parent_set(type="ARMATURE_AUTO")
print("bound", len(mesh.vertex_groups), "groups")

# These are closed-mouth sculpts, so auto-weights barely tie the chin to
# the Jaw - the jaw open would not read. Reinforce Jaw on the lower-front
# of the head (the mouth/chin band) with a smooth falloff, renormalising
# each vertex's other weights to keep the sum at 1, so opening the jaw
# clearly drops the lower face.
jaw_gi = mesh.vertex_groups["Jaw"].index
for v in mesh.data.vertices:
    co = v.co
    zn = (co.z - gz) / H
    yn = (co.y - fy) / D
    xn = abs(co.x) / W
    # The lower-jaw band: clearly BELOW the nose (zn centred low) and
    # excluding the forward muzzle/nose tip (yn > 0.10), so a protruding
    # dog nose stays fully on the Head and does not tear when the jaw
    # opens. Smooth falloff, renormalised, symmetric by abs(x).
    band = (1.0 - abs(zn - 0.47) / 0.09) * (1.0 - yn / 0.34) \
        * (1.0 - xn / 0.26)
    if 0.38 < zn < 0.56 and 0.10 < yn < 0.34 and xn < 0.26 and band > 0:
        target = 0.85 * min(1.0, band)
        others = [(g.group, g.weight) for g in v.groups
                  if g.group != jaw_gi]
        osum = sum(w for _, w in others)
        scale = (1.0 - target) / osum if osum > 1e-6 else 0.0
        for gi, w in others:
            mesh.vertex_groups[gi].add([v.index], w * scale, "REPLACE")
        mesh.vertex_groups[jaw_gi].add([v.index], target, "REPLACE")


def key(pb, frame, loc=None, rot=None):
    if loc is not None:
        pb.location = Vector(loc)
        pb.keyframe_insert("location", frame=frame)
    if rot is not None:
        pb.rotation_mode = "XYZ"
        pb.rotation_euler = Euler(
            tuple(math.radians(a) for a in rot), "XYZ")
        pb.keyframe_insert("rotation_euler", frame=frame)


ALL = list(BONES.keys())[1:]


def make_clip(name, length, painter):
    if arm.animation_data is None:
        arm.animation_data_create()
    act = bpy.data.actions.new(name)
    arm.animation_data.action = act
    for pb in arm.pose.bones:
        pb.location = (0, 0, 0)
        pb.rotation_mode = "XYZ"
        pb.rotation_euler = (0, 0, 0)
    pb = arm.pose.bones
    for b in ALL:
        key(pb[b], 1, loc=(0, 0, 0), rot=(0, 0, 0))
        key(pb[b], length, loc=(0, 0, 0), rot=(0, 0, 0))
    painter(pb)
    track = arm.animation_data.nla_tracks.new()
    track.name = name
    track.strips.new(name, 1, act)
    arm.animation_data.action = None
    print("clip", name, length)


B = H


def idle(pb):
    for f, dz in ((1, 0), (16, 0.012), (32, -0.006), (48, 0)):
        key(pb["Body"], f, loc=(0, dz * B, 0))
    for f, a in ((1, 0), (16, 2.0), (32, -1.5), (48, 0)):
        key(pb["Head"], f, rot=(a, 0, 0))
    # gentle left-right rock (roll about the up axis of the Body bone)
    for f, a in ((1, 0), (12, 3), (24, 0), (36, -3), (48, 0)):
        key(pb["Body"], f, rot=(0, a, 0))


def talk(pb):
    # No mouth cavity, so "talking" is the whole face: a big jaw drop
    # stretching the lower face, the head bobbing/nodding per syllable, a
    # squash bounce of the body, and the ears flopping. Reads lively.
    syl = ((4, 34), (8, 5), (12, 26), (16, 4), (22, 40), (27, 6),
           (33, 24), (38, 4), (44, 30), (48, 0))
    key(pb["Jaw"], 1, rot=(0, 0, 0))
    for f, a in syl:
        key(pb["Jaw"], f, rot=(a, 0, 0))
    for f, a in ((1, 0), (4, -5), (12, 3), (22, -6), (33, 2),
                 (44, -5), (48, 0)):
        key(pb["Head"], f, rot=(a, 0, 0))
    for f, dz in ((1, 0), (4, -0.02), (8, 0.01), (22, -0.025),
                  (27, 0.01), (44, -0.02), (48, 0)):
        key(pb["Body"], f, loc=(0, dz * B, 0))
    for s, sign in (("L", 1), ("R", -1)):
        for f, a in ((1, 0), (4, 9 * sign), (12, -4 * sign),
                     (22, 11 * sign), (33, -4 * sign), (44, 8 * sign),
                     (48, 0)):
            key(pb["Ear." + s], f, rot=(a, 0, 0))


def blink(pb):
    for s, d in (("L", 0), ("R", 1)):
        for f, k in ((1 + d, 0), (4 + d, 1.0), (6 + d, 1.0),
                     (9 + d, 0), (12, 0)):
            key(pb["Eye." + s], f, loc=(0, -k * 0.05 * B, 0))


def wiggle(pb):
    for f, a in ((1, 0), (12, 6), (24, 0), (36, -6), (48, 0)):
        key(pb["Body"], f, rot=(0, a, 0))
        key(pb["Head"], f, rot=(0, -a * 0.5, 0))
    for s, sign in (("L", 1), ("R", -1)):
        for f, a in ((1, 0), (12, 14 * sign), (24, 0),
                     (36, -14 * sign), (48, 0)):
            key(pb["Ear." + s], f, rot=(0, a, 0))


make_clip("Idle", 48, idle)
make_clip("Talk", 48, talk)
make_clip("Blink", 12, blink)
make_clip("Wiggle", 48, wiggle)

mesh.data.materials.clear()
white = bpy.data.materials.new("skin")
white.use_nodes = True
mesh.data.materials.append(white)
for p in mesh.data.polygons:
    p.material_index = 0

bpy.ops.object.select_all(action="DESELECT")
for o in bpy.data.objects:
    if o.type in ("ARMATURE", "MESH"):
        o.select_set(True)
bpy.context.view_layer.objects.active = arm
bpy.ops.export_scene.gltf(
    filepath=GLB_OUT, export_format="GLB", use_selection=True,
    export_animations=True, export_skins=True)
print("exported", GLB_OUT)
