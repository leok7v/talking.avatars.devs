# Bake ONE UV texture for the dino by projecting dino.png through the
# matched in-app camera. UV-unwrap the rigged mesh (posed at the Idle
# frame Leo matched), then rasterize every face into the texture; each
# texel's screen position is the barycentric blend of its triangle's
# vertices projected by that camera, sampled from dino.png (X-mirrored
# for the occluded side). Writes tmp/texture.png + a textured preview.
#   blender -b --python bake_texture.py -- <rigged.glb> <tex_size>
import bpy, sys, math, mathutils
import numpy as np

argv = sys.argv[sys.argv.index("--") + 1:]
GLB = argv[0]
TEX = int(argv[1]) if len(argv) > 1 else 2048
# "project" = bake dino.png through the matched camera; "vcolor" = bake
# the mesh's own clean vertex colours + gold crown (the clean base).
MODE = argv[2] if len(argv) > 2 else "project"
UNWRAP = argv[3] if len(argv) > 3 else "smart"
GOLD = np.array([0.95, 0.76, 0.20])


# One continuous island: an azimuthal (polar) map with the head at the
# texture centre. Each vertex's angle from the head direction is the
# radius, its azimuth (0 = belly-down) the angle, so head -> centre,
# tail/back -> rim, belly seam -> a radial line, corners transparent.

# Recognizable side-profile layout: UV = (nose-to-tail, up) so the whole
# dino reads as its own silhouette - head/neck/body/legs/tail all in
# place, belly along the bottom edge, back along the top. Left and right
# sides share UVs (symmetric: paint once, applies both). Easy to mark.

def side_unwrap(hu):
    mw = np.array(hu.matrix_world)
    rest = np.array([mw @ np.array([v.co.x, v.co.y, v.co.z, 1.0])
                     for v in hu.data.vertices])[:, :3]
    lo, hi = rest.min(0), rest.max(0)
    pad = 0.06
    u = pad + (1 - 2 * pad) * (rest[:, 1] - lo[1]) / (hi[1] - lo[1])
    v = pad + (1 - 2 * pad) * (rest[:, 2] - lo[2]) / (hi[2] - lo[2])
    uvl = hu.data.uv_layers.new(name="UVMap")
    for loop in hu.data.loops:
        i = loop.vertex_index
        uvl.data[loop.index].uv = (float(u[i]), float(v[i]))
    hu.data.uv_layers.active = uvl


def polar_unwrap(hu):
    mw = np.array(hu.matrix_world)
    rest = np.array([mw @ np.array([v.co.x, v.co.y, v.co.z, 1.0])
                     for v in hu.data.vertices])[:, :3]
    c = (rest.min(0) + rest.max(0)) * 0.5
    head = rest[rest[:, 2].argmax()]
    up = head - c
    up = up / np.linalg.norm(up)
    down = np.array([0.0, 0.0, -1.0])
    ua = down - up * (down @ up)
    ua = ua / np.linalg.norm(ua)
    wa = np.cross(up, ua)
    d = rest - c
    d = d / np.linalg.norm(d, axis=1, keepdims=True)
    alpha = np.arccos(np.clip(d @ up, -1, 1))
    beta = np.arctan2(d @ wa, d @ ua)
    r = (alpha / np.pi) * 0.96
    vu = 0.5 + 0.5 * r * np.cos(beta)
    vv = 0.5 + 0.5 * r * np.sin(beta)
    uvl = hu.data.uv_layers.new(name="UVMap")
    for loop in hu.data.loops:
        i = loop.vertex_index
        uvl.data[loop.index].uv = (float(vu[i]), float(vv[i]))
    hu.data.uv_layers.active = uvl
PNG = "/Users/leo/code/dino/dino.png"
OUT = "/Users/leo/code/dino/tmp/texture.png"
PREVIEW = "/Users/leo/code/dino/tmp/texture_preview.png"
FIT, YAW, PITCH, DIST, FOVY = 1.2, 0.59, 0.26, 2.6, 0.61


def ry(a):
    c, s = math.cos(a), math.sin(a)
    return np.array([[c, 0, s, 0], [0, 1, 0, 0],
                     [-s, 0, c, 0], [0, 0, 0, 1]])


def rx(a):
    c, s = math.cos(a), math.sin(a)
    return np.array([[1, 0, 0, 0], [0, c, -s, 0],
                     [0, s, c, 0], [0, 0, 0, 1]])


bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=GLB)
arm = next((o for o in bpy.data.objects if o.type == 'ARMATURE'), None)
hu = max((o for o in bpy.data.objects if o.type == 'MESH'),
         key=lambda o: len(o.data.vertices))
idle = next((a for a in bpy.data.actions if "Idle" in a.name), None)
if idle and arm:
    if arm.animation_data is None:
        arm.animation_data_create()
    arm.animation_data.action = idle
    bpy.context.scene.frame_set(int(idle.frame_range[0]))
