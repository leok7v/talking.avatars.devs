# Build the rigged, animated frog from the raw Hunyuan mv mesh:
# decimate ~480k -> ~7k faces, verify the surface is one watertight
# shell (weld if not), build a 12-bone armature placed by bbox
# fractions (the probe says the import is already Z-up, ground at -Z,
# facing -Y), bind with auto-weights, author five clips - Idle, Hop,
# Croak, Blink, Talk - then export one GLB for the app renderer.
# Clips use ONLY rotation/translation channels: the renderer skips
# scale, so the croak puff and the blinks are translation-based
# (throat bone pushes out, eye bones sink the domes).
#   blender -b --python build_frog.py
import bpy
import bmesh
import math
from mathutils import Vector, Euler

GLB_IN = "/Users/leo/code/dino/tmp/hunyuan/frog_mv.glb"
GLB_OUT = "/Users/leo/code/dino/tmp/frog/FrogKing.glb"
TARGET_FACES = 7000
FPS = 24

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.context.scene.render.fps = FPS
bpy.ops.import_scene.gltf(filepath=GLB_IN)
mesh = max((o for o in bpy.data.objects if o.type == "MESH"),
           key=lambda o: len(o.data.vertices))
for o in [o for o in bpy.data.objects
          if o.type == "MESH" and o is not mesh]:
    bpy.data.objects.remove(o, do_unlink=True)
bpy.context.view_layer.objects.active = mesh
bpy.ops.object.select_all(action="DESELECT")
mesh.select_set(True)
bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)

dec = mesh.modifiers.new("dec", "DECIMATE")
dec.ratio = TARGET_FACES / len(mesh.data.polygons)
bpy.ops.object.modifier_apply(modifier="dec")
print("decimated to", len(mesh.data.polygons), "faces,",
      len(mesh.data.vertices), "verts")

bm = bmesh.new()
bm.from_mesh(mesh.data)
boundary = sum(1 for e in bm.edges if len(e.link_faces) == 1)
bm.free()
print("boundary edges:", boundary, "(0 = watertight)")

bpy.ops.object.shade_smooth()

ws = [mesh.matrix_world @ v.co for v in mesh.data.vertices]
lo = Vector((min(p[i] for p in ws) for i in range(3)))
hi = Vector((max(p[i] for p in ws) for i in range(3)))
W, D, H = hi.x - lo.x, hi.y - lo.y, hi.z - lo.z
gz, fy, my = lo.z, lo.y, (lo.y + hi.y) * 0.5

# Atlas UV, human-character style: split the skin into a FRONT and a
# BACK island along a smoothed front/back terminator, then let the
# angle-based unwrap relax each island non-linearly so the face reads
# head-on (eyes, brow, mouth paintable where they appear from the
# front), the back likewise. A linear projection cannot do this: the
# brow overlaps the crown frontally and the eyes smear from the side.
import numpy as np

polys = mesh.data.polygons
labels = np.array([0 if p.normal.y < 0 else 1 for p in polys])
edge_faces = {}
for p in polys:
    for ek in p.edge_keys:
        edge_faces.setdefault(ek, []).append(p.index)
nbrs = [[] for _ in polys]
for fl in edge_faces.values():
    if len(fl) == 2:
        nbrs[fl[0]].append(fl[1])
        nbrs[fl[1]].append(fl[0])
# Majority smoothing removes the label islands that concave spots (the
# eye-dome backs, leg folds) would otherwise carve out.
for _ in range(12):
    nxt = labels.copy()
    for f in range(len(polys)):
        votes = labels[nbrs[f]].sum() * 2 + labels[f]
        nxt[f] = 1 if votes * 2 > (len(nbrs[f]) * 2 + 1) else 0
    labels = nxt
print("front faces", int((labels == 0).sum()),
      "back faces", int((labels == 1).sum()))


# Seam every front/back boundary edge, then let Blender angle-unwrap and
# pack. The bake below projects each texel by world position, so the
# exact island count, packing and orientation do not matter - any valid
# non-overlapping layout works. (An earlier attempt to force exactly two
# connected islands by flipping labels never converged: a flipped
# fragment just becomes a new isolated fragment of the other label.)
ekey_to_edge = {tuple(sorted(e.vertices)): e for e in mesh.data.edges}
seams = 0
for ek, fl in edge_faces.items():
    if len(fl) == 2 and labels[fl[0]] != labels[fl[1]]:
        ekey_to_edge[tuple(sorted(ek))].use_seam = True
        seams += 1
print("seam edges", seams)

uvl = mesh.data.uv_layers.new(name="UVMap")
mesh.data.uv_layers.active = uvl
bpy.context.view_layer.objects.active = mesh
bpy.ops.object.mode_set(mode="EDIT")
bpy.ops.mesh.select_all(action="SELECT")
bpy.ops.uv.unwrap(method="ANGLE_BASED", margin=0.02)
bpy.ops.uv.pack_islands(margin=0.01)
bpy.ops.object.mode_set(mode="OBJECT")

