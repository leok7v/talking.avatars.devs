# Pose-match stage 1: render the dino across a camera grid (yaw, pitch,
# fov) at a chosen Idle frame, transparent background, square frame, all
# from one Blender session. Writes cand_<i>.png + params.json for the
# scoring stage to diff against dino.png.
#   blender -b --python pose_render.py -- <glb> <outdir> [yaws] [pitches]
import bpy, sys, math, mathutils, json, os

argv = sys.argv[sys.argv.index("--") + 1:]
glb = argv[0]
outdir = argv[1]
yaws = [float(x) for x in argv[2].split(",")] if len(argv) > 2 \
    else [-60, -40, -25, -10, 0, 15, 30]
pitches = [float(x) for x in argv[3].split(",")] if len(argv) > 3 \
    else [-2, 8, 18]
fovs = [28.0, 42.0]
res = 360
os.makedirs(outdir, exist_ok=True)

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=glb)
arm = next((o for o in bpy.data.objects if o.type == 'ARMATURE'), None)
hu = max((o for o in bpy.data.objects if o.type == 'MESH'),
         key=lambda o: len(o.data.vertices))
idle = next((a for a in bpy.data.actions if "Idle" in a.name), None)
if idle is not None and arm is not None:
    if arm.animation_data is None:
        arm.animation_data_create()
    arm.animation_data.action = idle
    bpy.context.scene.frame_set(int(idle.frame_range[0]))
bpy.context.view_layer.update()
vs = [hu.matrix_world @ v.co for v in hu.data.vertices]
lo = mathutils.Vector(min(p[i] for p in vs) for i in range(3))
hi = mathutils.Vector(max(p[i] for p in vs) for i in range(3))
center = (lo + hi) * 0.5
radius = (hi - lo).length

world = bpy.data.worlds.new("w")
bpy.context.scene.world = world
world.use_nodes = True
world.node_tree.nodes["Background"].inputs[1].default_value = 0.5
for ang in (30, -50):
    light = bpy.data.objects.new("s", bpy.data.lights.new("s", 'SUN'))
    light.data.energy = 2.6
    light.rotation_euler = (math.radians(55), 0, math.radians(ang))
    bpy.context.scene.collection.objects.link(light)
sc = bpy.context.scene
sc.render.engine = 'BLENDER_EEVEE'
sc.render.film_transparent = True
sc.render.resolution_x = res
sc.render.resolution_y = res
cam_data = bpy.data.cameras.new("c")
cam = bpy.data.objects.new("c", cam_data)
sc.collection.objects.link(cam)
sc.camera = cam

records = []
i = 0
for fov in fovs:
    for pitch in pitches:
        for yaw in yaws:
            cam_data.lens_unit = 'FOV'
            cam_data.angle = math.radians(fov)
            ry = math.radians(yaw)
            rp = math.radians(pitch)
            d = radius / (2.0 * math.tan(math.radians(fov) * 0.5)) * 2.2
            dirv = mathutils.Vector(
                (math.cos(rp) * math.sin(ry),
                 -math.cos(rp) * math.cos(ry),
                 math.sin(rp)))
            cam.location = center + dirv * d
            cam.rotation_euler = (center - cam.location) \
                .to_track_quat('-Z', 'Z').to_euler()
            path = os.path.join(outdir, f"cand_{i}.png")
            sc.render.filepath = path
            bpy.ops.render.render(write_still=True)
            records.append({"i": i, "yaw": yaw, "pitch": pitch,
                            "fov": fov, "path": path})
            i += 1
json.dump(records, open(os.path.join(outdir, "params.json"), "w"))
print("rendered", i, "candidates")
