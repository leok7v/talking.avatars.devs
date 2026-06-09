#!/usr/bin/env python3
# Pose-match stage 2: score each rendered candidate against dino.png.
# Both are reduced to a silhouette mask + RGB; the candidate is scaled
# and centred to the reference silhouette, then scored by shape (1 - IoU)
# and colour (mean RGB distance over the overlap). Reports the closest
# pose and writes a side-by-side + difference heatmap for it.
#   pose_score.py <dino.png> <canddir> <outprefix>
import sys
import json
import numpy as np
from PIL import Image

ref_path, cand_dir, out = sys.argv[1], sys.argv[2], sys.argv[3]
WORK = 360


def load_rgba(path):
    im = Image.open(path).convert("RGBA").resize((WORK, WORK))
    return np.asarray(im).astype(np.float32) / 255.0


def mask_of(rgba):
    a = rgba[:, :, 3]
    if a.min() < 0.97:
        return a > 0.5
    rgb = rgba[:, :, :3]
    return ~np.all(rgb > 0.95, axis=2)


def bbox(mask):
    ys, xs = np.where(mask)
    return xs.min(), ys.min(), xs.max(), ys.max()


# Scale + translate a candidate so its silhouette bbox matches the
# reference's, so scoring is about pose and colour, not size/position.

def align(rgba, mask, ref_mask):
    rx0, ry0, rx1, ry1 = bbox(ref_mask)
    cx0, cy0, cx1, cy1 = bbox(mask)
    rh, ch = (ry1 - ry0), (cy1 - cy0)
    s = rh / max(ch, 1)
    im = Image.fromarray((rgba * 255).astype(np.uint8))
    nw, nh = max(1, int(WORK * s)), max(1, int(WORK * s))
    im = im.resize((nw, nh))
    big = np.zeros((WORK * 3, WORK * 3, 4), np.float32)
    arr = np.asarray(im).astype(np.float32) / 255.0
    ccx = (cx0 + cx1) * 0.5 * s
    ccy = (cy0 + cy1) * 0.5 * s
    rcx = (rx0 + rx1) * 0.5 + WORK
    rcy = (ry0 + ry1) * 0.5 + WORK
    ox, oy = int(rcx - ccx), int(rcy - ccy)
    big[oy:oy + nh, ox:ox + nw] = arr
    crop = big[WORK:WORK * 2, WORK:WORK * 2]
    return crop


def score(ref_rgb, ref_mask, cand):
    cmask = mask_of(cand)
    inter = ref_mask & cmask
    union = ref_mask | cmask
    iou = inter.sum() / max(union.sum(), 1)
    if inter.sum() > 50:
        diff = np.abs(ref_rgb - cand[:, :, :3])[inter]
        col = float(diff.mean())
    else:
        col = 1.0
    return (1.0 - iou) + 0.5 * col, 1.0 - iou, col, cmask


ref = load_rgba(ref_path)
ref_mask = mask_of(ref)
ref_rgb = ref[:, :, :3]
records = json.load(open(f"{cand_dir}/params.json"))
results = []
for r in records:
    cand = load_rgba(r["path"])
    aligned = align(cand, mask_of(cand), ref_mask)
    total, shp, col, _ = score(ref_rgb, ref_mask, aligned)
    results.append((total, shp, col, r, aligned))
results.sort(key=lambda t: t[0])
print("rank  total  shape  color  yaw pitch fov")
for total, shp, col, r, _ in results[:8]:
    print(f"  {total:.3f}  {shp:.3f}  {col:.3f}  "
          f"y={r['yaw']:>5} p={r['pitch']:>4} f={r['fov']:>4}")

best = results[0]
aligned = best[4]
ref_im = Image.fromarray((ref * 255).astype(np.uint8)).convert("RGB")
cand_im = Image.fromarray((aligned * 255).astype(np.uint8)).convert("RGB")
inter = ref_mask & mask_of(aligned)
heat = np.zeros((WORK, WORK, 3), np.float32)
d = np.abs(ref_rgb - aligned[:, :, :3]).mean(axis=2)
heat[:, :, 0] = np.where(inter, d, 0) * 2.5
heat[:, :, 1] = np.where(inter, 1 - d, 0) * 0.6
heat_im = Image.fromarray((np.clip(heat, 0, 1) * 255).astype(np.uint8))
combo = Image.new("RGB", (WORK * 3, WORK), (245, 245, 245))
combo.paste(ref_im, (0, 0))
combo.paste(cand_im, (WORK, 0))
combo.paste(heat_im, (WORK * 2, 0))
combo.save(f"{out}_match.png")
b = best[3]
print(f"\nBEST pose: yaw={b['yaw']} pitch={b['pitch']} fov={b['fov']} "
      f"total={best[0]:.3f} (shape={best[1]:.3f} color={best[2]:.3f})")
print(f"wrote {out}_match.png  (ref | our-render | diff-heatmap)")