uvd = mesh.data.uv_layers.active.data
verts = mesh.data.vertices

# Bake the reference photos straight onto the islands: every texel's
# barycentric world position projects orthographically into the front
# (or back) reference cutout - the eyes, brow and mouth land exactly
# where the mesh features are, no hand placement.
def photo(path):
    im = bpy.data.images.load(path)
    w, h = im.size
    arr = np.array(im.pixels[:], np.float32).reshape(h, w, 4)
    ys, xs = np.where(arr[:, :, 3] > 0.5)
    return arr, (xs.min(), xs.max(), ys.min(), ys.max())


F, fbox = photo("/Users/leo/code/dino/tmp/frog/front.png")
B, bbox = photo("/Users/leo/code/dino/tmp/frog/back.png")

T = 1024
tex = np.zeros((T, T, 3), np.float32)
filled = np.zeros((T, T), bool)
sampled = np.zeros((T, T), bool)
greens = []
for p in polys:
    lab = labels[p.index]
    img, (bx0, bx1, by0, by1) = (F, fbox) if lab == 0 else (B, bbox)
    ih, iw = img.shape[:2]
    pts = np.array([uvd[li].uv[:] for li in p.loop_indices]) * (T - 1)
    wpos = np.array([verts[mesh.data.loops[li].vertex_index].co[:]
                     for li in p.loop_indices])
    for k in range(1, len(pts) - 1):
        tri = pts[[0, k, k + 1]]
        wp = wpos[[0, k, k + 1]]
        x0, x1 = int(tri[:, 0].min()), int(tri[:, 0].max()) + 1
        y0, y1 = int(tri[:, 1].min()), int(tri[:, 1].max()) + 1
        gx, gy = np.meshgrid(np.arange(x0, x1 + 1),
                             np.arange(y0, y1 + 1))
        (ax, ay), (bx, by), (cx, cy) = tri
        det = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
        if abs(det) < 1e-9:
            continue
        b0 = ((by - cy) * (gx - cx) + (cx - bx) * (gy - cy)) / det
        b1 = ((cy - ay) * (gx - cx) + (ax - cx) * (gy - cy)) / det
        b2 = 1 - b0 - b1
        inside = (b0 >= -0.02) & (b1 >= -0.02) & (b2 >= -0.02)
        if not inside.any():
            continue
        bb = np.stack([b0[inside], b1[inside], b2[inside]], 1)
        pw = bb @ wp
        if lab == 0:
            px = (pw[:, 0] - lo.x) / W
        else:
            px = (hi.x - pw[:, 0]) / W
        pz = (pw[:, 2] - lo.z) / H
        ix = np.clip((bx0 + px * (bx1 - bx0)).astype(int), 0, iw - 1)
        # bpy pixel rows start at the image bottom, like world z
        iy = np.clip((by0 + pz * (by1 - by0)).astype(int), 0, ih - 1)
        rgb = img[iy, ix, :3]
        hit = img[iy, ix, 3] > 0.5
        ty, tx = gy[inside], gx[inside]
        ty = np.clip(ty, 0, T - 1)
        tx = np.clip(tx, 0, T - 1)
        tex[ty, tx] = rgb
        filled[ty, tx] = True
        sampled[ty, tx] = hit
        if hit.any():
            greens.append(rgb[hit])

# Texels whose projection missed the cutout (lateral stretch) take the
# island's median body green; crown texels are forced gold so the brow
# occluding the crown in the front photo cannot paint it green.
body = np.median(np.concatenate(greens), 0)
tex[filled & ~sampled] = body
for p in polys:
    if all(verts[mesh.data.loops[li].vertex_index].co.z - lo.z
           > 0.853 * H for li in p.loop_indices):
        pts = np.array([uvd[li].uv[:] for li in p.loop_indices]) * (T - 1)
        x0, x1 = int(pts[:, 0].min()), int(pts[:, 0].max()) + 1
        y0, y1 = int(pts[:, 1].min()), int(pts[:, 1].max()) + 1
        tex[max(0, y0):y1 + 1, max(0, x0):x1 + 1] = (0.93, 0.75, 0.29)

for _ in range(6):
    empty = ~filled
    for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        src = np.roll(np.roll(filled, dy, 0), dx, 1)
        take = empty & src
        tex[take] = np.roll(np.roll(tex, dy, 0), dx, 1)[take]
        filled[take] = True

img = bpy.data.images.new("skin", T, T, alpha=True)
px = np.zeros((T, T, 4), np.float32)
px[:, :, :3] = tex
px[:, :, 3] = filled.astype(np.float32)
img.pixels = px.reshape(-1).tolist()
img.filepath_raw = "/Users/leo/code/dino/tmp/frog/FrogSkin.png"
img.file_format = "PNG"
img.save()
print("baked FrogSkin.png,", int(filled.sum()), "texels")

