"""
ftpicon.py - draw PSP FTP's XMB icon (an up and a down arrow) and build icon.rco from the XMB's own
topmenu_icon.rco, replacing the three pictures of LocationFree Player, whose place in the Network column
the plugin gives to "Connect to FTP" (xmbitem.c):

  ET  50x50  icon         white, alpha = shape
  FC  30x30  shadow       0.6 of the icon, blurred grey mask in RGB, alpha 255 (as Sony's)
  FL  66x66  glow         icon + 8 px margin, white, alpha = blurred shape (max ~175, as Sony's)

The Network column takes its icons from vshmain's Network icon table (8 entries, one per Network item),
so a Network item can only show a picture from that table: hence LocationFree's slots, not a free one.

The new pictures reuse the original GIM headers (index8, swizzled, RGBA8888 palette): only the
palette and the pixel indices change. They are RLZ-compressed into the original images' own slots, so
icon.rco is Sony's file byte for byte apart from those three compressed blobs. (A first version stored
the tables as an RLZ "stored" stream and appended the pictures uncompressed: the XMB froze loading it.)

Usage:
  python ftpicon.py topmenu_icon.rco icon.rco [preview.png]

The plugin uses ms0:/SEPLUGINS/xmb-ftp/icon.rco when it exists (it copies the original out of
flash0 for this, see xmbitem.c).
"""
import math
import sys

import gim
import rco

SS = 4  # supersampling per axis
SHADOW_MAX = 90     # the shadow's strongest grey (0.6.5: was 135, a little lighter on request)
SHADOW_LEVELS = 16  # shadow and glow steps: few palette entries, so the pictures compress into
GLOW_LEVELS = 32    # the original images' slots (the file must stay byte-identical elsewhere)


# ---- shape -----------------------------------------------------------------------------------
# coordinates in the 50x50 icon, y down

def _in_tri(x, y, ax, ay, bx, by, cx, cy):
    d1 = (x - bx) * (ay - by) - (ax - bx) * (y - by)
    d2 = (x - cx) * (by - cy) - (bx - cx) * (y - cy)
    d3 = (x - ax) * (cy - ay) - (cx - ax) * (y - ay)
    neg = d1 < 0 or d2 < 0 or d3 < 0
    pos = d1 > 0 or d2 > 0 or d3 > 0
    return not (neg and pos)


def _rect(x, y, x0, y0, x1, y1):
    return x0 <= x < x1 and y0 <= y < y1


# an up arrow (left, raised) and a down arrow (right, lowered): the classic transfer icon, about the
# size of Sony's Network icons (their shapes span roughly x 4..45, y 11..38 of 50x50)
SHAPE_TOP, SHAPE_BOT = 9.5, 40.5
ARROWS = [  # (centre x, head tip y, head base y, shaft end y)
    (14.5, 9.5, 22.0, 36.0),    # up
    (35.5, 40.5, 28.0, 14.0),   # down
]
HEAD_HALF = 9.5                 # head half width
SHAFT_HALF = 3.6                # shaft half width


def inside(x, y):
    for cx, tip, base, end in ARROWS:
        if _in_tri(x, y, cx, tip, cx - HEAD_HALF, base, cx + HEAD_HALF, base):
            return True
        y0, y1 = min(base, end), max(base, end)
        if _rect(x, y, cx - SHAFT_HALF, y0 - 0.5, cx + SHAFT_HALF, y1):
            return True
    return False


def coverage(w, h, dx=0.0, dy=0.0, scale=1.0):
    """w*h floats 0..1: the shape, offset by (dx, dy) and scaled, area-sampled"""
    out = []
    for y in range(h):
        for x in range(w):
            n = 0
            for sy in range(SS):
                for sx in range(SS):
                    px = ((x + (sx + 0.5) / SS) - dx) / scale
                    py = ((y + (sy + 0.5) / SS) - dy) / scale
                    n += inside(px, py)
            out.append(n / (SS * SS))
    return out


def blur(img, w, h, sigma):
    r = max(1, int(math.ceil(sigma * 3)))
    k = [math.exp(-(i * i) / (2 * sigma * sigma)) for i in range(-r, r + 1)]
    t = sum(k)
    k = [v / t for v in k]
    tmp = [0.0] * (w * h)
    for y in range(h):
        for x in range(w):
            tmp[y * w + x] = sum(k[i + r] * img[y * w + min(max(x + i, 0), w - 1)] for i in range(-r, r + 1)
                                 if 0 <= x + i < w)
    out = [0.0] * (w * h)
    for y in range(h):
        for x in range(w):
            out[y * w + x] = sum(k[i + r] * tmp[(y + i) * w + x] for i in range(-r, r + 1) if 0 <= y + i < h)
    return out


# ---- the three pictures, as palette indices ----------------------------------------------------

# where the shape (drawn in a 64x36 box) goes in each picture: (label, kind, width, height, dx, dy, scale)
PICTURES = [   # the shape is drawn in the 50x50 icon's own coordinates
    ('ET', 'icon', 50, 50, 0, 0, 1.0),
    ('FC', 'shadow', 30, 30, 0, 0, 0.6),
    ('FL', 'glow', 66, 66, 8, 8, 1.0),
]


