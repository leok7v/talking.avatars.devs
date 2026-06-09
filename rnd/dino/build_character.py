# Turn a Hunyuan3D-generated dino mesh into a rigged, animated, flat-
# colored GLB that drops into the app's skinned renderer, reusing the
# Apatosaurus armature and its five tuned clips. Headless Blender.
#
#   blender -b --python build_character.py -- <hunyuan.glb> <out.glb>
#                                            [tris] [preview_dir]
#
# Pipeline: decimate -> per-axis bbox-remap the 29-bone armature onto
# the cute proportions -> scale clip location channels by the same
# ratio -> auto-weight bind -> region-color (green body, cream belly by
# downward normal, gold crown by head-top position) -> export GLB. The
# armature carries the same clip names the renderer already lists, so
# only the loader's primitive-count assert changes app-side.
import bpy, sys, math, mathutils

APATO = "/Users/leo/code/dino/Resources/Apatosaurus.glb"
GREEN = (0.32, 0.62, 0.30, 1.0)
CREAM = (0.92, 0.86, 0.62, 1.0)
GOLD = (0.95, 0.76, 0.20, 1.0)
EYE = (0.04, 0.05, 0.07, 1.0)
SPOT = (0.20, 0.45, 0.21, 1.0)
NAIL = (0.90, 0.85, 0.66, 1.0)
BLUE = (0.50, 0.52, 0.86, 1.0)


def args():
    a = sys.argv[sys.argv.index("--") + 1:]
    src = a[0]
    out = a[1]
    tris = int(a[2]) if len(a) > 2 else 6000
    preview = a[3] if len(a) > 3 else ""
    return src, out, tris, preview


def imp(path):
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=path)
    return [o for o in bpy.data.objects if o not in before]


def world_bounds(obj):
    lo = mathutils.Vector((1e9,) * 3)
    hi = -lo
    for v in obj.data.vertices:
        w = obj.matrix_world @ v.co
        lo = mathutils.Vector(min(a, b) for a, b in zip(lo, w))
        hi = mathutils.Vector(max(a, b) for a, b in zip(hi, w))
    return lo, hi


def biggest_mesh(objs):
    return max((o for o in objs if o.type == 'MESH'),
               key=lambda o: len(o.data.vertices))


def join_loose(objs):
    for o in bpy.data.objects:
        o.select_set(o.type == 'MESH')
    bpy.context.view_layer.objects.active = biggest_mesh(objs)
    if sum(1 for o in objs if o.type == 'MESH') > 1:
        bpy.ops.object.join()
    return bpy.context.view_layer.objects.active


def decimate(obj, tris):
    faces = len(obj.data.polygons)
    if faces > tris:
        m = obj.modifiers.new("dec", 'DECIMATE')
        m.ratio = tris / faces
        bpy.context.view_layer.objects.active = obj
        bpy.ops.object.modifier_apply(modifier=m.name)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.object.select_all(action='DESELECT')
    obj.select_set(True)
    bpy.ops.object.mode_set(mode='EDIT')
    bpy.ops.mesh.normals_make_consistent(inside=False)
    bpy.ops.object.mode_set(mode='OBJECT')
    bpy.ops.object.shade_smooth()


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


