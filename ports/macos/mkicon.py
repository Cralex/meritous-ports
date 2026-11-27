#!/usr/bin/env python3
"""mkicon.py <icon.png> <iconmask.dat> <out.r> - makes the Finder icons for
the classic Mac OS application from the game's own window icon.

dat/i/icon.png is a 32x32 palette PNG and dat/d/iconmask.dat its 1-bit mask
(32 rows of 4 bytes, high bit first, 1 = opaque: the same layout as a Mac
icon mask).  Writes Rez source for:
  'ICN#' 128  32x32 black-and-white icon and mask
  'icl8' 128  32x32 icon in the Mac's standard 256 colours
  'ics#' 128, 'ics8' 128  the same at 16x16, for small-icon views
Only the standard library is used, so it runs inside the Retro68 image."""
import struct
import sys
import zlib


def read_png(path):
    """Returns (width, height, rows of (r, g, b)) for an 8-bit palette or
    RGB(A) PNG without interlacing."""
    data = open(path, 'rb').read()
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        sys.exit(f'{path}: not a PNG')
    pos, idat, palette = 8, b'', None
    while pos < len(data):
        length, kind = struct.unpack('>I4s', data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b'IHDR':
            w, h, depth, ctype, _, _, interlace = struct.unpack('>IIBBBBB', body)
        elif kind == b'PLTE':
            palette = [tuple(body[i:i + 3]) for i in range(0, len(body), 3)]
        elif kind == b'IDAT':
            idat += body
    if depth != 8 or interlace or ctype not in (2, 3, 6):
        sys.exit(f'{path}: unsupported PNG format')
    bpp = {2: 3, 3: 1, 6: 4}[ctype]
    raw = zlib.decompress(idat)
    stride = w * bpp
    prev = bytearray(stride)
    rows = []
    for y in range(h):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if f == 1: line[i] = (line[i] + a) & 255
            elif f == 2: line[i] = (line[i] + b) & 255
            elif f == 3: line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pred = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
                line[i] = (line[i] + pred) & 255
        prev = line
        if ctype == 3:
            rows.append([palette[v] for v in line])
        else:
            rows.append([tuple(line[i:i + 3]) for i in range(0, stride, bpp)])
    return w, h, rows


def mac_palette():
    """The Mac's standard 8-bit colour table (as used by 'icl8')."""
    levels = [0xFF, 0xCC, 0x99, 0x66, 0x33, 0x00]
    pal = [(r, g, b) for r in levels for g in levels for b in levels][:215]
    ramp = [0xEE, 0xDD, 0xBB, 0xAA, 0x88, 0x77, 0x55, 0x44, 0x22, 0x11]
    pal += [(v, 0, 0) for v in ramp] + [(0, v, 0) for v in ramp]
    pal += [(0, 0, v) for v in ramp] + [(v, v, v) for v in ramp]
    pal.append((0, 0, 0))
    return pal


def nearest(colour, pal):
    r, g, b = colour
    return min(range(len(pal)), key=lambda i: 3 * (pal[i][0] - r) ** 2
               + 4 * (pal[i][1] - g) ** 2 + 2 * (pal[i][2] - b) ** 2)


def bits(rows):
    """Rows of 0/1 -> bytes, high bit first."""
    out = bytearray()
    for row in rows:
        for x in range(0, len(row), 8):
            v = 0
            for bit in row[x:x + 8]:
                v = v << 1 | bit
            out.append(v)
    return bytes(out)


def hexlines(data, width=32):
    return '\n'.join(f'\t\t$"{data[i:i + width].hex().upper()}"'
                     for i in range(0, len(data), width))


def main():
    png, mask_path, out = sys.argv[1:4]
    w, h, rgb = read_png(png)
    if (w, h) != (32, 32):
        sys.exit(f'{png}: expected 32x32, got {w}x{h}')
    m = open(mask_path, 'rb').read(128)
    mask = [[(m[y * 4 + x // 8] >> (7 - x % 8)) & 1 for x in range(32)] for y in range(32)]

    # 16x16: average each 2x2 block of the opaque pixels.
    small, small_mask = [], []
    for y in range(0, 32, 2):
        row, mrow = [], []
        for x in range(0, 32, 2):
            px = [rgb[y + dy][x + dx] for dy in (0, 1) for dx in (0, 1) if mask[y + dy][x + dx]]
            mrow.append(1 if len(px) >= 2 else 0)
            row.append(tuple(sum(c[i] for c in px) // len(px) for i in range(3)) if px else (255, 255, 255))
        small.append(row)
        small_mask.append(mrow)

    pal = mac_palette()

    def icon8(img, msk):
        return bytes(nearest(c, pal) if mk else 0
                     for row, mrow in zip(img, msk) for c, mk in zip(row, mrow))

    def mono(img, msk):
        # Dark pixels are black; light ones white.
        return [[1 if mk and (c[0] * 77 + c[1] * 150 + c[2] * 29) >> 8 < 128 else 0
                 for c, mk in zip(row, mrow)] for row, mrow in zip(img, msk)]

    with open(out, 'w') as f:
        f.write('/* Made by ports/macos/mkicon.py from dat/i/icon.png and dat/d/iconmask.dat. */\n\n')
        f.write("resource 'ICN#' (128) {\n\t{\n" + hexlines(bits(mono(rgb, mask)))
                + ',\n' + hexlines(bits(mask)) + '\n\t}\n};\n\n')
        f.write("resource 'icl8' (128) {\n" + hexlines(icon8(rgb, mask)) + '\n};\n\n')
        f.write("resource 'ics#' (128) {\n\t{\n" + hexlines(bits(mono(small, small_mask)))
                + ',\n' + hexlines(bits(small_mask)) + '\n\t}\n};\n\n')
        f.write("resource 'ics8' (128) {\n" + hexlines(icon8(small, small_mask)) + '\n};\n')


if __name__ == '__main__':
    main()
