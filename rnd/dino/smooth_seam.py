# Close the front-chest shell seam that tears during jump/run. The
# Hunyuan mesh is two overlapping shells whose open boundary loops lie
# exactly on top of each other in the lower-front chest but never share
# verts (144 boundary edges in coincident pairs). Blender's remove_doubles
# refuses to merge them because the seam faces connect them, so the
# surface splits open when skinned. bmesh.ops.weld_verts force-merges the
# coincident pairs, taking the boundary count to zero with no face loss
# and no degenerate faces - the body becomes one watertight surface.
# Also drops the stray un-rigged Icosphere. UVs, rig and clips preserved.
#   blender -b --python smooth_seam.py
import bpy
import bmesh
from mathutils.kdtree import KDTree

GLB_IN = "/Users/leo/code/dino/tmp/dino_base.glb"
GLB_OUT = "/Users/leo/code/dino/tmp/dino_smooth.glb"

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=GLB_IN)
mesh = max((o for o in bpy.data.objects if o.type == "MESH"),
           key=lambda o: len(o.data.vertices))
for o in [o for o in bpy.data.objects
          if o.type == "MESH" and o is not mesh]:
    bpy.data.objects.remove(o, do_unlink=True)

bm = bmesh.new()
bm.from_mesh(mesh.data)
bm.verts.ensure_lookup_table()


def boundary_edges():
    return sum(1 for e in bm.edges if len(e.link_faces) == 1)


before = boundary_edges()

# Pair every vertex with a coincident partner and force-weld; this fuses
# the stacked shell boundary loops the de-dup operator leaves behind.
kd = KDTree(len(bm.verts))
for v in bm.verts:
    kd.insert(v.co, v.index)
kd.balance()
targetmap = {}
for v in bm.verts:
    if v in targetmap:
        continue
    for (co, idx, dist) in kd.find_range(v.co, 0.00005):
        if idx != v.index:
            other = bm.verts[idx]
            if other not in targetmap:
                targetmap[other] = v
seam = list(set(targetmap.values()))
bmesh.ops.weld_verts(bm, targetmap=targetmap)
bm.verts.ensure_lookup_table()
print("welded", len(targetmap), "coincident pairs; boundary edges",
      before, "->", boundary_edges())

# The fused shells meet at an angle, leaving a visible dent along the
# seam. Relax the seam verts plus two neighbour rings so the crease
# rounds into the chest; the shift is tiny and purely local.
ring = set(seam)
for _ in range(2):
    grown = set(ring)
    for v in ring:
        for e in v.link_edges:
            grown.add(e.other_vert(v))
    ring = grown
for _ in range(8):
    bmesh.ops.smooth_vert(bm, verts=list(ring), factor=0.5,
                          use_axis_x=True, use_axis_y=True,
                          use_axis_z=True)
bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
print("relaxed", len(ring), "seam-region verts")

bm.to_mesh(mesh.data)
bm.free()
mesh.data.update()

bpy.context.view_layer.objects.active = mesh
bpy.ops.object.select_all(action="DESELECT")
mesh.select_set(True)
bpy.ops.object.shade_smooth()

for o in bpy.data.objects:
    if o.type in ("ARMATURE", "MESH", "EMPTY"):
        o.select_set(True)
bpy.context.view_layer.objects.active = mesh
bpy.ops.export_scene.gltf(
    filepath=GLB_OUT, export_format="GLB", use_selection=True,
    export_animations=True, export_skins=True)
print("exported", GLB_OUT)
