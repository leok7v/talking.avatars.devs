# Repaint the dino skin from scratch to the reference's read: a flat
# green back graded lighter toward the belly, a cream throat/belly inside
# the red loop Leo drew, soft dark-green dapples on the flank, and a fine
# green/yellow velvet stipple. Crown and eye are carried over untouched.
#   python3 paint_skin.py
import numpy as np
from PIL import Image, ImageFilter
from scipy.ndimage import binary_fill_holes

SKIN = "/Users/leo/code/dino/Resources/DinoSkin.png"
MARK = "/Users/leo/code/dino/tmp/texture-marked.png"
OUT = "/Users/leo/code/dino/tmp/texture-velvet.png"
rng = np.random.default_rng(7)

a = np.array(Image.open(SKIN).convert("RGBA")).astype(np.float32)
rgb, al = a[:, :, :3], a[:, :, 3]
H, W = al.shape
m = al > 10
r, g, b = rgb[:, :, 0], rgb[:, :, 1], rgb[:, :, 2]
yy, xx = np.mgrid[0:H, 0:W]

# Preserve crown (warm gold, dilated) and the eye (a disk at its centre).
gold = (r >= g - 5) & (r > 175) & (g > 135) & (b < 120) & m
gold = np.array(Image.fromarray((gold * 255).astype("uint8"))
                .filter(ImageFilter.MaxFilter(7))) > 0
eye = ((xx - 180) ** 2 + (yy - 237) ** 2) < 48 ** 2
preserve = gold | eye
body = m & ~preserve

# Cream region = the interior of Leo's red loop, found by flood-filling
# inward from a throat seed against a dilated red barrier.
mk = np.array(Image.open(MARK).convert("RGB")).astype(int)
mr, mg, mb = mk[:, :, 0], mk[:, :, 1], mk[:, :, 2]
red = (mr > 150) & (mg < 140) & (mb < 120) & (mr - mg > 45) & (mr - mb > 50)
red = np.array(Image.fromarray((red * 255).astype("uint8"))
               .filter(ImageFilter.MaxFilter(11))) > 0
cream = (binary_fill_holes(red) & ~red) & body
creamf = np.asarray(Image.fromarray((cream * 255).astype("uint8"))
                    .filter(ImageFilter.GaussianBlur(5)), np.float32) / 255.0

# Flat green base, graded from a darker back (top) to a lighter, warmer
# flank (toward the belly) so the marble is gone but the form still reads.
ys = yy[body]
v = (yy - ys.min()) / float(ys.max() - ys.min())
back = np.array([84, 138, 72], np.float32)
flank = np.array([138, 178, 98], np.float32)
out = (back[None, None] * (1 - v[:, :, None])
       + flank[None, None] * v[:, :, None])

# Lay the cream over the green with the feathered loop as its alpha.
cv = np.clip((v - 0.30) / 0.55, 0, 1)
creamcol = (np.array([228, 212, 150], np.float32)[None, None] * (1 - cv[:, :, None])
            + np.array([214, 196, 132], np.float32)[None, None] * cv[:, :, None])
cf = creamf[:, :, None]
out = out * (1 - cf) + creamcol * cf

green = body & (creamf < 0.5)

# Dark-green oval dapples, biased to the upper back/flank (smaller y).
gy, gx = np.where(green & (yy < int(yy[green].mean())))
spot = np.zeros((H, W), np.float32)
for k in rng.choice(len(gx), 30, replace=False):
    cx, cy = gx[k], gy[k]
    rxx, ryy = rng.uniform(12, 24), rng.uniform(9, 17)
    e = ((xx - cx) / rxx) ** 2 + ((yy - cy) / ryy) ** 2
    s = np.clip(1.0 - e, 0.0, 1.0)
    spot = np.maximum(spot, s * s * (3 - 2 * s))
dark = np.array([66, 116, 50], np.float32)
amt = (0.5 * spot * green)[:, :, None]
out = out * (1 - amt) + dark * amt


def noise(cell, seed):
    h, w = H // cell + 2, W // cell + 2
    grid = np.random.default_rng(seed).random((h, w)).astype(np.float32)
    up = Image.fromarray((grid * 255).astype("uint8")) \
        .resize((w * cell, h * cell), Image.BILINEAR)
    return np.asarray(up, np.float32)[:H, :W] / 255.0


# Fine velvet stipple: a small, low-contrast green speckle - the back is
# a tight velvety pattern, no big yellow blotches. Highlights lean only
# slightly warm; shadows are a deeper green. Faint on the cream belly.
stip = 0.6 * noise(3, 11) + 0.4 * noise(5, 12)
hi = np.clip((stip - 0.62) / 0.16, 0, 1)
lo = np.clip((0.40 - stip) / 0.16, 0, 1)
warm = np.array([150, 184, 92], np.float32)
deep = np.array([84, 132, 62], np.float32)
fac = green * 1.0 + (cream & body) * 0.20
for c in range(3):
    out[:, :, c] += fac * (hi * (warm[c] - out[:, :, c]) * 0.20
                           + lo * (deep[c] - out[:, :, c]) * 0.20)

out[preserve] = rgb[preserve]
out = np.clip(out, 0, 255)
Image.fromarray(np.dstack([out, al]).astype("uint8"), "RGBA").save(OUT)
print("wrote", OUT, "cream px", int(cream.sum()), "green px", int(green.sum()))