def refit_and_bind(arm, apa, hu):
    alo, ahi = world_bounds(apa)
    aspan = ahi - alo
    acen = (alo + ahi) * 0.5
    hlo0, hhi0 = world_bounds(hu)
    hu.scale = (aspan.z / (hhi0 - hlo0).z,) * 3
    bpy.context.view_layer.update()
    hlo, hhi = world_bounds(hu)
    hu.location = hu.location + (acen - (hlo + hhi) * 0.5)
    bpy.context.view_layer.update()
    hlo, hhi = world_bounds(hu)
    hspan = hhi - hlo
    ratio = mathutils.Vector(hspan[i] / aspan[i] for i in range(3))
    mw = arm.matrix_world
    inv = mw.inverted()

    def remap(p):
        frac = mathutils.Vector(
            (p[i] - alo[i]) / aspan[i] for i in range(3))
        return mathutils.Vector(
            hlo[i] + frac[i] * hspan[i] for i in range(3))

    bpy.context.view_layer.objects.active = arm
    bpy.ops.object.mode_set(mode='EDIT')
    for eb in arm.data.edit_bones:
        eb.head = inv @ remap(mw @ eb.head)
        eb.tail = inv @ remap(mw @ eb.tail)
    bpy.ops.object.mode_set(mode='OBJECT')
    for act in bpy.data.actions:
        for fc in iter_fcurves(act):
            if fc.data_path.endswith(".location"):
                r = ratio[fc.array_index]
                for kp in fc.keyframe_points:
                    kp.co.y *= r
                    kp.handle_left.y *= r
                    kp.handle_right.y *= r
    bpy.data.objects.remove(apa, do_unlink=True)
    bpy.ops.object.select_all(action='DESELECT')
    hu.select_set(True)
    arm.select_set(True)
    bpy.context.view_layer.objects.active = arm
    bpy.ops.object.parent_set(type='ARMATURE_AUTO')
    return hlo, hhi


def flat_mat(name, rgba):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    b = m.node_tree.nodes["Principled BSDF"]
    b.inputs["Base Color"].default_value = rgba
    b.inputs["Roughness"].default_value = 0.6
    return m


# A material whose Base Color reads from the "Color" vertex attribute,
# so the smooth green<->cream belly blend and the spots live in COLOR_0
# (interpolated per-pixel, no per-face zigzag) while baseColorFactor
# stays white. Previews in Blender and exports as glTF COLOR_0.

DINO_PNG = "/Users/leo/code/dino/dino.png"
# The in-app view (dino.cpp): centre+scale to FIT_SIZE, orbit Rx*Ry,
# look from +Z at DIST, perspective FOVY. Replicating it here makes the
# projection align to the exact frame Leo matched to dino.png.
FIT_SIZE, VIEW_YAW, VIEW_PITCH, VIEW_DIST, FOVY = \
    1.2, 0.59, 0.26, 2.6, 0.61


def _ry(a):
    import numpy as np
    c, s = np.cos(a), np.sin(a)
    return np.array([[c, 0, s, 0], [0, 1, 0, 0],
                     [-s, 0, c, 0], [0, 0, 0, 1]])


def _rx(a):
    import numpy as np
    c, s = np.cos(a), np.sin(a)
    return np.array([[1, 0, 0, 0], [0, c, -s, 0],
                     [0, s, c, 0], [0, 0, 0, 1]])


# Project dino.png onto the mesh: for each vertex, replicate the in-app
# clip transform to find its screen pixel, then sample the png (aligned
# to the projected silhouette). Back-facing vertices borrow their X-
# mirror's colour. Bakes COLOR_0; one vcolor material drives the body.

