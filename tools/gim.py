"""
gim.py - read and write the PSP's GIM pictures (the XMB icons in topmenu_icon.rco), PNG output for checking.

GIM: "MIG.00.1PSP\\0" + 4 pad bytes, then nested blocks {u16 id, u16 unused, u32 size, u32 next, u32 data}:
0x02 root > 0x03 picture > 0x04 image (+ 0x05 palette for indexed formats), 0xFF file info.
Image block data: u16 header size, u16, u16 format, u16 order (0 linear, 1 swizzled), u16 width,
u16 height, u16 bpp, u16 pitch align, u16 height align, u16 dims, 2 x u16, u32 index start,
u32 pixels start, u32 pixels end, u32 plane mask, u16 level type, u16 levels, u16 frame type, u16 frames.

Formats: 0 RGBA5650, 1 RGBA5551, 2 RGBA4444, 3 RGBA8888, 4 index4, 5 index8.

Usage:
  python gim.py info  file.gim...
  python gim.py png   file.gim out.png
"""
import struct
import sys
import zlib

MAGIC = b'MIG.00.1PSP\0'


def _blocks(d, at, end, out):
    while at + 16 <= end:
        bid, _u, size, nxt, data = struct.unpack_from('<HHIII', d, at)
        out.append((bid, at, size, data))
        if bid in (2, 3):
            _blocks(d, at + data, at + size, out)
        if not nxt:
            break
        at += nxt


def parse(d):
    if d[:12] != MAGIC:
        raise ValueError('not a GIM')
    blocks = []
    _blocks(d, 16, len(d), blocks)
    img = pal = None
    for bid, at, size, data in blocks:
        if bid == 4:
            img = (at, size, data)
        elif bid == 5:
            pal = (at, size, data)
    at, size, data = img
    h = struct.unpack_from('<HHHHHHHHHHHHIIIIHHHH', d, at + data)
    info = dict(zip(['hsize', 'ref', 'format', 'order', 'width', 'height', 'bpp', 'pitch_align', 'height_align',
                     'dims', 'r1', 'r2', 'index_start', 'pixels_start', 'pixels_end', 'plane_mask', 'level_type',
                     'levels', 'frame_type', 'frames'], h))
    info['pixels_at'] = at + data + info['pixels_start']
    if pal:
        pat, psize, pdata = pal
        ph = struct.unpack_from('<HHHHHHHHHHHHIIIIHHHH', d, pat + pdata)
        info['pal_format'] = ph[2]
        info['pal_count'] = ph[4]
        info['pal_at'] = pat + pdata + ph[13]
    return info


