import sys, numpy as np
from PIL import Image, ImageDraw
w = sys.argv[1]
N = 93
def load(i):
    return np.asarray(Image.open(f"{w}/frames/f{i:03d}.png").convert("RGB")).astype(np.float32)
def ncc_align(base, img, box, rng=30):
    """Integer shift (dy, dx) so that img[y+dy, x+dx] matches base[y, x] inside box."""
    y0, y1, x0, x1 = box
    b = base[y0:y1, x0:x1].mean(-1); b = (b - b.mean()) / (b.std() + 1e-6)
    g = img.mean(-1)
    best = (-9, 0, 0)
    for dy in range(-rng, rng + 1):
        for dx in range(-rng, rng + 1):
            if y0 + dy < 0 or x0 + dx < 0 or y1 + dy > g.shape[0] or x1 + dx > g.shape[1]:
                continue
            p = g[y0 + dy:y1 + dy, x0 + dx:x1 + dx]
            s = ((p - p.mean()) / (p.std() + 1e-6) * b).mean()
            if s > best[0]:
                best = (s, dy, dx)
    return best
if __name__ == "__main__":
    base = load(1)
    NOSE = (225, 295, 225, 330)      # nose + upper beard edge, rides with the mouth
    BROW = (165, 235, 185, 365)      # brows/eyes
    res = []
    for i in range(1, N + 1):
        a = load(i)
        sm, my, mx = ncc_align(base, a, NOSE)
        se, ey, ex = ncc_align(base, a, BROW)
        res.append((i, my, mx, sm, ey, ex, se))
        print("%3d mouth shift %3d %3d (%.2f)  eye shift %3d %3d (%.2f)" % res[-1])
    np.save(f"{w}/align.npy", np.array(res))
    # crop sheets
    cw, ch = 130, 80
    sheet = Image.new("RGB", (cw * 10, (ch + 14) * 10), (0, 0, 0))
    esheet = Image.new("RGB", (190 * 6, (50 + 14) * 16), (0, 0, 0))
    d = ImageDraw.Draw(sheet); de = ImageDraw.Draw(esheet)
    for k, (i, my, mx, sm, ey, ex, se) in enumerate(res):
        im = Image.open(f"{w}/frames/f{i:03d}.png").convert("RGB")
        c = im.crop((210 + mx, 280 + my, 340 + mx, 360 + my))
        x, y = (k % 10) * cw, (k // 10) * (ch + 14)
        sheet.paste(c, (x, y + 14)); d.text((x + 2, y), str(i), fill=(255, 255, 0))
        e = im.crop((180 + ex, 185 + ey, 370 + ex, 235 + ey))
        x, y = (k % 6) * 190, (k // 6) * 64
        esheet.paste(e, (x, y + 14)); de.text((x + 2, y), str(i), fill=(255, 255, 0))
    sheet.save(f"{w}/mouths.png"); esheet.save(f"{w}/eyes_all.png")
