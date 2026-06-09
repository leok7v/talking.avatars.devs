#!/usr/bin/env python3
# Option B, stage 2: camera-matched multi-view projection bake. Front
# (az 0) and back (az 180) are axis cameras carrying the crisp features;
# the 3/4 "left" is fitted but demoted to a blurred, weight-capped
# color-only contributor (the reference photos are independent AI
# generations, not a true turntable, so the 3/4 cannot register features
# to this mesh - it only tints the grazing side band). Every texel
# blends the views by max(0, n.viewdir)^P with a depth-buffer visibility
# test, which also resolves the eye-dome self-occlusion. Writes
# FrogSkin.png against the mesh's existing TEXCOORD_0.
#   python3 mv_bake.py
import json
import numpy as np
import trimesh
from PIL import Image, ImageFilter
from scipy.ndimage import binary_dilation

GLB = "/Users/leo/code/dino/tmp/new/FrogPrince.glb"
NEW = "/Users/leo/code/dino/tmp/new"
OUT = "/Users/leo/code/dino/tmp/new/FrogSkin.png"
T = 1024
POW = 3.0   # n.viewdir exponent: higher -> each view owns a tighter cone

scene = trimesh.load(GLB, process=False)
mesh = max(scene.geometry.values(), key=lambda g: len(g.vertices)) \
    if isinstance(scene, trimesh.Scene) else scene
V = np.asarray(mesh.vertices, np.float64)
Fc = np.asarray(mesh.faces, np.int64)
VN = np.asarray(mesh.vertex_normals, np.float64)
uv_all = np.asarray(mesh.visual.uv, np.float64)
center = (V.min(0) + V.max(0)) * 0.5

fit = json.load(open(f"{NEW}/mv_cams.json"))
# Override the two axis views to exact angles; trust the fit for the 3/4.
VIEWS = {
    "front": dict(file="facing-front.png", az=0.0, el=0.0,
                  blur=0.0, cap=1.0),
    "back":  dict(file="back.png", az=180.0, el=0.0,
                  blur=0.0, cap=1.0),
    "left":  dict(file="facing-left.png", az=fit["left"]["az"],
                  el=fit["left"]["el"], blur=10.0, cap=0.45),
    # The frog is bilaterally symmetric and there is no right photo, so
    # the right side is the left photo mirrored, projected from the
    # opposite azimuth. Without it the entire +X half bakes empty.
    "right": dict(file="facing-left.png", az=-fit["left"]["az"],
                  el=fit["left"]["el"], blur=10.0, cap=0.45,
                  mirror=True),
}


def basis(az, el):
    a, e = np.radians(az), np.radians(el)
    d = np.array([np.sin(a) * np.cos(e), np.sin(e), np.cos(a) * np.cos(e)])
    fwd = -d
    up0 = np.array([0.0, 1.0, 0.0])
    right = np.cross(up0, fwd)
    right /= np.linalg.norm(right)
    up = np.cross(fwd, right)
    return fwd, right, up


def load_photo(path, blur, mirror=False):
    im = Image.open(path).convert("RGBA")
    if mirror:
        im = im.transpose(Image.FLIP_LEFT_RIGHT)
    if blur > 0:
        im = im.filter(ImageFilter.GaussianBlur(blur))
    arr = np.asarray(im, np.float32) / 255.0
    return arr


def screen_map(sx, sy, mask):
    # affine map from world-screen coords to photo pixels via silhouette
    # bbox (independent h/v scale, the reference "stretch" the other
    # project used). Returns the params so the bake reuses the exact map.
    ys, xs = np.where(mask)
    rx0, rx1, ry0, ry1 = xs.min(), xs.max(), ys.min(), ys.max()
    sxmin, symax = sx.min(), sy.max()
    ax = (rx1 - rx0) / (sx.max() - sx.min())
    ay = (ry1 - ry0) / (sy.max() - sy.min())
    px = (sx - sxmin) * ax + rx0
    py = (symax - sy) * ay + ry0          # world up -> image row up
    par = dict(px_sxmin=sxmin, symax=symax, ax=ax, ay=ay,
               rx0=rx0, ry0=ry0)
    return px, py, par


