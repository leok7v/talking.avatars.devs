# Put our 12-bone frog rig + clips onto the new high-res frogPrince mesh
# (tmp/glbs) and ship it as Resources/Frog.glb + FrogSkin.png. The new
# mesh already carries clean UVs + a baked albedo, so the albedo IS the
# skin - no projection bake. The app's Metal renderer shades matte, so
# the GLB material is plain white and the albedo travels as FrogSkin.png.
#   blender -b --python rig_frog.py
import bpy
import math
from mathutils import Vector, Euler

GLB_IN = "/Users/leo/code/dino/glb/frogPrince/frogPrince.glb"
GLB_OUT = "/Users/leo/code/dino/Resources/Frog.glb"
SKIN_OUT = "/Users/leo/code/dino/Resources/FrogSkin.png"
TARGET_FACES = 11000
FPS = 24

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.context.scene.render.fps = FPS
# merge_vertices welds the duplicate verts the glTF exporter splits at
# every UV/normal seam (~9.7k on this mesh). Without it the mesh has
# thousands of coincident-but-unjoined verts that skin apart into holes
# under animation; Blender keeps UVs per-loop, so the albedo is intact.
bpy.ops.import_scene.gltf(filepath=GLB_IN, merge_vertices=True)
mesh = max((o for o in bpy.data.objects if o.type == "MESH"),
           key=lambda o: len(o.data.vertices))
for o in [o for o in bpy.data.objects if o is not mesh]:
    bpy.data.objects.remove(o, do_unlink=True)
bpy.context.view_layer.objects.active = mesh
bpy.ops.object.select_all(action="DESELECT")
mesh.select_set(True)
bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)

# Save the albedo as FrogSkin.png (the renderer samples it via TEXCOORD_0).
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
    print("skin", img.size, "->", SKIN_OUT)

if len(mesh.data.polygons) > TARGET_FACES:
    dec = mesh.modifiers.new("dec", "DECIMATE")
    dec.ratio = TARGET_FACES / len(mesh.data.polygons)
    bpy.ops.object.modifier_apply(modifier="dec")
print("mesh", len(mesh.data.polygons), "faces", len(mesh.data.vertices),
      "verts")
bpy.ops.object.shade_smooth()

ws = [mesh.matrix_world @ v.co for v in mesh.data.vertices]
lo = Vector((min(p[i] for p in ws) for i in range(3)))
hi = Vector((max(p[i] for p in ws) for i in range(3)))
W, D, H = hi.x - lo.x, hi.y - lo.y, hi.z - lo.z
gz, fy = lo.z, lo.y


def at(x, y, z):
    return Vector((x * W, fy + y * D, gz + z * H))


