"""
rco.py - read and rewrite the XMB's icon file (topmenu_icon.rco) for PSP FTP's custom XMB icon.

RCO layout (as far as needed here):
  header 0xA4 bytes ("\\0PRF", version, compression, table pointers, data pointers)
  tables  - entry tree; if header compression != 0, stored compressed after a 12-byte
            {packed length, unpacked length, longest text} header, and all table pointers
            are offsets into the unpacked layout (as if the tables sat uncompressed at 0xA4)
  image data - one blob per image entry, each compressed as its entry says

Compression 2 is Sony's RLZ (LZR: an LZ + range coder). This file only decodes it. A rewritten
file keeps the header's compression flag and stores the tables as an RLZ "stored" stream (first
byte >= 0x80, 4-byte big-endian length, raw bytes), keeps every original image blob untouched,
and appends the replacement images uncompressed (entry compression 0).

Usage:
  python rco.py list  topmenu_icon.rco                 # image entries: label, format, sizes
  python rco.py dump  topmenu_icon.rco outdir LABEL..  # decoded GIMs of those labels
  (rebuild() is used by ftpicon.py)
"""
import struct
import sys

HEADER_FIELDS = [
    'sig', 'ver', 'null', 'comp', 'pMain', 'pVSMX', 'pText', 'pSound', 'pModel', 'pImg', 'pUnk', 'pFont',
    'pObj', 'pAnim', 'pTextData', 'lTextData', 'pLabelData', 'lLabelData', 'pEventData', 'lEventData',
    'pTextPtrs', 'lTextPtrs', 'pImgPtrs', 'lImgPtrs', 'pSoundPtrs', 'lSoundPtrs', 'pModelPtrs', 'lModelPtrs',
    'pObjPtrs', 'lObjPtrs', 'pAnimPtrs', 'lAnimPtrs', 'pImgData', 'lImgData', 'pSoundData', 'lSoundData',
    'pModelData', 'lModelData', 'u1', 'u2', 'u3',
]
HEADER_SIZE = 0xA4


# ---------------------------------------------------------------------------------------------
# RLZ / LZR decoder
#
# Credit: libLZR by BenHur (https://github.com/PSP-Archive/libLZR, CC BY-SA 3.0). This decoder was
# written from a step-by-step description of libLZR's decoder (no libLZR code is included),
# which mirrors Sony's: one 2800-byte probability array whose regions overlap, so the index
# arithmetic below must stay exactly as it is.
# ---------------------------------------------------------------------------------------------

M32 = 0xFFFFFFFF


class _Lzr:
    def __init__(self, data):
        self.d = data
        self.ip = 5
        self.code = int.from_bytes(data[1:5], 'big')
        self.range = M32
        self.P = [0x80] * 2800

    def norm(self):
        if self.range <= 0xFFFFFF:
            self.code = ((self.code << 8) | (self.d[self.ip] if self.ip < len(self.d) else 0)) & M32
            self.ip += 1
            self.range = (self.range << 8) & M32

    def bit(self, i):
        self.norm()
        p = self.P[i]
        bound = (self.range >> 8) * p
        p -= p >> 3
        if self.code < bound:
            self.range = bound
            self.P[i] = p + 31
            return 1
        self.code -= bound
        self.range -= bound
        self.P[i] = p
        return 0

    def number(self, n, base, inc):
        """n+1 bits after a leading 1; returns (number, the bit read at base)"""
        number = 1
        if n >= 3:
            number = 2 * number + self.bit(base + 3 * inc)
            if n >= 4:
                number = 2 * number + self.bit(base + 3 * inc)
                if n >= 5:
                    self.norm()
                    for _ in range(n - 4):                  # direct bits
                        self.range >>= 1
                        number <<= 1
                        if self.code < self.range:
                            number += 1
                        else:
                            self.code -= self.range
                    n = 4
        flag = self.bit(base)
        number = 2 * number + flag
        if n >= 1:
            number = 2 * number + self.bit(base + inc)
            if n >= 2:
                number = 2 * number + self.bit(base + 2 * inc)
        return number, flag


