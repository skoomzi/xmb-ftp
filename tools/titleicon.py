"""
titleicon.py - the title-bar icon of PSP FTP's FTP page (two horizontal arrows) and sysconf.rco.

The FTP page is the XMB's own USB Connection page (native.c), whose title bar shows tex_bar_usb_icon
from flash0:/vsh/resource/sysconf_plugin.rco (24x24, white, alpha = shape). That picture stays as it is,
so Settings > USB Connection keeps its icon. Ours goes into the slot of the other 24x24 title icon:

  tex_bar_init_icon   the Initial Setup page's title icon (shown only after a factory reset)

(The PSP Go's internal-storage icon, never shown here, was the first choice, but it is 16x16: a bigger
picture would need its size changed in the image table, which is RLZ-compressed in this file.)

The new picture is tex_bar_usb_icon's own GIM (header, index8, swizzled, RGBA8888 palette, all kept)
with new pixel indices, the same 2000 bytes, RLZ-compressed into tex_bar_init_icon's slot. Every other
byte of the file stays Sony's. While the page is ours, the plugin asks for "tex_bar_init_icon" where the
page asks for "tex_bar_usb_icon".

Usage:
  python titleicon.py sysconf_plugin.rco sysconf.rco [preview.png]

The plugin loads ms0:/SEPLUGINS/xmb-ftp/sysconf.rco in place of the flash0 file when it is there.
"""
import sys

import gim
import rco

SOURCE = 'tex_bar_usb_icon'
SLOT = 'tex_bar_init_icon'
SS = 4

# (shaft y centre, tip x, base x, shaft end x): top arrow points right, bottom arrow points left
ARROWS = [(9.0, 21.0, 14.5, 3.0), (15.0, 3.0, 9.5, 21.0)]
HEAD_HALF = 4.2
SHAFT_HALF = 1.5


def _in_tri(x, y, ax, ay, bx, by, cx, cy):
    d1 = (x - bx) * (ay - by) - (ax - bx) * (y - by)
    d2 = (x - cx) * (by - cy) - (bx - cx) * (y - cy)
    d3 = (x - ax) * (cy - ay) - (cx - ax) * (y - ay)
    neg = d1 < 0 or d2 < 0 or d3 < 0
    pos = d1 > 0 or d2 > 0 or d3 > 0
    return not (neg and pos)


def inside(x, y):
    for cy, tip, base, end in ARROWS:
        if _in_tri(x, y, tip, cy, base, cy - HEAD_HALF, base, cy + HEAD_HALF):
            return True
        lo, hi = min(base, end), max(base, end)
        if lo <= x <= hi + 0.01 and abs(y - cy) <= SHAFT_HALF:
            return True
    return False


def coverage(w, h):
    out = []
    for y in range(h):
        for x in range(w):
            n = 0
            for sy in range(SS):
                for sx in range(SS):
                    n += inside(x + (sx + 0.5) / SS, y + (sy + 0.5) / SS)
            out.append(n / (SS * SS))
    return out


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    data = open(argv[1], 'rb').read()
    r = rco.Rco(data)
    imgs = r.images()
    src = r.image_bytes(SOURCE)
    info = gim.parse(src)
    w, h = info['width'], info['height']
    cov = coverage(w, h)
    # Sony's own palette, kept as it is: entries 241-255 are white with alpha 0x00, 0x20 ... 0xFF
    pal_bytes = src[info['pal_at']:info['pal_at'] + 1024]
    pal = [tuple(pal_bytes[4 * i:4 * i + 4]) for i in range(256)]
    ramp = [i for i in range(256) if pal[i][:3] == (255, 255, 255)]
    idx = [min(ramp, key=lambda i: abs(pal[i][3] - 255 * c)) for c in cov]
    new = gim.replace_index8(src, idx, pal)

    at, fmt, comp, packed, off, unpacked = imgs[SLOT]
    assert comp == 2 and fmt == 5 and unpacked == len(new)
    p = r.h['pImgData'] + off
    enc = rco.rlz_encode(new, data[p])
    if len(enc) > packed:
        raise SystemExit('%s: %d bytes compressed, the slot holds %d' % (SLOT, len(enc), packed))
    out = bytearray(data)
    out[p:p + packed] = enc + bytes(packed - len(enc))
    out = bytes(out)

    # checks: the new picture decodes to what was drawn; every other image is unchanged; only the slot
    # and the size field differ from the original
    r2 = rco.Rco(out)
    if r2.image_bytes(SLOT) != new:
        raise SystemExit('round trip failed')
    for label in imgs:
        if label != SLOT and r2.image_bytes(label) != r.image_bytes(label):
            raise SystemExit('%s changed' % label)
    diff = [i for i in range(len(data)) if data[i] != out[i]]
    outside = [i for i in diff if not p <= i < p + packed]
    if outside or len(out) != len(data):
        raise SystemExit('bytes changed outside the slot: %d' % len(outside))
    open(argv[2], 'wb').write(out)
    print('%s: %dx%d picture, %d bytes compressed into %s\'s slot of %d; %d bytes, same size as the original'
          % (argv[2], w, h, len(enc), SLOT, packed, len(out)))
    for y in range(h):
        print(''.join(' .:-=+*#%@'[min(9, int(cov[y * w + x] * 10))] for x in range(w)))
    if len(argv) > 3:
        px = []
        for c in cov:
            px += [255, 255, 255, round(255 * c)]
        big = 8
        bpx = []
        for y in range(h * big):
            for x in range(w * big):
                i = (y // big) * w + x // big
                bpx += px[4 * i:4 * i + 4]
        gim.write_png(argv[3], w * big, h * big, bpx, bg=(40, 60, 120))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
