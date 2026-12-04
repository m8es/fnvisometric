# Generates FO1/2-inspired ground textures for the Goodsprings tutorial build (all new art,
# procedurally painted: no Fallout 1/2 art and no vanilla New Vegas pixels are used).
#
# The look we are after (Jeremy's references, 2026-12-04): hand-painted, slightly chunky desert
# ground in warm greys and tans; pebbles and rocks with a dark outline, a bright top-left rim and
# a soft shadow to the lower right; cracked asphalt plates with sand in the seams; sparse dry
# tufts. Every texture tiles (all noise and shapes wrap around the edges).
#
# Writes uncompressed 32-bit DDS files with a full mip chain (the game reads them as is), plus a
# PNG preview of each diffuse map. Normal maps are derived from the painted height field
# (alpha = specular, kept low: dry ground).
#
#   python tools/texgen/fo_ground.py <out_dir> [--preview <png_dir>] [--only name,name]
#
# Output layout matches the game's texture paths, e.g.
#   <out_dir>/textures/landscape/dirtwasteland01.dds (+ _n.dds)
#   <out_dir>/textures/landscape/roads/roadwasteland01.dds (+ _n.dds)
import argparse
import math
import os
import struct

import numpy as np
from PIL import Image

# ---------------------------------------------------------------- noise helpers (all tileable)

def rng(seed):
    return np.random.default_rng(seed)