bpy.context.view_layer.objects.active = hu
bpy.ops.object.select_all(action='DESELECT')
hu.select_set(True)
if UNWRAP == "side":
    side_unwrap(hu)
elif UNWRAP == "polar":
    polar_unwrap(hu)
else:
    bpy.ops.object.mode_set(mode='EDIT')
    bpy.ops.mesh.select_all(action='SELECT')
    bpy.ops.uv.smart_project(angle_limit=1.15, island_margin=0.02)
    bpy.ops.object.mode_set(mode='OBJECT')

deps = bpy.context.evaluated_depsgraph_get()
me = hu.evaluated_get(deps).to_mesh()
mw = np.array(hu.matrix_world)
nmat = np.array(hu.matrix_world.to_3x3())
P = np.array([mw @ np.array([v.co.x, v.co.y, v.co.z, 1.0])
              for v in me.vertices])
N = np.array([nmat @ np.array([v.normal.x, v.normal.y, v.normal.z])
              for v in me.vertices])
lo, hi = P[:, :3].min(0), P[:, :3].max(0)
center = (lo + hi) * 0.5
scale = FIT / (hi - lo).max()
fit = np.diag([scale, scale, scale, 1.0])
fit[:3, 3] = -center * scale
model = rx(PITCH) @ ry(YAW) @ fit
view = np.eye(4)
view[2, 3] = -DIST
f = 1.0 / math.tan(FOVY * 0.5)
proj = np.array([[f, 0, 0, 0], [0, f, 0, 0],
                 [0, 0, -1, -0.1], [0, 0, -1, 0]])
mvp = proj @ view @ model


def screen(p4):
    clip = p4 @ mvp.T
    ndc = clip[:, :3] / clip[:, 3:4]
    return np.stack([(ndc[:, 0] + 1) * 0.5, (ndc[:, 1] + 1) * 0.5], 1)


su = screen(P)
Pm = P.copy()
Pm[:, 0] = 2 * center[0] - Pm[:, 0]
sm = screen(Pm)
nrot = (model[:3, :3] @ N.T).T
front = (nrot[:, 2] > 0.0).astype(np.float32)

img = bpy.data.images.load(PNG)
W, H = img.size
px = np.array(img.pixels[:]).reshape(H, W, 4)
a = px[:, :, 3]
mask = a > 0.5 if a.min() < 0.97 else ~np.all(px[:, :, :3] > 0.94, 2)
ys, xs = np.where(mask)
py0, py1, px0, px1 = ys.min(), ys.max(), xs.min(), xs.max()
fmask = front > 0.5
umin, umax = su[fmask, 0].min(), su[fmask, 0].max()
vmin, vmax = su[fmask, 1].min(), su[fmask, 1].max()


def sample(uv):
    fx = np.clip((uv[:, 0] - umin) / (umax - umin), 0, 1)
    fy = np.clip((uv[:, 1] - vmin) / (vmax - vmin), 0, 1)
    ix = np.clip((px0 + fx * (px1 - px0)).astype(int), 0, W - 1)
    iy = np.clip((py0 + fy * (py1 - py0)).astype(int), 0, H - 1)
    return px[iy, ix, :3], mask[iy, ix]


uvl = me.uv_layers.active.data
vcol = None
if MODE == "vcolor":
    cad = hu.data.color_attributes["Color"].data
    vcol = np.array([list(cad[i].color)[:3]
                     for i in range(len(hu.data.vertices))])
tex = np.zeros((TEX, TEX, 3), np.float32)
filled = np.zeros((TEX, TEX), bool)
me.calc_loop_triangles()
for tri in me.loop_triangles:
    vid = tri.vertices
    luv = np.array([uvl[li].uv[:] for li in tri.loops]) * (TEX - 1)
    x0 = max(0, int(luv[:, 0].min()))
    x1 = min(TEX - 1, int(luv[:, 0].max()) + 1)
    y0 = max(0, int(luv[:, 1].min()))
    y1 = min(TEX - 1, int(luv[:, 1].max()) + 1)
    if x1 <= x0 or y1 <= y0:
        continue
    gx, gy = np.meshgrid(np.arange(x0, x1 + 1), np.arange(y0, y1 + 1))
    px0t, py0t = luv[0]
    px1t, py1t = luv[1]
    px2t, py2t = luv[2]
    det = (py1t - py2t) * (px0t - px2t) + (px2t - px1t) * (py0t - py2t)
    if abs(det) < 1e-9:
        continue
    b0 = ((py1t - py2t) * (gx - px2t) + (px2t - px1t)
          * (gy - py2t)) / det
    b1 = ((py2t - py0t) * (gx - px2t) + (px0t - px2t)
          * (gy - py2t)) / det
    b2 = 1 - b0 - b1
    inside = (b0 >= -0.01) & (b1 >= -0.01) & (b2 >= -0.01)
    if not inside.any():
        continue
    bb = np.stack([b0[inside], b1[inside], b2[inside]], 1)
    if MODE == "vcolor":
        if tri.material_index == 1:
            col = np.tile(GOLD, (bb.shape[0], 1))
        else:
            col = bb @ vcol[list(vid)]
    else:
        sc = (bb[:, 0:1] * su[vid[0]] + bb[:, 1:2] * su[vid[1]]
              + bb[:, 2:3] * su[vid[2]])
        scm = (bb[:, 0:1] * sm[vid[0]] + bb[:, 1:2] * sm[vid[1]]
               + bb[:, 2:3] * sm[vid[2]])
        fr = (bb[:, 0] * front[vid[0]] + bb[:, 1] * front[vid[1]]
              + bb[:, 2] * front[vid[2]]) > 0.5
        col, hit = sample(sc)
        colm, hitm = sample(scm)
        col[~fr] = colm[~fr]
        hit[~fr] = hitm[~fr]
        col[~hit] = np.array([0.32, 0.62, 0.30])
    tx = gx[inside]
    ty = gy[inside]
    tex[ty, tx] = col
    filled[ty, tx] = True

