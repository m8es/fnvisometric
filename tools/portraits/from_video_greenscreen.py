# Builds a talking-head portrait set from a green-screen clip of the character talking.
#
#   1. ffmpeg -i clip.mp4 -vf fps=24 <work>/frames/f%03d.png
#   2. python align_frames.py <work>          (writes <work>/align.npy and <work>/al/aNNN.png)
#   3. look at the aligned mouth crops, pick frames, then:
#      python from_video_greenscreen.py <work> <out_dir> --picks 1,83,29,23,53,137 \
#             --mouth 475,498,100,62 --eyes 392,300,555,298 [--blink N]
#
# Every frame is lined up on the base frame (picks[0]), so only the mouth area changes between
# mouth0..5. If the clip has no blink, the eyelids are painted (make_portrait.eyes_closed).
import argparse, os, sys
import numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_portrait as mp


def key_green(rgb):
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    greenness = g - np.maximum(r, b)
    alpha = 1 - np.clip((greenness - 12) / 38.0, 0, 1)
    # keep only the biggest opaque blob's surroundings: drop stray specks
    return alpha


def despill(rgb):
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    out = rgb.copy()
    out[..., 1] = np.minimum(g, np.maximum(r, b) * 0.98 + 2)
    return out


def paint_lids(src, eyes, rx, ry):
    """Closed eyelids: each eye ellipse filled with the skin tone of the ring around it, a little skin
    texture borrowed from the forehead, shading toward the lash line, and a soft dark lash curve."""
    out = src.copy()
    H, W = src.shape[:2]
    yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
    for ex, ey in eyes:
        d = ((xx - ex) / rx) ** 2 + ((yy - ey) / ry) ** 2
        ring = (d > 1.6) & (d < 2.6) & (src.mean(-1) > np.percentile(src.mean(-1)[(d > 1.6) & (d < 2.6)], 35))
        tone = src[ring].mean(0)
        # forehead texture (high-pass), taken from well above the brow
        fy, fx = int(ey - ry * 5.5), int(ex)
        patch = src[fy - int(ry * 1.6):fy + int(ry * 1.6), fx - int(rx * 1.3):fx + int(rx * 1.3)]
        pm = patch.mean((0, 1))
        tex = np.zeros_like(src)
        y0, x0 = int(ey - ry * 1.6), int(ex - rx * 1.3)
        tex[y0:y0 + patch.shape[0], x0:x0 + patch.shape[1]] = (patch - pm) * 0.6
        t = np.clip((yy - (ey - ry)) / (2 * ry), 0, 1)        # 0 at top of lid, 1 at bottom
        shade = 1.04 - 0.16 * t
        lash_y = ey + ry * 0.45 - ((xx - ex) / rx) ** 2 * ry * 0.25
        lash = np.exp(-((yy - lash_y) / 1.8) ** 2) * np.clip(1 - ((xx - ex) / rx) ** 2, 0, 1)
        crease_y = ey - ry * 0.55 + ((xx - ex) / rx) ** 2 * ry * 0.2
        crease = np.exp(-((yy - crease_y) / 2.2) ** 2) * np.clip(1 - ((xx - ex) / (rx * 0.9)) ** 2, 0, 1)
        c = (tone * shade[..., None] + tex) * (1 - 0.6 * lash[..., None]) * (1 - 0.12 * crease[..., None])
        soft = np.clip((1 - d) * 3, 0, 1)[..., None]
        out = out * (1 - soft) + c * soft
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('work'); ap.add_argument('out_dir')
    ap.add_argument('--picks', required=True)
    ap.add_argument('--mouth', required=True, help='cx,cy,rx,ry of the mouth ellipse in base-frame pixels')
    ap.add_argument('--eyes', required=True)
    ap.add_argument('--blink', type=int, default=0)
    ap.add_argument('--lid', type=float, default=0.75, help='painted eyelid size relative to the eye spacing')
    ap.add_argument('--lidsize', default='', help='rx,ry: paint flat eyelids of this size instead')
    ap.add_argument('--base', type=int, default=0, help='frame for everything outside the mouth (default: picks[0])')
    ap.add_argument('--width', type=int, default=720)
    ap.add_argument('--preview')
    a = ap.parse_args()
    picks = [int(x) for x in a.picks.split(',')]
    cx, cy, rx, ry = [float(x) for x in a.mouth.split(',')]
    e = [float(x) for x in a.eyes.split(',')]
    eyes = [(e[0], e[1]), (e[2], e[3])]
    load = lambda i: np.asarray(Image.open(os.path.join(a.work, 'al', 'a%03d.png' % i)).convert('RGB')).astype(np.float32)
    base = load(a.base or picks[0])
    H, W = base.shape[:2]
    yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
    d = ((xx - cx) / rx) ** 2 + ((yy - cy) / ry) ** 2
    mm = np.clip((1 - d) / 0.35, 0, 1)[..., None]
    frames = []
    for i in picks:
        f = load(i)
        # match the patch's overall colour to the base so the seam doesn't show
        ring = (d > 0.75) & (d < 1.3)
        f = f * (base[ring].mean(0) / np.maximum(f[ring].mean(0), 1))
        frames.append(base * (1 - mm) + f * mm)
    alpha = key_green(base)
    # flood: anything fully green connected to the border is background; soften edge
    a2 = alpha.copy()
    for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        a2 = np.minimum(a2, np.roll(alpha, (dy, dx), (0, 1)))
    s = a2.copy()
    for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        s += np.roll(a2, (dy, dx), (0, 1))
    alpha = np.clip(s / 5, 0, 1) * 255
    if a.lidsize:
        lrx, lry = [float(v) for v in a.lidsize.split(',')]
        bl = paint_lids(base, eyes, lrx, lry)
    elif a.blink:
        bl = load(a.blink)
    else:
        mw = abs(e[2] - e[0]) * a.lid
        bl = mp.eyes_closed(base, eyes, mw)
    em = np.zeros((H, W), np.float32)
    mw = abs(e[2] - e[0])
    for ex, ey in eyes:
        dd = ((xx - ex) / (mw * 0.4)) ** 2 + ((yy - ey) / (mw * 0.22)) ** 2
        em = np.maximum(em, np.clip((1 - dd) / 0.3, 0, 1))
    ys, xs = np.nonzero(alpha > 8)
    l, t, r, b = xs.min(), ys.min(), xs.max() + 1, ys.max() + 1
    sc = a.width / (r - l); size = (a.width, int(round((b - t) * sc)))

    def fin(im, al):
        rgba = np.concatenate([despill(im), al[..., None]], -1)
        pil = Image.fromarray(np.clip(rgba, 0, 255).astype(np.uint8), 'RGBA').crop((l, t, r, b)).resize(size, Image.LANCZOS)
        return np.asarray(pil).astype(np.float32)
    os.makedirs(a.out_dir, exist_ok=True)
    outs = []
    for k, f in enumerate(frames):
        o = fin(f, alpha); mp.write_dds(os.path.join(a.out_dir, 'mouth%d.dds' % k), o); outs.append(o)
    eb = fin(bl, alpha * em); mp.write_dds(os.path.join(a.out_dir, 'eyes.dds'), eb)
    open(os.path.join(a.out_dir, 'portrait.txt'), 'w').write(
        'size %d %d\n# frames: mouth0 rest/closed, 1 slightly open, 2 open, 3 wide open, 4 wide (ee), 5 round (oo); eyes = blink layer\n' % size)
    if a.preview:
        os.makedirs(a.preview, exist_ok=True)
        ims = [Image.fromarray(o.astype(np.uint8), 'RGBA') for o in outs]
        b0 = ims[0].copy(); b0.alpha_composite(Image.fromarray(eb.astype(np.uint8), 'RGBA')); ims.append(b0)
        hw, hh = size[0] // 2, size[1] // 2
        sheet = Image.new('RGB', (hw * 4, hh * 2), (40, 34, 30))
        for k, im in enumerate(ims):
            im = im.resize((hw, hh)); sheet.paste(im, ((k % 4) * hw, (k // 4) * hh), im)
        sheet.save(os.path.join(a.preview, 'sheet.png'))
    print('size', size)


if __name__ == '__main__':
    main()