def periodic_noise(size, cells, seed, octaves=5, persistence=0.55):
    """Tileable fractal value noise in 0..1 (cells = lattice cells across the tile at octave 0)."""
    r = rng(seed)
    out = np.zeros((size, size), np.float32)
    amp, total = 1.0, 0.0
    for o in range(octaves):
        n = cells * (2 ** o)
        if n > size:
            break
        grid = r.random((n, n)).astype(np.float32)
        coords = np.arange(size, dtype=np.float32) * n / size
        i0 = np.floor(coords).astype(int)
        f = coords - i0
        f = f * f * (3 - 2 * f)
        i1 = (i0 + 1) % n
        i0 = i0 % n
        a = grid[np.ix_(i0, i0)]
        b = grid[np.ix_(i0, i1)]
        c = grid[np.ix_(i1, i0)]
        d = grid[np.ix_(i1, i1)]
        fy = f[:, None]
        fx = f[None, :]
        layer = (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy
        out += layer * amp
        total += amp
        amp *= persistence
    return out / total


def blur(a, radius):
    """Wrap-around box blur, applied twice (close to a gaussian)."""
    if radius < 1:
        return a
    for _ in range(2):
        acc = np.zeros_like(a)
        for d in range(-radius, radius + 1):
            acc += np.roll(a, d, axis=0)
        a = acc / (2 * radius + 1)
        acc = np.zeros_like(a)
        for d in range(-radius, radius + 1):
            acc += np.roll(a, d, axis=1)
        a = acc / (2 * radius + 1)
    return a


def voronoi(size, count, seed, jitter=1.0):
    """Tileable Voronoi: returns (distance to nearest, distance to second nearest, cell id)."""
    r = rng(seed)
    pts = r.random((count, 2)).astype(np.float32) * size
    yy, xx = np.mgrid[0:size, 0:size].astype(np.float32)
    d1 = np.full((size, size), 1e9, np.float32)
    d2 = np.full((size, size), 1e9, np.float32)
    idx = np.zeros((size, size), np.int32)
    for k, (py, px) in enumerate(pts):
        dy = np.abs(yy - py)
        dy = np.minimum(dy, size - dy)
        dx = np.abs(xx - px)
        dx = np.minimum(dx, size - dx)
        d = np.sqrt(dx * dx + dy * dy)
        closer = d < d1
        d2 = np.where(closer, d1, np.minimum(d2, d))
        idx = np.where(closer, k, idx)
        d1 = np.where(closer, d, d1)
    return d1, d2, idx


def warp(a, amount, seed, cells=6):
    """Domain-warp an array with tileable noise (wobbly, hand-drawn edges)."""
    size = a.shape[0]
    wx = (periodic_noise(size, cells, seed, 3) - 0.5) * 2 * amount
    wy = (periodic_noise(size, cells, seed + 1, 3) - 0.5) * 2 * amount
    yy, xx = np.mgrid[0:size, 0:size]
    sy = (yy + wy).astype(int) % size
    sx = (xx + wx).astype(int) % size
    return a[sy, sx]


# ---------------------------------------------------------------- painting

def lerp(a, b, t):
    return a + (b - a) * t


def rgb(*c):
    return np.array(c, np.float32) / 255.0


def ramp(t, stops):
    """Map 0..1 to a colour ramp: stops = [(t, rgb), ...]."""
    t = np.clip(t, 0, 1)[..., None]
    out = np.zeros(t.shape[:-1] + (3,), np.float32)
    for (t0, c0), (t1, c1) in zip(stops[:-1], stops[1:]):
        m = (t >= t0) & (t <= t1)
        f = (t - t0) / max(t1 - t0, 1e-6)
        out = np.where(m, c0 + (c1 - c0) * f, out)
    return out


def stamp_stones(size, count, rmin, rmax, seed, palette, img, height, elong=0.35, outline=0.55):
    """Paint lit pebbles/rocks with a dark outline, top-left highlight and lower-right shadow."""
    r = rng(seed)
    yy, xx = np.mgrid[0:size, 0:size].astype(np.float32)
    shadow = np.zeros((size, size), np.float32)
    for _ in range(count):
        cy, cx = r.random(2) * size
        rad = r.uniform(rmin, rmax)
        ang = r.uniform(0, math.pi)
        e = 1.0 + r.uniform(0, elong)
        col = palette[r.integers(len(palette))] * r.uniform(0.85, 1.12)
        x0, x1 = int(cx - rad * 2.5), int(cx + rad * 2.5) + 1
        y0, y1 = int(cy - rad * 2.5), int(cy + rad * 2.5) + 1
        ys = np.arange(y0, y1) % size
        xs = np.arange(x0, x1) % size
        ly = (np.arange(y0, y1) - cy)[:, None]
        lx = (np.arange(x0, x1) - cx)[None, :]
        ca, sa = math.cos(ang), math.sin(ang)
        u = (lx * ca + ly * sa) / (rad * e)
        v = (-lx * sa + ly * ca) / rad
        lumpy = 1.0 + 0.18 * np.sin(np.arctan2(v, u) * r.integers(3, 6) + r.uniform(0, 6))
        d = np.sqrt(u * u + v * v) / lumpy
        inside = d < 1.0
        if not inside.any():
            continue
        # dome height, lit from the top-left (light dir -1,-1)
        h = np.sqrt(np.clip(1 - d * d, 0, 1))
        light = np.clip(0.55 + 0.6 * (-(lx + ly) / (rad * 2.0)) * (1 - d) + 0.35 * h, 0.25, 1.35)
        sub_img = img[np.ix_(ys, xs)]
        sub_h = height[np.ix_(ys, xs)]
        # soft drop shadow offset down-right
        sd = np.sqrt(((lx - rad * 0.45) / (rad * e)) ** 2 + ((ly - rad * 0.45) / rad) ** 2)
        sh = np.clip(1.25 - sd, 0, 1) * 0.55
        shadow[np.ix_(ys, xs)] = np.maximum(shadow[np.ix_(ys, xs)], sh * (~inside))
        rim = np.clip((d - 0.78) / 0.22, 0, 1) * inside
        stone = col[None, None, :] * light[..., None]
        stone = stone * (1 - rim[..., None] * outline)
        sub_img[inside] = stone[inside]
        sub_h[inside] = np.maximum(sub_h[inside], 0.4 + 0.6 * h[inside] * (rad / rmax))
        img[np.ix_(ys, xs)] = sub_img
        height[np.ix_(ys, xs)] = sub_h
    img *= (1 - shadow[..., None])


def stamp_tufts(size, count, seed, img, height, colors):
    """Dry grass tufts: a dark soft shadow, then 2 px blades fanning up and out, lit at the tips."""
    r = rng(seed)
    yy, xx = np.mgrid[-14:15, -14:15].astype(np.float32)
    for _ in range(count):
        cy, cx = r.random(2) * size
        ys = (np.arange(-14, 15) + int(cy)) % size
        xs = (np.arange(-14, 15) + int(cx)) % size
        sh = np.clip(1 - ((xx - 3) ** 2 + ((yy - 2) * 1.6) ** 2) / 90.0, 0, 1) * 0.45
        sub = img[np.ix_(ys, xs)]
        sub *= (1 - sh[..., None])
        img[np.ix_(ys, xs)] = sub
        blades = r.integers(10, 22)
        for _ in range(blades):
            ang = r.uniform(-math.pi * 0.95, -math.pi * 0.05)   # mostly upward on the texture
            ln = r.uniform(6, 14)
            col = colors[r.integers(len(colors))] * r.uniform(0.8, 1.2)
            for s_ in np.linspace(0, 1, int(ln * 2.5)):
                y = int(cy + math.sin(ang) * ln * s_) % size
                x = int(cx + math.cos(ang) * ln * s_) % size
                c = col * (0.55 + 0.6 * s_)
                img[y, x] = c
                img[y, (x + 1) % size] = c * 0.85
                height[y, x] = max(height[y, x], 0.5 * s_)


def cracks(size, count, width, seed, warp_amt=12, patchy=0.45):
    """Network of crack lines (0..1 strength) from warped Voronoi edges, wobbly and broken up
    so they read as hand-drawn fissures in patches rather than a tiled floor."""
    d1, d2, _ = voronoi(size, count, seed)
    edge = np.clip(1 - (d2 - d1) / width, 0, 1)
    edge = warp(edge, warp_amt, seed + 7, cells=5)
    edge = warp(edge, warp_amt * 0.35, seed + 8, cells=24)
    if patchy:
        mask = np.clip((periodic_noise(size, 4, seed + 9, 4) - patchy) * 5, 0, 1)
        breaks = periodic_noise(size, 48, seed + 10, 2) > 0.35
        edge = edge * mask * breaks
    return edge


def grain(img, amount, seed):
    """Fine per-pixel grain, like dithered 8-bit art."""
    n = rng(seed).random(img.shape[:2]).astype(np.float32) - 0.5
    return img * (1 + n[..., None] * amount)


def posterize(img, levels):
    """Soft colour quantisation with a little ordered dither (the 256-colour look)."""
    bayer = np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]], np.float32) / 16 - 0.47
    h, w = img.shape[:2]
    d = np.tile(bayer, (h // 4 + 1, w // 4 + 1))[:h, :w][..., None]
    return np.floor(np.clip(img, 0, 1) * (levels - 1) + 0.5 + d * 0.6) / (levels - 1)


# ---------------------------------------------------------------- the textures

DIRT = [(0.0, rgb(78, 68, 56)), (0.3, rgb(110, 97, 78)), (0.6, rgb(136, 122, 99)), (1.0, rgb(162, 148, 120))]
DIRT_GREY = [(0.0, rgb(84, 78, 68)), (0.4, rgb(118, 108, 92)), (0.7, rgb(140, 129, 110)), (1.0, rgb(164, 152, 130))]
STONES = [rgb(150, 140, 122), rgb(128, 116, 98), rgb(170, 158, 136), rgb(112, 104, 94), rgb(140, 120, 96)]
STONES_GREY = [rgb(138, 134, 126), rgb(112, 108, 102), rgb(160, 154, 142), rgb(96, 92, 88)]
MUD = [(0.0, rgb(70, 62, 54)), (0.4, rgb(98, 88, 76)), (0.7, rgb(120, 110, 96)), (1.0, rgb(142, 132, 116))]
TUFTS = [rgb(150, 128, 78), rgb(118, 102, 62), rgb(170, 148, 96), rgb(128, 118, 74)]


def ground(size, seed, ramp_stops, mottling=4, stones=(0, 0, 0), stone_pal=STONES, tufts=0,
           crack=(0, 0), levels=40):
    base = periodic_noise(size, mottling, seed, 6)
    detail = periodic_noise(size, mottling * 8, seed + 3, 3)
    grit = periodic_noise(size, 96, seed + 4, 2)
    # keep the big blobs weak: they read as an obvious repeat across open ground
    t = base * 0.45 + detail * 0.32 + grit * 0.23
    t = (t - t.min()) / (t.max() - t.min() + 1e-6)
    img = ramp(t, ramp_stops)
    patches = periodic_noise(size, 2, seed + 5, 3)
    img *= (0.93 + 0.14 * patches)[..., None]
    img = lerp(img, img.mean(-1, keepdims=True), 0.18 * (1 - patches)[..., None])
    height = t * 0.25
    if crack[0]:
        c = cracks(size, crack[0], crack[1], seed + 11)
        img *= (1 - c[..., None] * 0.55)
        # light edge on the upper-left side of each crack
        lit = np.clip(np.roll(c, 1, 0) + np.roll(c, 1, 1) - c * 2, 0, 1)
        img *= (1 + lit[..., None] * 0.18)
        height -= c * 0.3
    count, rmin, rmax = stones
    count = int(count * 1.4)
    if count:
        # small gravel first, then the bigger stones on top
        stamp_stones(size, count * 3, rmin * 0.35, rmin * 0.8, seed + 21, stone_pal, img, height, outline=0.45)
        stamp_stones(size, count, rmin, rmax, seed + 22, stone_pal, img, height)
    if tufts:
        stamp_tufts(size, tufts, seed + 31, img, height, TUFTS)
    img = grain(img, 0.10, seed + 41)
    img = posterize(img, levels)
    return np.clip(img, 0, 1), np.clip(height, 0, 1)


def asphalt(size, seed, sand=0.35, plates=48, levels=40):
    base = periodic_noise(size, 6, seed, 6)
    img = ramp(base, [(0.0, rgb(52, 50, 48)), (0.5, rgb(74, 71, 66)), (1.0, rgb(96, 92, 84))])
    height = np.full((size, size), 0.5, np.float32)
    d1, d2, idx = voronoi(size, plates, seed + 5)
    edge = np.clip(1 - (d2 - d1) / 2.5, 0, 1)
    edge = warp(edge, 9, seed + 6, cells=5)
    edge = warp(edge, 3, seed + 16, cells=28)
    edge = edge * np.clip((periodic_noise(size, 4, seed + 19, 4) - 0.3) * 4, 0, 1)
    edge = np.maximum(edge, cracks(size, plates * 3, 1.6, seed + 27, patchy=0.5) * 0.9)
    # each plate slightly different in tone, some sunk/raised
    tone = rng(seed + 9).uniform(0.88, 1.1, plates).astype(np.float32)
    img *= warp(tone[idx], 9, seed + 6, cells=5)[..., None]
    # sand and dirt drifting into the cracks and over low spots
    drift = np.clip((periodic_noise(size, 3, seed + 13, 5) - (1 - sand)) * 3, 0, 1)
    sandcol = ramp(periodic_noise(size, 16, seed + 14, 3), DIRT)
    seam = np.clip(blur(edge, 2) * 1.6, 0, 1)
    img = lerp(img, sandcol, np.maximum(seam * 0.75, drift * 0.85)[..., None])
    img *= (1 - edge[..., None] * 0.6)
    height -= edge * 0.4
    # patches of newer, darker tar
    patch = np.clip((periodic_noise(size, 5, seed + 17, 4) - 0.68) * 8, 0, 1)
    img = lerp(img, img * 0.7, patch[..., None])
    stamp_stones(size, 60, 1.5, 4, seed + 23, STONES_GREY, img, height, outline=0.4)
    # aggregate: light and dark specks in the tar
    r = rng(seed + 29).random((size, size)).astype(np.float32)
    img = np.where((r > 0.985)[..., None], img * 1.45, np.where((r < 0.02)[..., None], img * 0.6, img))
    img = grain(img, 0.12, seed + 41)
    img = posterize(img, levels)
    return np.clip(img, 0, 1), np.clip(height, 0, 1)


def road_atlas(size, seed):
    """New road atlas on the vanilla road meshes' layout (columns, in 512ths of the width):
    0-256 lane asphalt, 256-290 road edge, 290-300 white edge line, 314-330 yellow centre line,
    336-382 concrete kerb strip (top 360/512) and cracked shoulder below, 382-512 broken edge:
    rubble on top, crumbling plates below; two reflector pads near x 340-380, y 365-490."""
    s = size / 512.0
    lane, hl = asphalt(size, seed, sand=0.25, plates=70)
    img = lane.copy()
    height = hl.copy()
    yy, xx = np.mgrid[0:size, 0:size].astype(np.float32) / s

    def band(x0, x1):
        return ((xx >= x0) & (xx < x1))[..., None]

    # road edge: worn, darker, sand along it
    edge_img, _ = asphalt(size, seed + 100, sand=0.55, plates=90)
    img = np.where(band(256, 290), edge_img * 0.85, img)
    wobble = (periodic_noise(size, 24, seed + 3, 3) - 0.5) * 3
    flake = periodic_noise(size, 40, seed + 4, 3)
    # painted lines: faded, flaking
    white = ((xx >= 291 + wobble) & (xx < 299 + wobble) & (flake > 0.38))[..., None]
    # (painted lines left out: the vanilla road meshes map slabs to different parts of the
    # atlas, so lines land along slab borders and never line up; plain cracked asphalt reads better)
    img = np.where(white, lerp(img, edge_img * 0.85, 0.9), img)
    yellow = ((xx >= 315 + wobble) & (xx < 329 + wobble) & (flake > 0.33))[..., None]
    img = np.where(yellow, lerp(img, edge_img * 0.85, 0.9), img)
    img = np.where(band(300, 314) | band(330, 336), edge_img * 0.7, img)
    # kerb strip: pale concrete with joints
    conc, hc = ground(size, seed + 200, [(0, rgb(120, 116, 106)), (0.6, rgb(150, 146, 134)), (1, rgb(172, 166, 152))],
                      mottling=8, crack=(30, 2.0))
    joints = (np.abs(((yy % 64) - 32)) > 30.5)[..., None]
    conc = np.where(joints, conc * 0.55, conc)
    kerb = band(336, 382) & (yy < 360)[..., None]
    img = np.where(kerb, conc, img)
    img = np.where(band(336, 382) & (yy >= 360)[..., None], edge_img * 0.6, img)
    # reflector pads
    for cy in (395, 465):
        pad = (((xx - 359) / 18) ** 2 + ((yy - cy) / 24) ** 2) < 1
        img = np.where(pad[..., None], rgb(108, 96, 84), img)
        lens = (np.abs(xx - 359) < 9) & (np.abs(yy - cy) < 7)
        img = np.where(lens[..., None], rgb(210, 200, 170), img)
    # broken edge: rubble (top) and crumbling plates (bottom)
    rub, hr = ground(size, seed + 300, DIRT_GREY, mottling=6, stones=(260, 3 * s, 8 * s), stone_pal=STONES_GREY)
    img = np.where(band(382, 512) & (yy < 250)[..., None], rub, img)
    crumb, _ = asphalt(size, seed + 400, sand=0.6, plates=140)
    img = np.where(band(382, 512) & (yy >= 250)[..., None], crumb, img)
    height = np.where(band(382, 512)[..., 0] & (yy < 250), hr, height)
    img = np.clip((img - 0.42) * 1.18 + 0.40, 0, 1)   # a bit more contrast, a touch darker
    img = posterize(img, 40)
    return np.clip(img, 0, 1), np.clip(height, 0, 1)


# ---------------------------------------------------------------- output

def normal_from_height(h, strength):
    dx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) * strength
    dy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) * strength
    n = np.stack([-dx, dy, np.ones_like(h)], -1)   # DirectX-style green (Bethesda: +Y up)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    return n * 0.5 + 0.5