def project_dino(hu):
    import numpy as np
    deps = bpy.context.evaluated_depsgraph_get()
    ev = hu.evaluated_get(deps)
    me = ev.to_mesh()
    mw = np.array(hu.matrix_world)
    P = np.array([mw @ np.array([v.co.x, v.co.y, v.co.z, 1.0])
                  for v in me.vertices])
    nm = np.array(hu.matrix_world.to_3x3())
    N = np.array([nm @ np.array([v.normal.x, v.normal.y, v.normal.z])
                  for v in me.vertices])
    n_verts = len(me.vertices)
    ev.to_mesh_clear()
    lo, hi = P[:, :3].min(0), P[:, :3].max(0)
    center = (lo + hi) * 0.5
    scale = FIT_SIZE / (hi - lo).max()
    fit = np.diag([scale, scale, scale, 1.0])
    fit[:3, 3] = -center * scale
    model = _rx(VIEW_PITCH) @ _ry(VIEW_YAW) @ fit
    view = np.eye(4)
    view[2, 3] = -VIEW_DIST
    f = 1.0 / np.tan(FOVY * 0.5)
    proj = np.array([[f, 0, 0, 0], [0, f, 0, 0],
                     [0, 0, -1, -0.1], [0, 0, -1, 0]])
    mvp = proj @ view @ model

    def screen(pts4):
        clip = pts4 @ mvp.T
        ndc = clip[:, :3] / clip[:, 3:4]
        return (ndc[:, 0] + 1) * 0.5, (ndc[:, 1] + 1) * 0.5

    u, v = screen(P)
    nrot = (model[:3, :3] @ N.T).T
    front = nrot[:, 2] > 0.0
    img = bpy.data.images.load(DINO_PNG)
    W, H = img.size
    px = np.array(img.pixels[:]).reshape(H, W, 4)
    a = px[:, :, 3]
    mask = a > 0.5 if a.min() < 0.97 \
        else ~np.all(px[:, :, :3] > 0.94, axis=2)
    ys, xs = np.where(mask)
    py0, py1, px0, px1 = ys.min(), ys.max(), xs.min(), xs.max()
    umin, umax = u[front].min(), u[front].max()
    vmin, vmax = v[front].min(), v[front].max()

    def sample(uu, vv):
        fx = np.clip((uu - umin) / (umax - umin), 0, 1)
        fy = np.clip((vv - vmin) / (vmax - vmin), 0, 1)
        ix = np.clip((px0 + fx * (px1 - px0)).astype(int), 0, W - 1)
        iy = np.clip((py0 + fy * (py1 - py0)).astype(int), 0, H - 1)
        return px[iy, ix, :3], mask[iy, ix]

    Pm = P.copy()
    Pm[:, 0] = 2 * center[0] - Pm[:, 0]
    um, vm = screen(Pm)
    col, hit = sample(u, v)
    colm, hitm = sample(um, vm)
    use_mirror = ~front
    col[use_mirror] = colm[use_mirror]
    hit[use_mirror] = hitm[use_mirror]
    fallback = np.array(GREEN[:3])
    col[~hit] = fallback
    body = vcolor_material("DinoBody")
    hu.data.materials.clear()
    hu.data.materials.append(body)
    ca = hu.data.color_attributes.new(
        name="Color", type='FLOAT_COLOR', domain='POINT')
    for i in range(n_verts):
        ca.data[i].color = (float(col[i, 0]), float(col[i, 1]),
                            float(col[i, 2]), 1.0)
    for poly in hu.data.polygons:
        poly.material_index = 0
    print("projected png onto", n_verts, "verts;",
          int(front.sum()), "front-facing")


def vcolor_material(name):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nodes = m.node_tree.nodes
    bsdf = nodes["Principled BSDF"]
    bsdf.inputs["Roughness"].default_value = 0.6
    attr = nodes.new("ShaderNodeVertexColor")
    attr.layer_name = "Color"
    m.node_tree.links.new(attr.outputs["Color"],
                          bsdf.inputs["Base Color"])
    return m


def set_white_vcolor(obj):
    ca = obj.data.color_attributes.new(
        name="Color", type='FLOAT_COLOR', domain='POINT')
    for d in ca.data:
        d.color = (1.0, 1.0, 1.0, 1.0)


# Body colour lives entirely in COLOR_0: a smooth ventral cream blend
# (from each vertex's downward-ness plus a centre throat stripe to the
# jaw) over green, with a handful of darker dorsal spots. Crown verts go
# white so the gold crown material reads clean; the crown stays its own
# sharp-edged material.