def picture(kind, w, h, dx, dy, scale):
    """(palette indices, 256-colour palette) for one picture"""
    cov = coverage(w, h, dx=dx, dy=dy, scale=scale)
    if kind == 'icon':      # 16 greys (245 at the top to 215 at the bottom, like Sony's) x 16 alpha steps
        pal = [(g, g, g, a) for g in [215 + 2 * i for i in range(16)] for a in [17 * j for j in range(16)]]
        top = dy + SHAPE_TOP * scale
        bot = dy + SHAPE_BOT * scale
        idx = []
        for y in range(h):
            gi = min(15, max(0, round(15 * (1 - (y - top) / (bot - top)))))
            for x in range(w):
                idx.append(gi * 16 + min(15, round(cov[y * w + x] * 15)))
        return idx, pal
    if kind == 'shadow':    # grey mask in RGB, alpha 255
        cov = blur(cov, w, h, 1.3)
        n = SHADOW_LEVELS
        pal = [(round(SHADOW_MAX * i / (n - 1)),) * 3 + (255,) for i in range(n)] + [(0, 0, 0, 0)] * (256 - n)
        return [min(n - 1, round(c * (n - 1))) for c in cov], pal
    near = blur(cov, w, h, 1.0)     # glow: white
    far = blur(cov, w, h, 3.5)
    g = GLOW_LEVELS
    pal = [(255, 255, 255, round(175 * i / (g - 1))) for i in range(g)] + [(0, 0, 0, 0)] * (256 - g)
    return [min(g - 1, round(max(n * 150, f * 110) / 175 * (g - 1))) for n, f in zip(near, far)], pal


def rgba(idx, pal):
    px = []
    for i in idx:
        px.extend(pal[i])
    return px


def preview(path, icon, shadow_pic, glow):
    """XMB-ish preview: two copies on a blue background, plain and selected (with glow)"""
    W, H = 160, 80
    bg = [(30 + y // 3, 60 + y // 2, 140 + y // 2) for y in range(H)]
    img = [[list(bg[y]) for x in range(W)] for y in range(H)]

    def over(px, w, h, ox, oy, mode):
        for y in range(h):
            for x in range(w):
                r, g, b, a = px[4 * (y * w + x):4 * (y * w + x) + 4]
                X, Y = ox + x, oy + y
                if not (0 <= X < W and 0 <= Y < H):
                    continue
                p = img[Y][X]
                if mode == 'shadow':   # darken by the mask
                    k = r / 255 * 0.6
                    img[Y][X] = [int(v * (1 - k)) for v in p]
                else:
                    img[Y][X] = [int(v + (c - v) * a / 255) for v, c in zip(p, (r, g, b))]

    def shadow(ox, oy):  # the shadow is drawn at the icon's size
        w, h, px = shadow_pic
        bw, bh = icon[0], icon[1]
        big = []
        for y in range(bh):
            for x in range(bw):
                sx, sy = x * w // bw, y * h // bh
                big.extend(px[4 * (sy * w + sx):4 * (sy * w + sx) + 4])
        over(big, bw, bh, ox + 2, oy + 3, 'shadow')

    shadow(15, 15)
    over(icon[2], icon[0], icon[1], 15, 15, 'over')
    over(glow[2], glow[0], glow[1], 90 - 8, 15 - 8, 'over')
    shadow(90, 15)
    over(icon[2], icon[0], icon[1], 90, 15, 'over')
    flat = []
    for y in range(H):
        for x in range(W):
            flat.extend(img[y][x] + [255])
    gim.write_png(path, W, H, flat)


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 1
    src = open(argv[1], 'rb').read()
    r = rco.Rco(src)
    new = {}
    pics = {}
    for label, kind, w, h, dx, dy, scale in PICTURES:
        orig = r.image_bytes(label)
        info = gim.parse(orig)
        if (info['width'], info['height']) != (w, h):
            raise SystemExit('%s is %dx%d, expected %dx%d' % (label, info['width'], info['height'], w, h))
        idx, pal = picture(kind, w, h, dx, dy, scale)
        new[label] = gim.replace_index8(orig, idx, pal)
        pics[kind] = gim.to_rgba(new[label])
    out = rco.patch_images(src, new)
    # check: the result parses, and every image decodes to what it should be
    chk = rco.Rco(out)
    for label in r.images():
        want = new.get(label) or r.image_bytes(label)
        if chk.image_bytes(label) != want:
            raise SystemExit('check failed for ' + label)
    diff = [i for i in range(len(src)) if src[i] != out[i]]
    slots = [(r.h['pImgData'] + r.images()[l][4], r.images()[l][3]) for l in new]
    if len(out) != len(src) or any(not any(a <= i < a + n for a, n in slots) for i in diff):
        raise SystemExit('check failed: bytes changed outside the replaced image slots')
    with open(argv[2], 'wb') as f:
        f.write(out)
    print('%s: %d bytes, %d images, %s replaced' % (argv[2], len(out), len(chk.images()), '/'.join(new)))
    if len(argv) > 3:
        preview(argv[3], pics['icon'], pics['shadow'], pics['glow'])
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
