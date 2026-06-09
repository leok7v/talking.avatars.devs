# Repaint the dino's skin texture to the reference's velvety read: keep
# the crown, eye and cream belly; smooth the marbled green into a soft
# base; stamp dark-green oval dapples on the back/flank; sprinkle a fine
# green/yellow pimple stipple so the skin catches a velvet micro-texture.
#   python3 velvet_skin.py
import numpy as np
from PIL import Image, ImageFilter

SRC = "/Users/leo/code/dino/Resources/DinoSkin.png"
OUT = "/Users/leo/code/dino/tmp/texture-velvet.png"
rng = np.random.default_rng(7)

a = np.array(Image.open(SRC).convert("RGBA")).astype(np.float32)
rgb, al = a[:, :, :3], a[:, :, 3]
H, W = al.shape
m = al > 10
r, g, b = rgb[:, :, 0], rgb[:, :, 1], rgb[:, :, 2]

# Preserve crown (warm gold, dilated) and the eye (a disk at its centre).
gold = (r >= g - 5) & (r > 175) & (g > 135) & (b < 120) & m
gold = np.array(Image.fromarray((gold * 255).astype("uint8"))
                .filter(ImageFilter.MaxFilter(7))) > 0
yy, xx = np.mgrid[0:H, 0:W]
eye = ((xx - 180) ** 2 + (yy - 237) ** 2) < 48 ** 2
preserve = gold | eye
body = m & ~preserve
green = body & (g > r + 4) & (g > b + 4)
cream = body & ~green


def noise(cell, seed):
    h, w = H // cell + 2, W // cell + 2
    grid = np.random.default_rng(seed).random((h, w)).astype(np.float32)
    up = Image.fromarray((grid * 255).astype("uint8")) \
        .resize((w * cell, h * cell), Image.BILINEAR)
    return np.asarray(up, np.float32)[:H, :W] / 255.0


# Velvety base: blur the body, but first flood the preserved regions with
# the mean body green so the blur can not pull gold or white into the skin.
work = rgb.copy()
work[preserve] = np.array([135, 179, 105], np.float32)
blur = np.asarray(Image.fromarray(work.astype("uint8"))
                  .filter(ImageFilter.GaussianBlur(6)), np.float32)
out = rgb.copy()
out[body] = blur[body]

# Dark-green oval dapples, biased to the upper back/flank (smaller y).
gy, gx = np.where(green & (yy < int(yy[green].mean())))
spot = np.zeros((H, W), np.float32)
for k in rng.choice(len(gx), 34, replace=False):
    cx, cy = gx[k], gy[k]
    rxx, ryy = rng.uniform(11, 24), rng.uniform(8, 17)
    e = ((xx - cx) / rxx) ** 2 + ((yy - cy) / ryy) ** 2
    s = np.clip(1.0 - e, 0.0, 1.0)
    spot = np.maximum(spot, s * s * (3 - 2 * s))
dark = np.array([74, 120, 54], np.float32)
amt = (0.55 * spot * green)[:, :, None]
out = out * (1 - amt) + dark * amt

# Fine pimple stipple: two octaves of small-feature noise split into
# bright (yellow-green) and dark (deep-green) speckle for a velvet read.
stip = 0.62 * noise(5, 11) + 0.38 * noise(8, 12)
hi = np.clip((stip - 0.60) / 0.18, 0, 1)
lo = np.clip((0.42 - stip) / 0.18, 0, 1)
warm = np.array([176, 198, 96], np.float32)
deep = np.array([92, 138, 66], np.float32)
fac = (green * 1.0 + cream * 0.35)
for c in range(3):
    out[:, :, c] += fac * (hi * (warm[c] - out[:, :, c]) * 0.32
                           + lo * (deep[c] - out[:, :, c]) * 0.24)

out = np.clip(out, 0, 255)
res = np.dstack([out, al]).astype("uint8")
Image.fromarray(res, "RGBA").save(OUT)
print("wrote", OUT, "spots 34, green px", int(green.sum()))
