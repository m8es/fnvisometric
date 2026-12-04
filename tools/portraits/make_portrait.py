# Builds a talking-head portrait set for the dialogue window from one still image.
#
#   python tools/portraits/make_portrait.py <image> <out_dir> --mouth X,Y,W --eyes X,Y,X,Y [--crop L,T,R,B]
#                                           [--width 720] [--preview <png_dir>] [--frames dir]
#
# <image>: the portrait on a plain white (or transparent) background. --mouth: centre of the
# lip seam (x, y) and the mouth width in source pixels. --eyes: the two eye centres. The white
# background is keyed out to alpha.
#
# Writes into <out_dir> (e.g. mod/Textures/FNVIsometric/portraits/Sunny_Smiles):
#   mouth0.dds .. mouth5.dds   0 rest/closed (M B P), 1 slightly open, 2 open, 3 wide open (aah),
#                              4 wide (ee, s, t), 5 round (oo, w)
#   eyes.dds                   eyes closed, drawn over the face for a blink (same size as the frames)
#   portrait.txt               frame size and the eye patch rectangle (for the plugin)
#
# The mouth shapes are placeholders made by warping the still (jaw drop, lips apart, mouth
# interior painted in). If drawn or generated stills of each mouth shape exist, pass --frames
# <dir> holding mouth0..5.png (and optionally eyes.png) at the source size instead: they are
# keyed, cropped and scaled the same way.
import argparse
import math
import os
import struct

import numpy as np
from PIL import Image


def write_dds(path, rgba):
    """Uncompressed A8R8G8B8 DDS, one level (the plugin draws it at about its own size)."""
    h, w = rgba.shape[:2]
    header = struct.pack('<4s', b'DDS ')
    header += struct.pack('<7I', 124, 0x1 | 0x2 | 0x4 | 0x8 | 0x1000, h, w, w * 4, 0, 1)
    header += b'\0' * 44
    header += struct.pack('<8I', 32, 0x41, 0, 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000)
    header += struct.pack('<5I', 0x1000, 0, 0, 0, 0)
    with open(path, 'wb') as f:
        f.write(header)
        f.write(np.clip(rgba + 0.5, 0, 255).astype(np.uint8)[..., [2, 1, 0, 3]].tobytes())


def key_white(img):
    """Alpha from distance to white, flood-filled from the borders so whites inside the figure
    (eye whites, highlights) stay opaque."""
    rgb = img[..., :3]
    if img.shape[2] == 4 and img[..., 3].min() < 250:
        return img[..., 3]
    whiteness = np.clip((rgb.min(-1) - 200) / 45.0, 0, 1) * np.clip(1 - (rgb.max(-1) - rgb.min(-1)) / 40.0, 0, 1)
    bg = whiteness > 0.5
    # flood fill from the border through background pixels
    h, w = bg.shape
    seen = np.zeros_like(bg)
    stack = [(y, x) for x in range(w) for y in (0, h - 1) if bg[y, x]] + \
            [(y, x) for y in range(h) for x in (0, w - 1) if bg[y, x]]
    for p in stack:
        seen[p] = True
    while stack:
        y, x = stack.pop()
        for ny, nx in ((y - 1, x), (y + 1, x), (y, x - 1), (y, x + 1)):
            if 0 <= ny < h and 0 <= nx < w and not seen[ny, nx] and bg[ny, nx]:
                seen[ny, nx] = True
                stack.append((ny, nx))
    alpha = np.where(seen, 1 - whiteness, 1.0)
    # soften the edge a touch
    a = alpha.copy()
    for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        a += np.roll(alpha, (dy, dx), (0, 1))
    alpha = np.minimum(alpha, a / 5 + 0.15)
    return np.clip(alpha, 0, 1) * 255


def unpremultiply_fringe(img, alpha):
    """Pull the white halo out of semi-transparent edge pixels."""
    a = (alpha / 255.0)[..., None]
    rgb = img[..., :3]
    out = np.where(a > 0.02, (rgb - 255 * (1 - a)) / np.maximum(a, 0.02), rgb)
    return np.clip(out, 0, 255)