# Dilate the filled texels a few pixels so UV seams do not show a
# background fringe when the texture is sampled with filtering.
for _ in range(6):
    empty = ~filled
    for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        src = np.roll(np.roll(filled, dy, 0), dx, 1)
        take = empty & src
        tex[take] = np.roll(np.roll(tex, dy, 0), dx, 1)[take]
        filled[take] = True

out = bpy.data.images.new("dinotex", TEX, TEX, alpha=True)
alpha = filled.astype(np.float32)[:, :, None]
rgba = np.dstack([tex, alpha])
out.pixels = rgba.reshape(-1).tolist()
out.filepath_raw = OUT
out.file_format = 'PNG'
out.save()
print("wrote", OUT, "filled", int(filled.sum()), "of", TEX * TEX)

# Export the unwrapped, rigged mesh so the renderer's TEXCOORD_0 matches
# this exact bake. The texture itself ships separately (loaded in Swift).
bpy.ops.object.select_all(action='DESELECT')
for o in bpy.data.objects:
    if o.type in ('ARMATURE', 'MESH', 'EMPTY'):
        o.select_set(True)
bpy.context.view_layer.objects.active = hu
bpy.ops.export_scene.gltf(
    filepath="/Users/leo/code/dino/tmp/dino_textured.glb",
    export_format='GLB', use_selection=True, export_animations=True,
    export_skins=True)
print("exported tmp/dino_textured.glb (UVs for the renderer)")

# Textured preview from the matched view.
m = bpy.data.materials.new("tex")
m.use_nodes = True
bsdf = m.node_tree.nodes["Principled BSDF"]
bsdf.inputs["Roughness"].default_value = 0.6
tn = m.node_tree.nodes.new("ShaderNodeTexImage")
tn.image = out
m.node_tree.links.new(tn.outputs["Color"], bsdf.inputs["Base Color"])
hu.data.materials.clear()
hu.data.materials.append(m)
for poly in hu.data.polygons:
    poly.material_index = 0
ws = [hu.matrix_world @ v.co for v in hu.data.vertices]
blo = mathutils.Vector(min(p[i] for p in ws) for i in range(3))
bhi = mathutils.Vector(max(p[i] for p in ws) for i in range(3))
c = (blo + bhi) * 0.5
ext = bhi - blo
maxd = max(ext)
cam = bpy.data.objects.new("c", bpy.data.cameras.new("c"))
cam.data.type = 'ORTHO'
cam.data.ortho_scale = maxd * 1.25
d = mathutils.Vector((0.55, -1.0, 0.18)).normalized()
cam.location = c + d * maxd * 3
cam.rotation_euler = (c - cam.location).to_track_quat('-Z', 'Z').to_euler()
bpy.context.scene.collection.objects.link(cam)
bpy.context.scene.camera = cam
w = bpy.data.worlds.new("w")
bpy.context.scene.world = w
w.use_nodes = True
w.node_tree.nodes["Background"].inputs[1].default_value = 0.7
sun = bpy.data.objects.new("s", bpy.data.lights.new("s", 'SUN'))
sun.data.energy = 2.6
sun.rotation_euler = (math.radians(40), 0, math.radians(20))
bpy.context.scene.collection.objects.link(sun)
sc = bpy.context.scene
sc.render.engine = 'BLENDER_EEVEE'
sc.render.film_transparent = True
sc.render.resolution_x = 480
sc.render.resolution_y = 480
sc.render.filepath = PREVIEW
bpy.ops.render.render(write_still=True)
print("wrote", PREVIEW)