BONES = {
    "root":        (at(0, 0.5, 0.0),      at(0, 0.5, 0.08),     None),
    "Body":        (at(0, 0.55, 0.22),    at(0, 0.45, 0.52),    "root"),
    "Head":        (at(0, 0.45, 0.55),    at(0, 0.30, 0.82),    "Body"),
    "Jaw":         (at(0, 0.28, 0.42),    at(0, 0.08, 0.36),    "Head"),
    "Throat":      (at(0, 0.30, 0.28),    at(0, 0.16, 0.22),    "Head"),
    "Eye.L":       (at(0.20, 0.30, 0.80), at(0.20, 0.30, 0.92), "Head"),
    "Eye.R":       (at(-0.20, 0.30, 0.80), at(-0.20, 0.30, 0.92), "Head"),
    "FrontLeg.L":  (at(0.27, 0.35, 0.34), at(0.33, 0.22, 0.02), "Body"),
    "FrontLeg.R":  (at(-0.27, 0.35, 0.34), at(-0.33, 0.22, 0.02), "Body"),
    "HindLeg.L":   (at(0.36, 0.72, 0.30), at(0.42, 0.85, 0.02), "Body"),
    "HindLeg.R":   (at(-0.36, 0.72, 0.30), at(-0.42, 0.85, 0.02), "Body"),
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
print("bound", len(mesh.vertex_groups), "vertex groups")


def key(pb, frame, loc=None, rot=None):
    if loc is not None:
        pb.location = Vector(loc)
        pb.keyframe_insert("location", frame=frame)
    if rot is not None:
        pb.rotation_mode = "XYZ"
        pb.rotation_euler = Euler(
            tuple(math.radians(a) for a in rot), "XYZ")
        pb.keyframe_insert("rotation_euler", frame=frame)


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
    for b in ("Body", "Head", "Jaw", "Throat", "Eye.L", "Eye.R",
              "HindLeg.L", "HindLeg.R", "FrontLeg.L", "FrontLeg.R"):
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
    for f, dz in ((1, 0), (12, 0.012), (24, 0), (36, -0.008), (48, 0)):
        key(pb["Body"], f, loc=(0, dz * B, 0))
    for f, a in ((1, 0), (16, 1.6), (32, -1.2), (48, 0)):
        key(pb["Head"], f, rot=(a, 0, 0))
    # gentle left-right rock
    for f, a in ((1, 0), (12, 3), (24, 0), (36, -3), (48, 0)):
        key(pb["Body"], f, rot=(0, a, 0))


def hop(pb):
    cr, la, ap, ld = 8, 14, 20, 27
    for f, dz in ((1, 0), (cr, -0.085 * B), (la, 0.16 * B),
                  (ap, 0.21 * B), (ld, -0.05 * B), (36, 0)):
        key(pb["Body"], f, loc=(0, dz, 0))
    for s in ("L", "R"):
        for f, a in ((1, 0), (cr, 28), (la, -24), (ap, -12),
                     (ld, 22), (36, 0)):
            key(pb["HindLeg." + s], f, rot=(a, 0, 0))
        for f, a in ((1, 0), (cr, 10), (la, -16), (ap, -8),
                     (ld, 12), (36, 0)):
            key(pb["FrontLeg." + s], f, rot=(a, 0, 0))
    for f, a in ((1, 0), (cr, 7), (la, -8), (ld, 5), (36, 0)):
        key(pb["Head"], f, rot=(a, 0, 0))


def croak(pb):
    for f, k in ((1, 0), (8, 1.0), (16, 1.0), (22, 0.15), (28, 0.7),
                 (34, 0.1), (40, 0)):
        key(pb["Throat"], f, loc=(0, k * 0.072 * B, 0))
    for f, a in ((1, 0), (8, -4), (16, -4), (22, 0), (28, -2.5), (40, 0)):
        key(pb["Head"], f, rot=(a, 0, 0))


def blink(pb):
    for s, d in (("L", 0), ("R", 1)):
        for f, k in ((1 + d, 0), (4 + d, 1.0), (6 + d, 1.0),
                     (9 + d, 0), (12, 0)):
            key(pb["Eye." + s], f, loc=(0, -k * 0.085 * B, 0))


def talk(pb):
    # Bigger jaw, head bob per syllable, a body squash-bounce and a throat
    # pulse so the whole frog talks, not just the jaw.
    opens = ((4, 34), (8, 4), (12, 24), (16, 3), (22, 40), (27, 5),
             (33, 20), (38, 3), (44, 28), (48, 0))
    key(pb["Jaw"], 1, rot=(0, 0, 0))
    for f, a in opens:
        key(pb["Jaw"], f, rot=(a, 0, 0))
    for f, a in ((1, 0), (4, -4), (12, 3), (22, -5), (33, 2),
                 (44, -4), (48, 0)):
        key(pb["Head"], f, rot=(a, 0, 0))
    for f, dz in ((1, 0), (4, -0.018), (22, -0.022), (44, -0.018),
                  (48, 0)):
        key(pb["Body"], f, loc=(0, dz * B, 0))
    for f, k in ((1, 0), (4, 0.5), (22, 0.6), (44, 0.5), (48, 0)):
        key(pb["Throat"], f, loc=(0, k * 0.03 * B, 0))


make_clip("Idle", 48, idle)
make_clip("Hop", 36, hop)
make_clip("Croak", 40, croak)
make_clip("Blink", 12, blink)
make_clip("Talk", 48, talk)

# Plain white material for the matte Metal path (albedo ships as the PNG).
for m in list(mesh.data.materials):
    pass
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