def write_dds(path, rgba, sharpen=0.0):
    """Uncompressed A8R8G8B8 DDS with a full mip chain. `sharpen` adds an unsharp mask to each
    smaller mip, so pebbles stay crisp at the iso camera's distance instead of going to mush."""
    h, w = rgba.shape[:2]
    mips = [rgba]
    while mips[-1].shape[0] > 1 and mips[-1].shape[1] > 1:
        m = mips[-1].astype(np.float32)
        m = (m[0::2, 0::2] + m[1::2, 0::2] + m[0::2, 1::2] + m[1::2, 1::2]) / 4
        if sharpen and m.shape[0] >= 8:
            soft = (np.roll(m, 1, 0) + np.roll(m, -1, 0) + np.roll(m, 1, 1) + np.roll(m, -1, 1) + m * 4) / 8
            m = np.clip(m + (m - soft) * sharpen, 0, 255)
        mips.append(m)
    header = struct.pack('<4s', b'DDS ')
    flags = 0x1 | 0x2 | 0x4 | 0x8 | 0x1000 | 0x20000   # caps, height, width, pitch, pixelformat, mipmapcount
    header += struct.pack('<7I', 124, flags, h, w, w * 4, 0, len(mips))
    header += b'\0' * 44
    header += struct.pack('<8I', 32, 0x41, 0, 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000)
    header += struct.pack('<5I', 0x1000 | 0x8 | 0x400000, 0, 0, 0, 0)
    with open(path, 'wb') as f:
        f.write(header)
        for m in mips:
            m = np.clip(m + 0.5, 0, 255).astype(np.uint8)
            bgra = m[..., [2, 1, 0, 3]]
            f.write(bgra.tobytes())


