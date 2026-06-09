# First-draft frog skin in the side-profile UV space (face left, crown
# top, both sides share). Painted from the Gemini reference colors:
# green body graded darker on the back, pale cream throat/belly, gold
# crown band, big eye with dark iris + catchlight, blush cheek, smile
# line, nostril, and the dino-style velvet stipple. Leo corrects with
# red marks on tmp/frog/texture-mark.png afterwards, like the dino.
#   python3 paint_frog.py
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

MASK = "/Users/leo/code/dino/tmp/frog/uvmask.png"
OUT = "/Users/leo/code/dino/tmp/frog/FrogSkin.png"
T = 1024
PAD = 0.06
rng = np.random.default_rng(11)


def X(yn):
    return (PAD + (1 - 2 * PAD) * yn) * T


def Y(zn):
    return (1 - (PAD + (1 - 2 * PAD) * zn)) * T


mask = np.asarray(Image.open(MASK).convert("L")) > 128
yy, xx = np.mgrid[0:T, 0:T].astype(np.float32)

# Body green, graded: darker along the back (top), warmer toward the
# belly. zn back from the image row.
zn = np.clip(((1 - yy / T) - PAD) / (1 - 2 * PAD), 0, 1)
top = np.array([108, 162, 84], np.float32)
bot = np.array([142, 192, 110], np.float32)
out = top[None, None] * zn[:, :, None] + bot[None, None] * (1 - zn[:, :, None])


def blob(cx, cy, rx, ry, color, strength=1.0):
    e = ((xx - cx) / rx) ** 2 + ((yy - cy) / ry) ** 2
    s = np.clip(1.0 - e, 0, 1)
    s = (s * s * (3 - 2 * s) * strength)[:, :, None]
    return out * (1 - s) + np.array(color, np.float32)[None, None] * s


# Cream throat + belly (front-bottom), and the chin under the mouth.
out = blob(X(0.30), Y(0.20), 0.36 * T, 0.30 * T, (216, 230, 184), 0.95)
out = blob(X(0.12), Y(0.40), 0.10 * T, 0.10 * T, (212, 228, 180), 0.85)

# Cheek blush.
out = blob(X(0.17), Y(0.55), 0.055 * T, 0.05 * T, (228, 168, 150), 0.4)

# Velvet stipple on the green (skip where cream dominates).
def noise(cell, seed):
    g = np.random.default_rng(seed).random((T // cell + 2, T // cell + 2))
    up = Image.fromarray((g * 255).astype("uint8")) \
        .resize(((T // cell + 2) * cell,) * 2, Image.BILINEAR)
    return np.asarray(up, np.float32)[:T, :T] / 255.0


stip = 0.6 * noise(3, 5) + 0.4 * noise(5, 6)
hi = np.clip((stip - 0.62) / 0.16, 0, 1)
lo_ = np.clip((0.40 - stip) / 0.16, 0, 1)
greenish = (out[:, :, 1] > out[:, :, 0] + 12)
fac = np.where(greenish, 1.0, 0.25)
warm = np.array([158, 196, 104], np.float32)
deep = np.array([88, 138, 70], np.float32)
for c in range(3):
    out[:, :, c] += fac * (hi * (warm[c] - out[:, :, c]) * 0.22
                           + lo_ * (deep[c] - out[:, :, c]) * 0.22)

# A few darker dapples on the back/head top.
gy = np.argwhere(greenish & mask & (zn > 0.55))
for k in rng.choice(len(gy), 16, replace=False):
    cy, cx = gy[k]
    out = blob(cx, cy, rng.uniform(14, 30), rng.uniform(10, 22),
               (96, 146, 76), 0.45)

# Crown band: the probe says nothing non-crown reaches above zn 0.854,
# so gold from 0.853 up covers the whole crown (base ring included)
# without leaking onto the head dome.
un = np.clip((xx / T - PAD) / (1 - 2 * PAD), 0, 1)
crown = (zn > 0.853) & (un > 0.27) & (un < 0.78)
gold = np.array([238, 192, 74], np.float32)
out[crown] = gold

img = Image.fromarray(np.clip(out, 0, 255).astype("uint8"), "RGB")
d = ImageDraw.Draw(img)

# Eye: pale dome ring, dark iris, pupil, catchlight.
ex, ey = X(0.34), Y(0.67)
S = (1 - 2 * PAD) * T


def disc(cx, cy, r, fill):
    d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=fill)


disc(ex, ey, 0.075 * S, (204, 222, 168))
disc(ex, ey, 0.052 * S, (62, 72, 42))
disc(ex, ey, 0.034 * S, (24, 22, 20))
disc(ex - 0.014 * S, ey - 0.018 * S, 0.013 * S, (250, 250, 245))

# No painted mouth line: the side projection cannot place it on the
# wrapping lip surface (it smears across the cheek); the mesh's own
# mouth crease shades the smile. Just the nostril dot.
disc(X(0.045), Y(0.62), 4, (70, 90, 50))

arr = np.array(img)
alpha = (mask * 255).astype("uint8")
rgba = np.dstack([arr, alpha])
Image.fromarray(rgba, "RGBA").save(OUT)
print("wrote", OUT)