def depth_buffer(px, py, depth, h, w):
    buf = np.full((h, w), 1e9, np.float32)
    tx, ty, td = px[Fc], py[Fc], depth[Fc]
    for i in range(len(Fc)):
        x0, x1 = int(tx[i].min()), int(tx[i].max()) + 1
        y0, y1 = int(ty[i].min()), int(ty[i].max()) + 1
        x0, x1 = max(0, x0), min(w - 1, x1)
        y0, y1 = max(0, y0), min(h - 1, y1)
        if x1 <= x0 or y1 <= y0:
            continue
        gx, gy = np.meshgrid(np.arange(x0, x1 + 1), np.arange(y0, y1 + 1))
        ax_, ay_ = tx[i, 0], ty[i, 0]
        bx_, by_ = tx[i, 1], ty[i, 1]
        cx_, cy_ = tx[i, 2], ty[i, 2]
        det = (by_ - cy_) * (ax_ - cx_) + (cx_ - bx_) * (ay_ - cy_)
        if abs(det) < 1e-9:
            continue
        l0 = ((by_ - cy_) * (gx - cx_) + (cx_ - bx_) * (gy - cy_)) / det
        l1 = ((cy_ - ay_) * (gx - cx_) + (ax_ - cx_) * (gy - cy_)) / det
        l2 = 1 - l0 - l1
        ins = (l0 >= 0) & (l1 >= 0) & (l2 >= 0)
        if not ins.any():
            continue
        dd = l0 * td[i, 0] + l1 * td[i, 1] + l2 * td[i, 2]
        yy, xx = gy[ins], gx[ins]
        cur = buf[yy, xx]
        upd = dd[ins] < cur
        buf[yy, xx] = np.where(upd, dd[ins], cur)
    return buf


# Precompute each view's projection, photo, depth buffer.
viewdata = []
for name, cfg in VIEWS.items():
    fwd, right, up = basis(cfg["az"], cfg["el"])
    mir = cfg.get("mirror", False)
    photo = load_photo(f"{NEW}/{cfg['file']}", cfg["blur"], mir)
    h, w = photo.shape[:2]
    P = V - center
    sx, sy = P @ right, P @ up
    depth = P @ fwd
    mask = load_photo(f"{NEW}/{cfg['file']}", 0.0, mir)[:, :, 3] > 0.5
    px, py, par = screen_map(sx, sy, mask)
    buf = depth_buffer(px, py, depth, h, w)
    vd = dict(name=name, fwd=fwd, right=right, up=up,
              photo=photo, h=h, w=w, buf=buf, cap=cfg["cap"])
    vd.update(par)
    viewdata.append(vd)
    print(f"{name}: photo {w}x{h}, depthbuf ready")

# Bake: for every face, rasterize its UV triangle, and for each texel
# blend the views by facing weight x visibility.
acc = np.zeros((T, T, 3), np.float64)
accw = np.zeros((T, T), np.float64)
# Visibility only needs to reject gross self-occlusion (eye-dome backs,
# a limb in front of the body); a tight EPS rejects same-surface texels
# as depth-buffer quantisation noise and riddles the bake with holes.
EPS = (V.max(0) - V.min(0)).max() * 0.10

