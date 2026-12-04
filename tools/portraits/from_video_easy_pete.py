import sys, os, numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_portrait as mp
w, od = sys.argv[1], sys.argv[2]
al = {int(r[0]): r for r in np.load(f"{w}/align.npy")}
H = W = 544
yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
def load(i):
    return np.asarray(Image.open(f"{w}/frames/f{i:03d}.png").convert("RGB")).astype(np.float32)
def shifted(i, dy, dx):
    a = load(i)
    return np.roll(a, (-int(dy), -int(dx)), (0, 1))
def ell(cx, cy, rx, ry, soft=0.35):
    d = ((xx - cx) / rx) ** 2 + ((yy - cy) / ry) ** 2
    return np.clip((1 - d) / soft, 0, 1)[..., None]
BASE = 1
base = load(BASE)
mouthmask = ell(275, 322, 92, 62)
picks = [1, 4, 6, 7, 80, 72]          # rest, slight, open, aah, ee, oo
frames = []
for i in picks:
    r = al[i]
    frames.append(base * (1 - mouthmask) + shifted(i, r[1], r[2]) * mouthmask)
BLINK = int(sys.argv[3]) if len(sys.argv) > 3 else 8
r = al[BLINK]
eyemask = np.maximum(ell(226, 212, 46, 24), ell(325, 211, 46, 24))
blink = base * (1 - eyemask) + shifted(BLINK, r[4], r[5]) * eyemask
# green key from the base frame (same alpha for every layer: only the face changes)
R, G, B = base[..., 0], base[..., 1], base[..., 2]
spill = G - np.maximum(R, B)
alpha = 1 - np.clip((spill - 18) / 40.0, 0, 1)
# slight erode + soften so the green edge line goes
er = alpha.copy()
for d in ((1, 0), (-1, 0), (0, 1), (0, -1)):
    er = np.minimum(er, np.roll(alpha, d, (0, 1)))
soft = er.copy()
for d in ((1, 0), (-1, 0), (0, 1), (0, -1)):
    soft += np.roll(er, d, (0, 1))
alpha = np.clip(soft / 5, 0, 1)
# fade the cut-off shoulders at the bottom, like the other sets
alpha = alpha * np.clip((H - 1 - yy) / 40.0, 0, 1) * np.clip(yy / 6.0, 0, 1)   # crown is cut by the clip frame
def despill(im):
    o = im.copy()
    m = np.maximum(o[..., 0], o[..., 2])
    o[..., 1] = np.minimum(o[..., 1], m + 4)
    return o
size = (720, 720)
def fin(im, a):
    rgba = np.concatenate([despill(im), (a * 255)[..., None]], -1)
    return np.asarray(Image.fromarray(np.clip(rgba + 0.5, 0, 255).astype(np.uint8), "RGBA").resize(size, Image.LANCZOS)).astype(np.float32)
os.makedirs(od, exist_ok=True)
prev = os.path.join(w, "prev"); os.makedirs(prev, exist_ok=True)
names = ["rest", "slight", "open", "aah", "ee", "oo"]
outs = []
for k, f in enumerate(frames):
    o = fin(f, alpha); mp.write_dds(f"{od}/mouth{k}.dds", o); outs.append(o)
    Image.fromarray(o.astype(np.uint8), "RGBA").save(f"{prev}/{k}_{names[k]}.png")
eb = fin(blink, alpha * eyemask[..., 0]); mp.write_dds(f"{od}/eyes.dds", eb)
Image.fromarray(eb.astype(np.uint8), "RGBA").save(f"{prev}/eyes.png")
open(f"{od}/portrait.txt", "w", newline="\r\n").write(
    f"size {size[0]} {size[1]}\n# frames: mouth0 rest/closed, 1 slightly open, 2 open, 3 wide open, 4 wide (ee), 5 round (oo); eyes = blink layer\n")
# preview sheet on the dialogue-window brown
ims = [Image.open(f"{prev}/{k}_{names[k]}.png") for k in range(6)]
b0 = ims[0].copy(); b0.alpha_composite(Image.open(f"{prev}/eyes.png")); ims.append(b0)
hw = 360
sheet = Image.new("RGB", (hw * 4, hw * 2), (40, 34, 30))
for k, im in enumerate(ims):
    sheet.paste(im.resize((hw, hw)), ((k % 4) * hw, (k // 4) * hw), im.resize((hw, hw)))
sheet.save(f"{w}/sheet.png")
# close-ups: mouths and edges at full size
crop = Image.new("RGB", (6 * 300, 220), (40, 34, 30))
for k, im in enumerate(ims[:6]):
    c = im.crop((215, 330, 515, 550)); crop.paste(c, (k * 300, 0), c)
crop.save(f"{w}/mouth_closeups.png")
edge = Image.new("RGB", (720, 720), (40, 34, 30)); edge.paste(ims[0], (0, 0), ims[0]); edge.save(f"{w}/edge_full.png")
print("done", size)

