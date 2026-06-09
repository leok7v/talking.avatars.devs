#!/usr/bin/env python3
# Option B, stage 1: fit an orthographic camera (azimuth, elevation) to
# each reference photo by matching the mesh silhouette to the photo's
# alpha silhouette (the pose-match idea, run in numpy). Scale + offset
# are solved analytically from the silhouette bounding boxes, so only
# two angles are searched. Writes mv_cams.json and an edge-overlay per
# view so the fit can be eyeballed before the expensive bake.
#   python3 mv_fit.py
import json
import numpy as np
import trimesh
from PIL import Image, ImageFilter

GLB = "/Users/leo/code/dino/tmp/new/FrogPrince.glb"
NEW = "/Users/leo/code/dino/tmp/new"
VIEWS = {"front": "facing-front.png",
         "left": "facing-left.png",
         "back": "back.png"}
R = 512  # silhouette working resolution

scene = trimesh.load(GLB, process=False)
mesh = max(scene.geometry.values(), key=lambda g: len(g.vertices)) \
    if isinstance(scene, trimesh.Scene) else scene
V = np.asarray(mesh.vertices, np.float64)
Fc = np.asarray(mesh.faces, np.int64)
center = (V.min(0) + V.max(0)) * 0.5


# This GLB is glTF Y-up: +Y is the frog's height, Z is depth (front/back),
# X is width. Azimuth orbits around Y; elevation tilts over.
def basis(az, el):
    a, e = np.radians(az), np.radians(el)
    d = np.array([np.sin(a) * np.cos(e), np.sin(e),
                  np.cos(a) * np.cos(e)])   # object -> camera
    fwd = -d
    up0 = np.array([0.0, 1.0, 0.0])
    right = np.cross(up0, fwd)
    right /= np.linalg.norm(right)
    up = np.cross(fwd, right)
    return fwd, right, up


def project(az, el):
    fwd, right, up = basis(az, el)
    P = V - center
    sx = P @ right
    sy = P @ up
    depth = P @ fwd
    return sx, sy, depth


def raster_tris(px, py, res):
    # Fill the mesh triangles into a boolean mask at res x res, px/py in
    # pixel coords. Scanline-free: per-triangle bbox + barycentric.
    m = np.zeros((res, res), bool)
    tx = px[Fc]
    ty = py[Fc]
    for i in range(len(Fc)):
        x0, x1 = tx[i].min(), tx[i].max()
        y0, y1 = ty[i].min(), ty[i].max()
        ix0, ix1 = max(0, int(x0)), min(res - 1, int(x1) + 1)
        iy0, iy1 = max(0, int(y0)), min(res - 1, int(y1) + 1)
        if ix1 <= ix0 or iy1 <= iy0:
            continue
        gx, gy = np.meshgrid(np.arange(ix0, ix1 + 1),
                             np.arange(iy0, iy1 + 1))
        ax, ay = tx[i, 0], ty[i, 0]
        bx, by = tx[i, 1], ty[i, 1]
        cx, cy = tx[i, 2], ty[i, 2]
        det = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
        if abs(det) < 1e-9:
            continue
        l0 = ((by - cy) * (gx - cx) + (cx - bx) * (gy - cy)) / det
        l1 = ((cy - ay) * (gx - cx) + (ax - cx) * (gy - cy)) / det
        inside = (l0 >= 0) & (l1 >= 0) & (l0 + l1 <= 1)
        m[gy[inside], gx[inside]] = True
    return m


def photo_mask(path):
    im = Image.open(path).convert("RGBA")
    a = np.asarray(im)[:, :, 3] > 128
    return im, a


def fit_view(name, mask):
    ys, xs = np.where(mask)
    rb = (xs.min(), xs.max(), ys.min(), ys.max())   # ref bbox
    raR = (rb[1] - rb[0]) / (rb[3] - rb[1] + 1e-9)   # ref aspect
    best = None
    grid = [(az, el) for az in range(0, 360, 15)
            for el in range(-25, 35, 10)]
    for az, el in grid:
        sx, sy = project(az, el)[:2]
        # map mesh silhouette bbox onto the ref bbox in a RxR canvas
        mnx, mxx = sx.min(), sx.max()
        mny, mxy = sy.min(), sy.max()
        s = min((rb[1] - rb[0]) / (mxx - mnx + 1e-9),
                (rb[3] - rb[2]) / (mxy - mny + 1e-9))
        # fit a RxR canvas scaled to the ref's own pixel grid
        ph, pw = mask.shape
        px = (sx - mnx) * s + rb[0]
        py = (mxy - sy) * s + rb[2]           # flip: world up -> row up
        scl = R / max(pw, ph)
        m = raster_tris(px * scl, py * scl, R)
        ref = np.asarray(Image.fromarray(mask).resize((R, R)))
        inter = (m & ref).sum()
        union = (m | ref).sum()
        iou = inter / (union + 1e-9)
        if best is None or iou > best[0]:
            best = (iou, az, el)
    return best


cams = {}
for name, fn in VIEWS.items():
    im, mask = photo_mask(f"{NEW}/{fn}")
    iou, az, el = fit_view(name, mask)
    # refine around the winner
    for az2 in np.arange(az - 12, az + 13, 3):
        for el2 in np.arange(el - 8, el + 9, 3):
            sx, sy = project(az2, el2)[:2]
            ys, xs = np.where(mask)
            rb = (xs.min(), xs.max(), ys.min(), ys.max())
            mnx, mxx = sx.min(), sx.max()
            mny, mxy = sy.min(), sy.max()
            s = min((rb[1] - rb[0]) / (mxx - mnx + 1e-9),
                    (rb[3] - rb[2]) / (mxy - mny + 1e-9))
            ph, pw = mask.shape
            scl = R / max(pw, ph)
            m = raster_tris(((sx - mnx) * s + rb[0]) * scl,
                            ((mxy - sy) * s + rb[2]) * scl, R)
            ref = np.asarray(Image.fromarray(mask).resize((R, R)))
            i2 = (m & ref).sum() / ((m | ref).sum() + 1e-9)
            if i2 > iou:
                iou, az, el = i2, float(az2), float(el2)
    cams[name] = {"az": float(az), "el": float(el), "iou": round(iou, 3)}
    print(f"{name:6s} az {az:6.1f} el {el:5.1f} IoU {iou:.3f}")

    # edge overlay for eyeballing
    sx, sy, _ = project(az, el)
    ys, xs = np.where(mask)
    rb = (xs.min(), xs.max(), ys.min(), ys.max())
    mnx, mxx = sx.min(), sx.max()
    mny, mxy = sy.min(), sy.max()
    s = min((rb[1] - rb[0]) / (mxx - mnx + 1e-9),
            (rb[3] - rb[2]) / (mxy - mny + 1e-9))
    px = (sx - mnx) * s + rb[0]
    py = (mxy - sy) * s + rb[2]
    full = raster_tris(px, py, max(mask.shape))[:mask.shape[0],
                                                :mask.shape[1]]
    edge = (Image.fromarray(full).filter(ImageFilter.FIND_EDGES))
    over = im.convert("RGBA").copy()
    ea = np.asarray(edge) > 0
    ov = np.asarray(over).copy()
    ov[ea] = [255, 30, 30, 255]
    Image.fromarray(ov).save(f"{NEW}/fit_{name}.png")

json.dump(cams, open(f"{NEW}/mv_cams.json", "w"), indent=2)
print("wrote mv_cams.json + fit_*.png overlays")