# In game the desert sun brightens and warms everything a lot (vanilla's dark grey road reads
# pale tan at noon), so the painted colours are pulled darker and slightly cooler on output.
EXPOSURE = 0.82
MIP_SHARPEN = 0.9
COOL = np.array([0.97, 1.0, 1.05], np.float32)


def save(out_dir, rel, img, height, preview_dir, normal_strength=6.0, spec=0.08):
    img = np.clip(img * EXPOSURE * COOL, 0, 1)
    path = os.path.join(out_dir, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    rgba = np.concatenate([img, np.ones(img.shape[:2] + (1,), np.float32)], -1) * 255
    write_dds(path, rgba, sharpen=MIP_SHARPEN)
    nrm = normal_from_height(blur(height, 1), normal_strength)
    nrgba = np.concatenate([nrm, np.full(img.shape[:2] + (1,), spec, np.float32)], -1) * 255
    write_dds(path[:-4] + '_n.dds', nrgba)
    if preview_dir:
        os.makedirs(preview_dir, exist_ok=True)
        Image.fromarray((img * 255).astype(np.uint8)).save(
            os.path.join(preview_dir, os.path.basename(rel)[:-4] + '.png'))
    print('wrote', rel)


TEXTURES = {
    'dirtwasteland01': ('textures/landscape/dirtwasteland01.dds',
                        lambda: ground(512, 1, DIRT, stones=(70, 3, 7), tufts=10, crack=(26, 1.6))),
    'dirtwastes01': ('textures/landscape/dirtwastes01.dds',
                     lambda: ground(512, 2, DIRT, mottling=5, stones=(40, 2.5, 6), crack=(40, 1.4))),
    'rockcanyonrubbledirt01': ('textures/landscape/rockcanyonrubbledirt01.dds',
                               lambda: ground(512, 3, DIRT, stones=(170, 3, 9), tufts=6)),
    'rockcanyonrubble01': ('textures/landscape/rockcanyonrubble01.dds',
                           lambda: ground(512, 4, DIRT_GREY, mottling=6, stones=(240, 4, 13), stone_pal=STONES_GREY)),
    'asphaltwasteland01': ('textures/landscape/asphaltwasteland01.dds', lambda: asphalt(512, 5)),
    'crackeddirtwastes01': ('textures/landscape/crackeddirtwastes01.dds',
                            lambda: ground(512, 6, DIRT, mottling=5, stones=(20, 2, 5), crack=(60, 2.4))),
    'roadwasteland01': ('textures/landscape/roads/roadwasteland01.dds', lambda: road_atlas(1024, 7)),
    # second batch: the rest of the Goodsprings ground (see textures-ref/list.txt)
    'rubblerockwasteland01': ('textures/landscape/rubblerockwasteland01.dds',
                              lambda: ground(512, 8, DIRT_GREY, mottling=6, stones=(200, 3.5, 11), stone_pal=STONES_GREY, tufts=4)),
    'dirtpebblescanyon01': ('textures/landscape/dirtpebblescanyon01.dds',
                            lambda: ground(512, 9, DIRT, stones=(120, 2.5, 6), tufts=24)),
    'scrubdirtcanyon01': ('textures/landscape/scrubdirtcanyon01.dds',
                          lambda: ground(512, 10, DIRT, stones=(50, 2.5, 6), tufts=70, crack=(20, 1.4))),
    'pebblesdirtwasteland01': ('textures/landscape/pebblesdirtwasteland01.dds',
                               lambda: ground(512, 11, DIRT_GREY, stones=(160, 2, 5.5), stone_pal=STONES)),
    'scrubwastes01': ('textures/landscape/scrubwastes01.dds',
                      lambda: ground(512, 12, DIRT, mottling=5, stones=(40, 2.5, 6), tufts=90)),
    'dirtpathwasteland01': ('textures/landscape/dirtpathwasteland01.dds',
                            lambda: ground(512, 13, DIRT, mottling=6, stones=(25, 2, 4.5), crack=(30, 1.2))),
    'muddirtwasteland01': ('textures/landscape/muddirtwasteland01.dds',
                           lambda: ground(512, 14, MUD, mottling=5, stones=(30, 2, 5), crack=(70, 2.2))),
    'dirt01': ('textures/landscape/dirt01.dds', lambda: ground(512, 15, DIRT, mottling=5, stones=(40, 2.5, 6))),
    'asphaltwasteland02': ('textures/landscape/asphaltwasteland02.dds', lambda: asphalt(512, 16, sand=0.45)),
    'asphaltwasteland03': ('textures/landscape/asphaltwasteland03.dds', lambda: asphalt(512, 17, sand=0.3, plates=60)),
}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out_dir')
    ap.add_argument('--preview')
    ap.add_argument('--only')
    a = ap.parse_args()
    names = a.only.split(',') if a.only else list(TEXTURES)
    for n in names:
        rel, fn = TEXTURES[n]
        img, h = fn()
        save(a.out_dir, rel, img, h, a.preview)


if __name__ == '__main__':
    main()