def sample(img, sy, sx):
    """Bilinear sample img at float coords."""
    h, w = img.shape[:2]
    sy = np.clip(sy, 0, h - 1.001)
    sx = np.clip(sx, 0, w - 1.001)
    y0 = np.floor(sy).astype(int)
    x0 = np.floor(sx).astype(int)
    fy = (sy - y0)[..., None]
    fx = (sx - x0)[..., None]
    a = img[y0, x0]
    b = img[y0, x0 + 1]
    c = img[y0 + 1, x0]
    d = img[y0 + 1, x0 + 1]
    return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy


def mouth_frame(src, mx, my, mw, open_px, width_scale=1.0, round_amt=0.0):
    """Jaw drop below the lip seam, lips parted, mouth interior painted in between."""
    h, w = src.shape[:2]
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    half = mw * 0.5
    # horizontal profile of the opening: widest in the middle, closed at the corners
    u = (xx - mx) / (half * width_scale)
    prof = np.clip(1 - u * u, 0, 1) ** (0.6 + round_amt * 0.8)
    # the jaw (everything below the seam, across the lower face) moves down, fading out
    # towards the chin and beyond the cheeks
    jaw_w = mw * 1.25
    side = np.clip(1 - ((xx - mx) / jaw_w) ** 2, 0, 1)
    chin = my + mw * 1.35
    below = np.clip((chin + mw * 0.6 - yy) / (mw * 0.6), 0, 1)
    disp = open_px * side * np.where(yy >= my, below, 0)
    # lower lip follows the opening profile more than the jaw does
    lip_zone = np.clip(1 - (yy - my) / (mw * 0.32), 0, 1) * (yy >= my)
    disp = disp * (1 - lip_zone) + open_px * prof * lip_zone * 1.0 + disp * lip_zone * 0.0
    # width change (ee wider, oo narrower) around the mouth only
    near = np.clip(1 - np.abs(yy - my) / (mw * 0.45), 0, 1) * np.clip(1 - np.abs(xx - mx) / (mw * 0.9), 0, 1)
    sx = mx + (xx - mx) / (1 + (width_scale - 1) * near)
    sy = yy - disp
    out = sample(src, sy, sx)
    # mouth interior: between the seam and the displaced lower lip
    gap = open_px * prof
    t = (yy - my) / np.maximum(gap, 1e-3)
    inside = (yy >= my) & (t <= 1) & (prof > 0.02) & (gap > 0.8)
    dark = np.array([46, 20, 18], np.float32)
    teeth = np.array([214, 200, 182], np.float32)
    col = np.where((t < 0.28)[..., None] & (prof > 0.35)[..., None] & (open_px > 6),
                   teeth * (0.75 + 0.25 * prof)[..., None], dark * (0.6 + 0.4 * (1 - t))[..., None])
    edge = np.clip(np.minimum(t, 1 - t) * gap / 1.5, 0, 1)[..., None]
    base = out[..., :3]
    out[..., :3] = np.where(inside[..., None], base * (1 - edge) + col * edge, base)
    return out