def _color(fmt, v):
    if fmt == 3:
        return (v & 255, (v >> 8) & 255, (v >> 16) & 255, (v >> 24) & 255)
    if fmt == 2:
        return tuple(((v >> s) & 15) * 17 for s in (0, 4, 8, 12))
    if fmt == 1:
        return (((v >> 0) & 31) * 255 // 31, ((v >> 5) & 31) * 255 // 31, ((v >> 10) & 31) * 255 // 31,
                255 if v & 0x8000 else 0)
    if fmt == 0:
        return (((v >> 0) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, ((v >> 11) & 31) * 255 // 31, 255)
    raise ValueError('format %d' % fmt)


def _unswizzle(raw, width_bytes, height):
    """PSP swizzle: 16-byte x 8-row blocks, row-major blocks"""
    out = bytearray(len(raw))
    bw = width_bytes // 16
    i = 0
    for by in range(0, height, 8):
        for bx in range(bw):
            for y in range(8):
                row = by + y
                if row >= height:
                    i += 16
                    continue
                o = row * width_bytes + bx * 16
                out[o:o + 16] = raw[i:i + 16]
                i += 16
    return bytes(out)


def _swizzle(lin, width_bytes, height):
    """inverse of _unswizzle"""
    out = bytearray(len(lin))
    i = 0
    for by in range(0, height, 8):
        for bx in range(width_bytes // 16):
            for y in range(8):
                o = (by + y) * width_bytes + bx * 16
                out[i:i + 16] = lin[o:o + 16]
                i += 16
    return bytes(out)


def replace_index8(d, indices, palette):
    """Same GIM (an index8 picture with a 256-entry RGBA8888 palette) with new pixels and colours:
    keeps every header byte, so the XMB sees exactly the structure it shipped with.
    indices: width*height palette indices, row-major; palette: 256 (r, g, b, a)."""
    info = parse(d)
    if info['format'] != 5 or info.get('pal_format') != 3 or info.get('pal_count') != 256:
        raise ValueError('not an index8 GIM with a 256-colour RGBA8888 palette')
    w, h = info['width'], info['height']
    pitch = (w + 15) // 16 * 16
    rows = (h + 7) // 8 * 8
    lin = bytearray(pitch * rows)
    for y in range(h):
        lin[y * pitch:y * pitch + w] = bytes(indices[y * w:(y + 1) * w])
    raw = _swizzle(lin, pitch, rows) if info['order'] == 1 else bytes(lin)
    out = bytearray(d)
    out[info['pixels_at']:info['pixels_at'] + len(raw)] = raw
    out[info['pal_at']:info['pal_at'] + 1024] = b''.join(bytes(c) for c in palette)
    return bytes(out)


def to_rgba(d):
    """(width, height, [r,g,b,a,...]) of the first image"""
    info = parse(d)
    w, hgt, fmt = info['width'], info['height'], info['format']
    bpp = {0: 16, 1: 16, 2: 16, 3: 32, 4: 4, 5: 8}[fmt]
    align = info['pitch_align'] or 16
    pitch = ((w * bpp // 8) + align - 1) // align * align
    rows = ((hgt + (info['height_align'] or 1) - 1) // (info['height_align'] or 1)) * (info['height_align'] or 1)
    raw = d[info['pixels_at']:info['pixels_at'] + pitch * rows]
    if info['order'] == 1:
        raw = _unswizzle(raw, pitch, rows)
    pal = None
    if fmt in (4, 5):
        pf = info['pal_format']
        psz = 4 if pf == 3 else 2
        pal = [_color(pf, int.from_bytes(d[info['pal_at'] + psz * i:info['pal_at'] + psz * (i + 1)], 'little'))
               for i in range(info['pal_count'])]
    px = []
    for y in range(hgt):
        row = raw[y * pitch:(y + 1) * pitch]
        for x in range(w):
            if fmt == 3:
                c = _color(3, int.from_bytes(row[4 * x:4 * x + 4], 'little'))
            elif fmt in (0, 1, 2):
                c = _color(fmt, int.from_bytes(row[2 * x:2 * x + 2], 'little'))
            elif fmt == 5:
                c = pal[row[x]]
            else:
                c = pal[(row[x // 2] >> (4 * (x & 1))) & 15]
            px.extend(c)
    return w, hgt, px


def write_png(path, w, h, px, bg=None):
    """RGBA PNG; bg=(r,g,b) flattens onto a colour, for viewing white icons"""
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        for x in range(w):
            r, g, b, a = px[4 * (y * w + x):4 * (y * w + x) + 4]
            if bg:
                r = (r * a + bg[0] * (255 - a)) // 255
                g = (g * a + bg[1] * (255 - a)) // 255
                b = (b * a + bg[2] * (255 - a)) // 255
                a = 255
            raw += bytes((r, g, b, a))

    def chunk(t, data):
        c = struct.pack('>I', len(data)) + t + data
        return c + struct.pack('>I', zlib.crc32(t + data) & 0xFFFFFFFF)
    png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0))
    png += chunk(b'IDAT', zlib.compress(bytes(raw), 9)) + chunk(b'IEND', b'')
    with open(path, 'wb') as f:
        f.write(png)


def write_gim(w, h, px):
    """A linear RGBA8888 GIM (one image, one level, one frame)."""
    pitch = (w * 4 + 15) // 16 * 16
    rows = (h + 7) // 8 * 8
    pixels = bytearray(pitch * rows)
    for y in range(h):
        for x in range(w):
            r, g, b, a = px[4 * (y * w + x):4 * (y * w + x) + 4]
            pixels[y * pitch + 4 * x:y * pitch + 4 * x + 4] = bytes((r, g, b, a))
    img_hdr = struct.pack('<HHHHHHHHHHHHIIIIHHHH', 0x30, 0, 3, 0, w, h, 32, 16, 8, 2, 0, 0,
                          0x30, 0x40, 0x40 + len(pixels), 0, 1, 1, 3, 1)
    img_body = img_hdr + struct.pack('<IIII', 0x40, 0, 0, 0)[:0x40 - 0x30] + bytes(pixels)
    img_block = struct.pack('<HHIII', 4, 0, 16 + len(img_body), 16 + len(img_body), 16) + img_body
    pic_block = struct.pack('<HHIII', 3, 0, 16 + len(img_block), 16 + len(img_block), 16) + img_block
    root_block = struct.pack('<HHIII', 2, 0, 16 + len(pic_block), 16 + len(pic_block), 16) + pic_block
    return MAGIC + b'\0' * 4 + root_block


def main(argv):
    if len(argv) >= 3 and argv[1] == 'info':
        for p in argv[2:]:
            i = parse(open(p, 'rb').read())
            print(p, {k: i[k] for k in ('format', 'order', 'width', 'height', 'bpp', 'pitch_align', 'height_align',
                                        'levels', 'frames') }, 'pal', i.get('pal_format'), i.get('pal_count'))
        return 0
    if len(argv) >= 4 and argv[1] == 'png':
        w, h, px = to_rgba(open(argv[2], 'rb').read())
        write_png(argv[3], w, h, px, bg=(40, 60, 110))
        return 0
    print(__doc__)
    return 1


if __name__ == '__main__':
    sys.exit(main(sys.argv))