for fi in range(len(Fc)):
    vi = Fc[fi]
    uvt = uv_all[vi] * (T - 1)
    wp = V[vi]
    nrm = VN[vi]
    x0, x1 = int(uvt[:, 0].min()), int(uvt[:, 0].max()) + 1
    y0, y1 = int(uvt[:, 1].min()), int(uvt[:, 1].max()) + 1
    x0, x1 = max(0, x0), min(T - 1, x1)
    y0, y1 = max(0, y0), min(T - 1, y1)
    if x1 <= x0 or y1 <= y0:
        continue
    gx, gy = np.meshgrid(np.arange(x0, x1 + 1), np.arange(y0, y1 + 1))
    ax_, ay_ = uvt[0]
    bx_, by_ = uvt[1]
    cx_, cy_ = uvt[2]
    det = (by_ - cy_) * (ax_ - cx_) + (cx_ - bx_) * (ay_ - cy_)
    if abs(det) < 1e-9:
        continue
    l0 = ((by_ - cy_) * (gx - cx_) + (cx_ - bx_) * (gy - cy_)) / det
    l1 = ((cy_ - ay_) * (gx - cx_) + (ax_ - cx_) * (gy - cy_)) / det
    l2 = 1 - l0 - l1
    ins = (l0 >= -0.01) & (l1 >= -0.01) & (l2 >= -0.01)
    if not ins.any():
        continue
    b0, b1, b2 = l0[ins], l1[ins], l2[ins]
    tx, ty = gx[ins], gy[ins]
    pw = (b0[:, None] * wp[0] + b1[:, None] * wp[1]
          + b2[:, None] * wp[2])
    pn = (b0[:, None] * nrm[0] + b1[:, None] * nrm[1]
          + b2[:, None] * nrm[2])
    pn /= np.linalg.norm(pn, axis=1, keepdims=True) + 1e-9
    col = np.zeros((len(tx), 3))
    wsum = np.zeros(len(tx))
    rel = pw - center
    for vd in viewdata:
        facing = -(pn @ vd["fwd"])              # >0 if pointing at cam
        w = np.clip(facing, 0, 1) ** POW * vd["cap"]
        if not (w > 0).any():
            continue
        sx = rel @ vd["right"]
        sy = rel @ vd["up"]
        dep = rel @ vd["fwd"]
        # reuse the same bbox affine as the depth pass
        # (recompute from view's precomputed px/py extents)
        px = (sx - vd["px_sxmin"]) * vd["ax"] + vd["rx0"]
        py = (vd["symax"] - sy) * vd["ay"] + vd["ry0"]
        ix = np.clip(px.astype(int), 0, vd["w"] - 1)
        iy = np.clip(py.astype(int), 0, vd["h"] - 1)
        vis = dep <= vd["buf"][iy, ix] + EPS
        samp = vd["photo"][iy, ix]
        a = samp[:, 3]
        wk = w * vis * (a > 0.5)
        col += samp[:, :3] * wk[:, None]
        wsum += wk
    good = wsum > 1e-6
    acc[ty[good], tx[good]] += col[good]
    accw[ty[good], tx[good]] += wsum[good]
print("baked faces")

filled = accw > 1e-6
tex = np.zeros((T, T, 3), np.float32)
tex[filled] = (acc[filled] / accw[filled, None])

# Crown texels (top of the head) can catch green from a grazing view;
# force any texel whose face sits above 0.86 of the height to gold.
top = center[1] + (V[:, 1].max() - center[1]) * 0.72
goldmask = np.zeros((T, T), bool)
for fi in range(len(Fc)):
    vi = Fc[fi]
    if (V[vi, 1] > top).all():
        uvt = uv_all[vi] * (T - 1)
        x0, x1 = int(uvt[:, 0].min()), int(uvt[:, 0].max()) + 1
        y0, y1 = int(uvt[:, 1].min()), int(uvt[:, 1].max()) + 1
        goldmask[max(0, y0):y1 + 1, max(0, x0):x1 + 1] = True
gold = tex[filled & goldmask]
if len(gold):
    tex[goldmask & filled] = np.median(gold, 0)

# Fill every uncovered texel from its covered neighbours (averaged), many
# passes, so interior holes and the seam fringe both close.
fill = filled.copy()
for _ in range(40):
    holes = ~fill
    if not holes.any():
        break
    nb_sum = np.zeros((T, T, 3), np.float64)
    nb_cnt = np.zeros((T, T), np.float64)
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            if dy == 0 and dx == 0:
                continue
            src = np.roll(np.roll(fill, dy, 0), dx, 1)
            srcc = np.roll(np.roll(tex, dy, 0), dx, 1)
            nb_sum += srcc * src[:, :, None]
            nb_cnt += src
    take = holes & (nb_cnt > 0)
    tex[take] = nb_sum[take] / nb_cnt[take, None]
    fill = fill | take

# glTF samples with V=0 at the bottom, but the atlas was built with row 0
# at the top, so flip vertically before saving.
rgba = np.dstack([np.clip(tex * 255, 0, 255),
                  filled.astype(np.float32) * 255]).astype(np.uint8)
rgba = np.flipud(rgba)
Image.fromarray(rgba, "RGBA").save(OUT)
print("wrote", OUT, "covered", int(filled.sum()), "texels")