# Armature: positions as fractions of the upright bbox. Z up, ground at
# lo.z, face toward -Y (lo.y side), rump toward +Y.


def at(x, y, z):
    return Vector((x * W, fy + y * D, gz + z * H))


BONES = {
    #  name:        (head,                tail,                parent)
    "root":        (at(0, 0.5, 0.0),     at(0, 0.5, 0.08),    None),
    "Body":        (at(0, 0.55, 0.22),   at(0, 0.45, 0.52),   "root"),
    "Head":        (at(0, 0.45, 0.55),   at(0, 0.30, 0.82),   "Body"),
    "Jaw":         (at(0, 0.28, 0.42),   at(0, 0.08, 0.36),   "Head"),
    "Throat":      (at(0, 0.30, 0.28),   at(0, 0.16, 0.22),   "Head"),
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
    print("clip", name, length, "frames")


# Pose-bone local axes after auto-orient: Y runs head->tail, so a bone
# pointing down moves its tip forward/back via rotation about X. The
# amounts below are in armature units (the frog is ~2 units tall).
B = H  # shorthand


def idle(pb):
    for f, dz in ((1, 0), (12, 0.012), (24, 0), (36, -0.008), (48, 0)):
        key(pb["Body"], f, loc=(0, dz * B, 0))
    for f, ang in ((1, 0), (16, 1.6), (32, -1.2), (48, 0)):
        key(pb["Head"], f, rot=(ang, 0, 0))


def hop(pb):
    crouch, launch, apex, land = 8, 14, 20, 27
    for f, dz in ((1, 0), (crouch, -0.085 * B), (launch, 0.16 * B),
                  (apex, 0.21 * B), (land, -0.05 * B), (36, 0)):
        key(pb["Body"], f, loc=(0, dz, 0))
    for side in ("L", "R"):
        leg = pb["HindLeg." + side]
        for f, ang in ((1, 0), (crouch, 28), (launch, -24), (apex, -12),
                       (land, 22), (36, 0)):
            key(leg, f, rot=(ang, 0, 0))
        fl = pb["FrontLeg." + side]
        for f, ang in ((1, 0), (crouch, 10), (launch, -16), (apex, -8),
                       (land, 12), (36, 0)):
            key(fl, f, rot=(ang, 0, 0))
    for f, ang in ((1, 0), (crouch, 7), (launch, -8), (land, 5), (36, 0)):
        key(pb["Head"], f, rot=(ang, 0, 0))


def croak(pb):
    th = pb["Throat"]
    for f, k in ((1, 0), (8, 1.0), (16, 1.0), (22, 0.15), (28, 0.7),
                 (34, 0.1), (40, 0)):
        key(th, f, loc=(0, k * 0.072 * B, 0))
    for f, ang in ((1, 0), (8, -4), (16, -4), (22, 0), (28, -2.5),
                   (40, 0)):
        key(pb["Head"], f, rot=(ang, 0, 0))


def blink(pb):
    for side, d in (("L", 0), ("R", 1)):
        eye = pb["Eye." + side]
        for f, k in ((1 + d, 0), (4 + d, 1.0), (6 + d, 1.0),
                     (9 + d, 0), (12, 0)):
            key(eye, f, loc=(0, -k * 0.085 * B, 0))


def talk(pb):
    jaw = pb["Jaw"]
    opens = ((4, 24), (8, 3), (12, 17), (16, 2), (22, 29), (27, 4),
             (33, 14), (38, 2), (44, 20), (48, 0))
    key(jaw, 1, rot=(0, 0, 0))
    for f, ang in opens:
        key(jaw, f, rot=(ang, 0, 0))
    for f, ang in ((1, 0), (12, 2), (26, -2.5), (40, 1.5), (48, 0)):
        key(pb["Head"], f, rot=(ang, 0, 0))


make_clip("Idle", 48, idle)
make_clip("Hop", 36, hop)
make_clip("Croak", 40, croak)
make_clip("Blink", 12, blink)
make_clip("Talk", 48, talk)

# The renderer requires a material per primitive (it reads the
# baseColorFactor); the skin texture carries all the color, so white.
mat = bpy.data.materials.new("skin")
mat.use_nodes = True
mesh.data.materials.clear()
mesh.data.materials.append(mat)
for poly in mesh.data.polygons:
    poly.material_index = 0

bpy.ops.object.select_all(action="DESELECT")
mesh.select_set(True)
arm.select_set(True)
bpy.context.view_layer.objects.active = arm
import os
os.makedirs(os.path.dirname(GLB_OUT), exist_ok=True)
bpy.ops.export_scene.gltf(
    filepath=GLB_OUT, export_format="GLB", use_selection=True,
    export_animations=True, export_skins=True)
print("exported", GLB_OUT)