def eyes_closed(src, eyes, mw):
    """Eyelids drawn down over both eyes: skin from just above each eye, darker lash line."""
    out = src.copy()
    h, w = src.shape[:2]
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    rx, ry = mw * 0.36, mw * 0.17
    for ex, ey in eyes:
        d = ((xx - ex) / rx) ** 2 + ((yy - ey) / ry) ** 2
        lid = d < 1
        # skin colour from the brow-lid area above the eye
        sy = yy - ry * 1.35
        skin = sample(src, sy, xx)
        shade = 0.82 + 0.18 * np.clip((ey - yy) / ry, -1, 1)
        lash = np.exp(-((yy - (ey + ry * 0.35 - 0.25 * ((xx - ex) / rx) ** 2 * ry)) / (ry * 0.14)) ** 2)
        c = skin[..., :3] * shade[..., None] * (1 - 0.55 * lash[..., None])
        soft = np.clip((1 - d) * 4, 0, 1)[..., None]
        out[..., :3] = np.where(lid[..., None], out[..., :3] * (1 - soft) + c * soft, out[..., :3])
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('image')
    ap.add_argument('out_dir')
    ap.add_argument('--mouth', required=True)
    ap.add_argument('--eyes', required=True)
    ap.add_argument('--crop')
    ap.add_argument('--width', type=int, default=720)
    ap.add_argument('--preview')
    ap.add_argument('--frames')
    a = ap.parse_args()
    mx, my, mw = [float(v) for v in a.mouth.split(',')]
    e = [float(v) for v in a.eyes.split(',')]
    eyes = [(e[0], e[1]), (e[2], e[3])]

    def load(path):
        im = np.asarray(Image.open(path).convert('RGBA')).astype(np.float32)
        alpha = key_white(im)
        im[..., :3] = unpremultiply_fringe(im, alpha)
        im[..., 3] = alpha
        return im

    src = load(a.image)
    frames = []
    if a.frames:
        for i in range(6):
            frames.append(load(os.path.join(a.frames, f'mouth{i}.png')))
        ep = os.path.join(a.frames, 'eyes.png')
        blink = load(ep) if os.path.exists(ep) else eyes_closed(src, eyes, mw)
    else:
        specs = [(0, 1.0, 0), (mw * 0.06, 1.0, 0), (mw * 0.13, 1.0, 0), (mw * 0.22, 1.02, 0),
                 (mw * 0.07, 1.12, 0), (mw * 0.12, 0.8, 1)]
        for open_px, ws, ra in specs:
            frames.append(src.copy() if open_px == 0 else mouth_frame(src, mx, my, mw, open_px, ws, ra))
        blink = eyes_closed(src, eyes, mw)

    if a.crop:
        l, t, r, b = [int(v) for v in a.crop.split(',')]
    else:
        ys, xs = np.nonzero(src[..., 3] > 8)
        l, t, r, b = xs.min(), ys.min(), xs.max() + 1, ys.max() + 1
    scale = a.width / float(r - l)
    size = (a.width, int(round((b - t) * scale)))

    def finish(im):
        pil = Image.fromarray(np.clip(im, 0, 255).astype(np.uint8), 'RGBA').crop((l, t, r, b))
        return np.asarray(pil.resize(size, Image.LANCZOS)).astype(np.float32)

    os.makedirs(a.out_dir, exist_ok=True)
    out = [finish(f) for f in frames]
    for i, f in enumerate(out):
        write_dds(os.path.join(a.out_dir, f'mouth{i}.dds'), f)
    # eye patch: only the eye band, as a full-size layer (transparent elsewhere)
    bl = finish(blink)
    band = np.zeros(bl.shape[:2], np.float32)
    for ex, ey in eyes:
        cx, cy = (ex - l) * scale, (ey - t) * scale
        rx, ry = mw * 0.42 * scale, mw * 0.24 * scale
        yy, xx = np.mgrid[0:size[1], 0:size[0]].astype(np.float32)
        band = np.maximum(band, np.clip((1 - ((xx - cx) / rx) ** 2 - ((yy - cy) / ry) ** 2) * 3, 0, 1))
    bl[..., 3] = bl[..., 3] * band
    write_dds(os.path.join(a.out_dir, 'eyes.dds'), bl)
    with open(os.path.join(a.out_dir, 'portrait.txt'), 'w') as f:
        f.write(f'size {size[0]} {size[1]}\n')
        f.write('# frames: mouth0 rest/closed, 1 slightly open, 2 open, 3 wide open, 4 wide (ee), 5 round (oo); eyes = blink layer\n')
    if a.preview:
        os.makedirs(a.preview, exist_ok=True)
        names = ['rest', 'slight', 'open', 'aah', 'ee', 'oo']
        for i, f in enumerate(out):
            Image.fromarray(f.astype(np.uint8), 'RGBA').save(os.path.join(a.preview, f'{i}_{names[i]}.png'))
        Image.fromarray(bl.astype(np.uint8), 'RGBA').save(os.path.join(a.preview, 'eyes.png'))
    print('wrote', len(out), 'mouth frames + eyes at', size)


if __name__ == '__main__':
    main()