def paint_dino(hu, lo, hi):
    span = hi - lo
    body = vcolor_material("DinoBody")
    gold = flat_mat("CrownGold", GOLD)
    hu.data.materials.clear()
    hu.data.materials.append(body)
    hu.data.materials.append(gold)
    mw = hu.matrix_world
    nrm = mw.to_3x3()
    crown_z = lo.z + 0.84 * span.z
    jaw_z = lo.z + 0.82 * span.z
    cx = lo.x + 0.5 * span.x
    wp = [mw @ v.co for v in hu.data.vertices]
    wn = [(nrm @ v.normal).normalized() for v in hu.data.vertices]
    # Gold = faces whose centre is up in the crown; force EVERY vertex of
    # a gold face white so green never bleeds into the crown (the streaks
    # came from crown-base faces with mixed-height verts).
    gold_verts = set()
    for poly in hu.data.polygons:
        cz = sum(wp[v].z for v in poly.vertices) / len(poly.vertices)
        if cz > crown_z:
            poly.material_index = 1
            gold_verts.update(poly.vertices)
        else:
            poly.material_index = 0
    dorsal = [i for i in range(len(wp)) if wn[i].z > 0.15
              and lo.z + 0.40 * span.z < wp[i].z < crown_z]
    step = max(1, len(dorsal) // 9)
    centers = [wp[dorsal[k]] for k in range(0, len(dorsal), step)][:9]
    spot_r = 0.12 * span.z
    green = mathutils.Vector(GREEN[:3])
    cream = mathutils.Vector(CREAM[:3])
    spot = mathutils.Vector(SPOT[:3])
    blue = mathutils.Vector(BLUE[:3])
    # dino.png's two lavender shoulder dabs: a small accent on the
    # front-upper chest, slightly off centre, on one side.
    bz = lo.z + 0.62 * span.z
    by = lo.y + 0.30 * span.y
    bx = cx + 0.10 * span.x
    blue_centers = [mathutils.Vector((bx, by, bz)),
                    mathutils.Vector((bx + 0.05 * span.x, by,
                                      bz + 0.05 * span.z))]
    blue_r = 0.05 * span.z
    ca = hu.data.color_attributes.new(
        name="Color", type='FLOAT_COLOR', domain='POINT')
    for i in range(len(wp)):
        p, n = wp[i], wn[i]
        if i in gold_verts:
            col = mathutils.Vector((1.0, 1.0, 1.0))
        else:
            t = max(0.0, min(1.0, -n.z / 0.5))
            if n.y < -0.4 and abs(p.x - cx) < 0.18 * span.x \
                    and p.z < jaw_z:
                t = max(t, 0.72)
            col = green.lerp(cream, t)
            import os
            if not os.environ.get("FLAT"):
                if n.z > 0.0 and centers:
                    d = min((p - c).length for c in centers)
                    if d < spot_r:
                        f = 1.0 - d / spot_r
                        col = col.lerp(spot, 0.6 * f * f)
                if n.y < 0.2:
                    bd = min((p - bc).length for bc in blue_centers)
                    if bd < blue_r:
                        bf = 1.0 - bd / blue_r
                        col = col.lerp(blue, 0.7 * bf * bf)
        ca.data[i].color = (col.x, col.y, col.z, 1.0)


# Small dark eyeballs SEATED ON the head surface: for each side, find
# the head vertex nearest a front-side target at eye height and sink the
# ball ~0.6 radius into it (so it reads set-in, not stuck-on), with a
# tiny white highlight proud of the front-upper. Weighted 100% to Head;
# a white COLOR_0 lets the dark/shine materials show through.

def add_eyes(arm, hu):
    nm = hu.matrix_world.to_3x3()
    wp = [hu.matrix_world @ v.co for v in hu.data.vertices]
    wn = [(nm @ v.normal).normalized() for v in hu.data.vertices]
    lo = mathutils.Vector(min(p[i] for p in wp) for i in range(3))
    hi = mathutils.Vector(max(p[i] for p in wp) for i in range(3))
    span = hi - lo
    headi = [i for i in range(len(wp))
             if wp[i].z > lo.z + 0.66 * span.z]
    hlo = mathutils.Vector(
        min(wp[i][k] for i in headi) for k in range(3))
    hhi = mathutils.Vector(
        max(wp[i][k] for i in headi) for k in range(3))
    hsp = hhi - hlo
    r = 0.10 * max(hsp.x, hsp.z)
    cx = (hlo.x + hhi.x) * 0.5
    # Up on the brow (0.58 of head height) and set BACK from the snout
    # tip (+0.26 in depth) so the eyes sit on the face, not the nose.
    eye_z = hlo.z + 0.58 * hsp.z
    eye_y = hlo.y + 0.26 * hsp.y
    white = flat_mat("EyeWhite", (0.96, 0.96, 0.95, 1.0))
    iris = flat_mat("EyeIris", (0.42, 0.60, 0.20, 1.0))
    pupil = flat_mat("EyePupil", EYE)
    shine = flat_mat("EyeShine", (1.0, 1.0, 1.0, 1.0))
    parts = []
    # A layered cartoon eye like dino.png: white sclera, olive iris and
    # black pupil stacked outward along the surface normal, plus a glint.
    for s in (-1.0, 1.0):
        target = mathutils.Vector((cx + s * 0.46 * hsp.x, eye_y, eye_z))
        bi = min(headi, key=lambda i: (wp[i] - target).length)
        sp, sn = wp[bi], wn[bi]
        c = sp - sn * (r * 0.45)
        for rad, mat, off in ((r, white, 0.0), (r * 0.60, iris, 0.55),
                              (r * 0.40, pupil, 0.72)):
            bpy.ops.mesh.primitive_uv_sphere_add(
                segments=20, ring_count=12, radius=rad,
                location=c + sn * (r * off))
            o = bpy.context.active_object
            o.data.materials.append(mat)
            parts.append(o)
        hc = c + sn * (r * 0.82) \
            + mathutils.Vector((s * r * 0.12, -r * 0.2, r * 0.3))
        bpy.ops.mesh.primitive_uv_sphere_add(
            segments=12, ring_count=8, radius=r * 0.16, location=hc)
        o = bpy.context.active_object
        o.data.materials.append(shine)
        parts.append(o)
    for p in parts:
        bpy.context.view_layer.objects.active = p
        bpy.ops.object.shade_smooth()
        p.vertex_groups.new(name="Head").add(
            list(range(len(p.data.vertices))), 1.0, 'REPLACE')
        set_white_vcolor(p)
    bpy.ops.object.select_all(action='DESELECT')
    for p in parts:
        p.select_set(True)
    hu.select_set(True)
    bpy.context.view_layer.objects.active = hu
    bpy.ops.object.join()


# A few small claw nubs at each foot, anchored to the four foot bones
# (so they ride the gait) and tinted with the nail material. Tiny; they
# read as toenails from the front without bloating the mesh.

def add_toenails(arm, hu):
    wp = [hu.matrix_world @ v.co for v in hu.data.vertices]
    lo = mathutils.Vector(min(p[i] for p in wp) for i in range(3))
    hi = mathutils.Vector(max(p[i] for p in wp) for i in range(3))
    span = hi - lo
    cx, cy = (lo.x + hi.x) * 0.5, (lo.y + hi.y) * 0.5
    foot_top = lo.z + 0.16 * span.z
    feet = [i for i in range(len(wp)) if wp[i].z < foot_top]
    quads = {}
    for i in feet:
        p = wp[i]
        quads.setdefault((p.x > cx, p.y > cy), []).append(i)
    foot_bones = [b for b in ("FrontFoot.L", "FrontFoot.R",
                              "BackFoot.L", "BackFoot.R")
                  if arm.data.bones.get(b)]
    heads = {b: arm.matrix_world @ arm.data.bones[b].head_local
             for b in foot_bones}
    nail_mat = flat_mat("Toenail", NAIL)
    rr = 0.014 * span.z
    parts = []
    # Three claw nubs per foot, seated on the frontmost-bottom toe
    # vertices (the dino faces -Y, so min-Y is the toe edge) and weighted
    # to the nearest foot bone so they track the gait.
    for idxs in quads.values():
        if len(idxs) >= 4:
            pts = [wp[i] for i in idxs]
            cc = sum(pts, mathutils.Vector((0, 0, 0))) / len(pts)
            fb = min(heads, key=lambda b: (heads[b] - cc).length)
            toes = sorted(pts, key=lambda p: p.y)[:max(3, len(pts) // 3)]
            toes.sort(key=lambda p: p.x)
            for tp in (toes[0], toes[len(toes) // 2], toes[-1]):
                bpy.ops.mesh.primitive_ico_sphere_add(
                    subdivisions=1, radius=rr,
                    location=tp + mathutils.Vector((0, -rr * 0.5, 0)))
                nail = bpy.context.active_object
                nail.data.materials.append(nail_mat)
                nail.vertex_groups.new(name=fb).add(
                    list(range(len(nail.data.vertices))), 1.0, 'REPLACE')
                set_white_vcolor(nail)
                parts.append(nail)
    bpy.ops.object.select_all(action='DESELECT')
    for p in parts:
        p.select_set(True)
    hu.select_set(True)
    bpy.context.view_layer.objects.active = hu
    bpy.ops.object.join()


def normalize(obj):
    bpy.ops.object.select_all(action='DESELECT')
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.object.origin_set(type='ORIGIN_GEOMETRY', center='BOUNDS')
    obj.location = (0, 0, 0)


def render_walk(arm, hu, preview):
    lo, hi = world_bounds(hu)
    center = (lo + hi) * 0.5
    maxd = max(hi - lo)
    cam = bpy.data.objects.new("c", bpy.data.cameras.new("c"))
    cam.data.type = 'ORTHO'
    cam.data.ortho_scale = maxd * 1.6
    d = mathutils.Vector((0.7, -1.0, 0.32)).normalized()
    cam.location = center + d * maxd * 3
    cam.rotation_euler = (center - cam.location) \
        .to_track_quat('-Z', 'Y').to_euler()
    bpy.context.scene.collection.objects.link(cam)
    bpy.context.scene.camera = cam
    sun = bpy.data.objects.new("s", bpy.data.lights.new("s", 'SUN'))
    sun.data.energy = 3.5
    sun.rotation_euler = (math.radians(55), 0, math.radians(30))
    bpy.context.scene.collection.objects.link(sun)
    sc = bpy.context.scene
    sc.render.engine = 'BLENDER_EEVEE'
    sc.render.film_transparent = True
    sc.render.resolution_x = 320
    sc.render.resolution_y = 380
    walk = next((a for a in bpy.data.actions if "Walk" in a.name), None)
    if walk is not None:
        if arm.animation_data is None:
            arm.animation_data_create()
        arm.animation_data.action = walk
        f0, f1 = int(walk.frame_range[0]), int(walk.frame_range[1])
        for i, frac in enumerate((0.0, 0.25, 0.5, 0.75)):
            sc.frame_set(int(f0 + frac * (f1 - f0)))
            sc.render.filepath = preview + f"char_walk_{i}.png"
            bpy.ops.render.render(write_still=True)


def main():
    src, out, tris, preview = args()
    bpy.ops.wm.read_factory_settings(use_empty=True)
    ao = imp(APATO)
    arm = next(o for o in ao if o.type == 'ARMATURE')
    apa = biggest_mesh(ao)
    ho = imp(src)
    hu = join_loose(ho)
    decimate(hu, tris)
    lo, hi = refit_and_bind(arm, apa, hu)
    paint_dino(hu, lo, hi)
    # "base" output skips the eye/toenail geometry: it is the clean
    # body+crown canvas for the single-texture bake, where eyes and
    # toenails are painted in from Leo's marks instead.
    if "base" not in out:
        add_eyes(arm, hu)
        add_toenails(arm, hu)
    hu.data.color_attributes.active = hu.data.color_attributes["Color"]
    if preview:
        render_walk(arm, hu, preview)
    normalize(arm)
    for o in list(bpy.data.objects):
        o.select_set(o in (arm, hu) or o.parent == arm)
    bpy.ops.export_scene.gltf(
        filepath=out, export_format='GLB', use_selection=True,
        export_animations=True, export_skins=True,
        export_vertex_color='ACTIVE')
    print("exported", out, "tris", len(hu.data.polygons),
          "verts", len(hu.data.vertices))


main()