def rlz_decode(data, out_len):
    typ = data[0]
    if typ >= 0x80:                                          # stored
        n = int.from_bytes(data[1:5], 'big')
        return bytes(data[5:5 + n])
    z = _Lzr(data)
    out = bytearray()
    last = 0
    buf_off = 0
    while True:
        pos = len(out)
        if z.bit(2488 + buf_off) == 0:                       # literal
            if buf_off > 0:
                buf_off -= 1
            ctx = ((((pos & 7) << 8) + last) >> typ) & 7
            j = 1
            while j <= 255:
                j = 2 * j + z.bit(ctx * 255 - 1 + j)
            if pos >= out_len:
                raise ValueError('RLZ: output overrun')
            out.append(j & 0xFF)
        else:                                                # match
            n = -1
            k = 0
            while True:
                flag = z.bit(2496 + 8 * k + buf_off)
                k += 1
                n += flag
                if not (flag and n < 6):
                    break
            if flag or n >= 0:
                base = 2552 + 32 * n + 8 * ((pos << n) & 3) + buf_off
                seq_len, flag = z.number(n, base, 8)
                if seq_len == 255:
                    return bytes(out)                        # end of stream
                if flag or n > 0:
                    dbase, j = 2033 + n + 56, 352
                else:
                    dbase, j = 2033 + n, 64
            else:
                seq_len, j, dbase = 1, 64, 2032
            i = 1
            while True:
                nb = 16 * i - j
                b = z.bit(dbase + 8 * i)
                i = 2 * i + b
                if nb >= 0:
                    break
            flag = b
            if flag or nb > 0:
                if not flag:
                    nb -= 8
                seq_off, flag = z.number(nb // 8, 2344 + nb, 1)
            else:
                seq_off = 1
            src = pos - seq_off
            if src < 0 or pos + seq_len + 1 > out_len:
                raise ValueError('RLZ: bad match at %d (len %d, dist %d)' % (pos, seq_len, seq_off))
            for _ in range(seq_len + 1):
                out.append(out[len(out) - seq_off])
            buf_off = 6 + ((len(out) + 1) & 1)
        last = out[-1]


class _LzrEnc:
    """Range encoder mirroring _Lzr bit for bit (same probabilities, same normalisation points)."""

    def __init__(self):
        self.low = 0
        self.range = M32
        self.cache = 0
        self.cache_size = 1
        self.out = bytearray()
        self.P = [0x80] * 2800

    def shift_low(self):
        if self.low < 0xFF000000 or self.low >= 1 << 32:
            carry = self.low >> 32
            temp = self.cache
            while True:
                self.out.append((temp + carry) & 0xFF)
                temp = 0xFF
                self.cache_size -= 1
                if not self.cache_size:
                    break
            self.cache = (self.low >> 24) & 0xFF
        self.cache_size += 1
        self.low = (self.low << 8) & M32

    def norm(self):
        if self.range <= 0xFFFFFF:
            self.range = (self.range << 8) & M32
            self.shift_low()

    def bit(self, i, b):
        self.norm()
        p = self.P[i]
        bound = (self.range >> 8) * p
        p -= p >> 3
        if b:
            self.range = bound
            self.P[i] = p + 31
        else:
            self.low += bound
            self.range -= bound
            self.P[i] = p

    def direct(self, b):
        self.range >>= 1
        if not b:
            self.low += self.range

    def finish(self):
        for _ in range(5):
            self.shift_low()
        return bytes(self.out[1:])          # the first byte is always 0; the decoder reads 4 code bytes


def _enc_number(e, n, base, inc, v):
    """the inverse of _Lzr.number: v in [2^(n+1), 2^(n+2)) as its n+1 bits under the leading 1"""
    bits = [(v >> k) & 1 for k in range(n, -1, -1)]          # MSB first, without the leading 1
    if n >= 3:
        e.bit(base + 3 * inc, bits.pop(0))
        if n >= 4:
            e.bit(base + 3 * inc, bits.pop(0))
            if n >= 5:
                e.norm()
                for _ in range(n - 4):
                    e.direct(bits.pop(0))
    e.bit(base, bits[0])
    if len(bits) > 1:
        e.bit(base + inc, bits[1])
    if len(bits) > 2:
        e.bit(base + 2 * inc, bits[2])
    return bits[0]                                           # the "flag" the decoder sees


def _longest(data, pos, max_len):
    best_len, best_dist = 0, 0
    first = data[pos]
    end = min(len(data), pos + max_len)
    for src in range(pos - 1, -1, -1):
        if data[src] != first:
            continue
        n = 1
        while pos + n < end and data[src + n] == data[pos + n]:
            n += 1
        if n > best_len:
            best_len, best_dist = n, pos - src
            if n == max_len:
                break
    return best_len, best_dist


def rlz_encode(data, typ=5, matches=True):
    """RLZ stream of data: literals and (with matches) greedy back-references, then the end marker (a
    match of length 255). Every bit mirrors rlz_decode, which reads Sony's files; callers check the
    result by decoding it."""
    e = _LzrEnc()
    last = 0
    buf_off = 0
    pos = 0
    while pos < len(data):
        length, dist = _longest(data, pos, 255) if matches else (0, 0)
        if length == 3 and dist > 255:                       # length 3 only codes distances up to 255
            length = 0
        if length >= 3:
            s = length - 1                                   # the decoder copies seq_len + 1 bytes
            e.bit(2488 + buf_off, 1)
            if s == 1:
                e.bit(2496 + buf_off, 0)
                j, dbase = 64, 2032
            else:
                n = s.bit_length() - 2                       # s in [2^(n+1), 2^(n+2))
                for k in range(n + 1):
                    e.bit(2496 + 8 * k + buf_off, 1)
                if n < 6:
                    e.bit(2496 + 8 * (n + 1) + buf_off, 0)
                base = 2552 + 32 * n + 8 * ((pos << n) & 3) + buf_off
                flag = _enc_number(e, n, base, 8, s)
                j, dbase = (352, 2033 + n + 56) if (flag or n > 0) else (64, 2033 + n)
            big = -1 if dist == 1 else dist.bit_length() - 2  # dist in [2^(N+1), 2^(N+2))
            i_final = big + j // 8 + 1
            i = 1
            for k in range(i_final.bit_length() - 2, -1, -1):
                b = (i_final >> k) & 1
                e.bit(dbase + 8 * i, b)
                i = 2 * i + b
            if big >= 0:
                _enc_number(e, big, 2344 + 8 * big, 1, dist)
            pos += length
            buf_off = 6 + ((pos + 1) & 1)
            last = data[pos - 1]
            continue
        c = data[pos]
        e.bit(2488 + buf_off, 0)                             # literal
        if buf_off > 0:
            buf_off -= 1
        ctx = ((((pos & 7) << 8) + last) >> typ) & 7
        j = 1
        for k in range(7, -1, -1):
            b = (c >> k) & 1
            e.bit(ctx * 255 - 1 + j, b)
            j = 2 * j + b
        last = c
        pos += 1
    e.bit(2488 + buf_off, 1)                                 # match ...
    for k in range(7):                                       # ... n = 6
        e.bit(2496 + 8 * k + buf_off, 1)
    base = 2552 + 32 * 6 + 8 * ((pos << 6) & 3) + buf_off
    _enc_number(e, 6, base, 8, 255)                          # length 255 = end
    return bytes([typ]) + e.finish()


# ---------------------------------------------------------------------------------------------
# file
# ---------------------------------------------------------------------------------------------

class Rco:
    def __init__(self, data):
        self.data = data
        self.h = dict(zip(HEADER_FIELDS, struct.unpack_from('<41I', data, 0)))
        if self.h['sig'] != 0x46525000:
            raise ValueError('not an RCO')
        self.table_comp = (self.h['comp'] >> 4) & 0xF
        if self.table_comp:
            packed, unpacked, _longest = struct.unpack_from('<3I', data, HEADER_SIZE)
            tables = rlz_decode(data[HEADER_SIZE + 12:HEADER_SIZE + 12 + packed], unpacked)
            if len(tables) != unpacked:
                raise ValueError('tables: %d bytes decoded, %d expected' % (len(tables), unpacked))
        else:
            tables = data[HEADER_SIZE:self.h['pImgData']]
        # "mem" = the layout all table pointers refer to: header + unpacked tables
        self.mem = bytearray(data[:HEADER_SIZE] + tables)

    def label(self, off):
        p = self.h['pLabelData'] + off
        e = self.mem.index(b'\0', p)
        return self.mem[p:e].decode('latin1')

    def entries(self, at=None, depth=0):
        """(offset, type, id, label, num_sub, entry_size, depth) for the tree from at."""
        at = self.h['pMain'] if at is None else at
        out = []
        while True:
            eid, typ, _n, label_off, head, size, nsub, nxt, prev, parent, _a, _b = \
                struct.unpack_from('<BBHIIIIIIIII', self.mem, at)
            out.append((at, typ, eid, self.label(label_off) if label_off != 0xFFFFFFFF else '', nsub, size, depth))
            if nsub:
                out += self.entries(at + size, depth + 1)
            if not nxt:
                break
            at += nxt
        return out

    def images(self):
        """label -> (entry offset, format, compression, packed size, data offset, unpacked size)"""
        res = {}
        for at, typ, eid, label, nsub, size, depth in self.entries():
            if typ == 4 and eid == 1:
                fmt, comp, packed, off = struct.unpack_from('<HHII', self.mem, at + 0x28)
                unpacked = struct.unpack_from('<I', self.mem, at + 0x34)[0] if comp else packed
                res[label] = (at, fmt, comp, packed, off, unpacked)
        return res

    def image_bytes(self, label):
        at, fmt, comp, packed, off, unpacked = self.images()[label]
        blob = self.data[self.h['pImgData'] + off:self.h['pImgData'] + off + packed]
        if comp == 0:
            return blob
        if comp == 2:
            return rlz_decode(blob, unpacked)
        raise ValueError('compression %d not supported' % comp)


def patch_images(data, replace):
    """A copy of the RCO with the images named in replace (label -> new bytes, same unpacked size as the
    original) RLZ-compressed into the original images' own slots. Header, tables and every other byte stay
    as they were, so the result differs from the original only inside those images' compressed data."""
    r = Rco(data)
    imgs = r.images()
    out = bytearray(data)
    for label, new in replace.items():
        at, fmt, comp, packed, off, unpacked = imgs[label]
        if comp != 2 or len(new) != unpacked:
            raise ValueError('%s: needs an RLZ image of %d bytes' % (label, unpacked))
        enc = rlz_encode(new, data[r.h['pImgData'] + off])
        if len(enc) > packed:
            raise ValueError('%s: %d bytes compressed, the slot holds %d' % (label, len(enc), packed))
        p = r.h['pImgData'] + off
        out[p:p + packed] = enc + bytes(packed - len(enc))
    return bytes(out)


def rebuild(data, replace):
    """A copy of the RCO with the images named in replace (label -> new bytes) swapped."""
    r = Rco(data)
    imgs = r.images()
    mem = bytearray(r.mem)
    blob = bytearray(data[r.h['pImgData']:r.h['pImgData'] + r.h['lImgData']])
    for label, new in replace.items():
        at = imgs[label][0]
        while len(blob) % 4:
            blob.append(0)
        struct.pack_into('<HHIII', mem, at + 0x28, imgs[label][1], 0, len(new), len(blob), len(new))
        blob += new
    tables = bytes(mem[HEADER_SIZE:])
    if r.table_comp:
        if r.table_comp != 2:
            raise ValueError('table compression %d not supported' % r.table_comp)
        stream = b'\x80' + struct.pack('>I', len(tables)) + tables
        body = struct.pack('<3I', len(stream), len(tables), 0) + stream
    else:
        body = tables
    p_img = HEADER_SIZE + len(body)
    p_img = (p_img + 3) & ~3
    head = bytearray(data[:HEADER_SIZE])
    struct.pack_into('<II', head, HEADER_FIELDS.index('pImgData') * 4, p_img, len(blob))
    return bytes(head) + body + b'\0' * (p_img - HEADER_SIZE - len(body)) + bytes(blob)


def main(argv):
    if len(argv) >= 3 and argv[1] == 'list':
        r = Rco(open(argv[2], 'rb').read())
        print('version %X, table compression %d, image data at %X (+%X)' %
              (r.h['ver'], r.table_comp, r.h['pImgData'], r.h['lImgData']))
        for label, (at, fmt, comp, packed, off, unpacked) in r.images().items():
            print('%-6s entry %5X  format %d  comp %d  packed %6d  at %6X  unpacked %6d' %
                  (label, at, fmt, comp, packed, off, unpacked))
        return 0
    if len(argv) >= 5 and argv[1] == 'dump':
        import os
        r = Rco(open(argv[2], 'rb').read())
        for label in argv[4:]:
            b = r.image_bytes(label)
            with open(os.path.join(argv[3], label + '.gim'), 'wb') as f:
                f.write(b)
            print(label, len(b), b[:16])
        return 0
    print(__doc__)
    return 1


if __name__ == '__main__':
    sys.exit(main(sys.argv))
