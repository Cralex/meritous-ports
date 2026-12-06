#!/usr/bin/env python3
"""mkicon.py <icon.png> <out.bmp> - makes the DS menu's icon from the game's
icon (dat/i/icon.png): 32x32 pixels in 16 colours, as a 4-bit BMP for
ndstool's -b option.  ndstool treats colour 0 as transparent, so the icon
gets 15 colours (k-means on its pixels) and colour 0 goes unused.  Only the
standard library, so it runs in the build's Docker image.
"""
import struct
import sys
import zlib


def read_png(path):
    """The pixels of a non-interlaced 8-bit PNG, as rows of (r, g, b)."""
    d = open(path, 'rb').read()
    if d[:8] != b'\x89PNG\r\n\x1a\n':
        sys.exit(f'{path}: not a PNG')
    p, chunks, idat = 8, {}, b''
    while p < len(d):
        n, t = struct.unpack('>I4s', d[p:p + 8])
        body = d[p + 8:p + 8 + n]
        p += 12 + n
        if t == b'IDAT':
            idat += body
        else:
            chunks[t] = body
    w, h, depth, ctype, _, _, interlace = struct.unpack('>IIBBBBB', chunks[b'IHDR'])
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ctype]
    if depth != 8 or interlace:
        sys.exit(f'{path}: only 8-bit, non-interlaced PNGs')
    bpp = channels
    stride = w * bpp
    raw = zlib.decompress(idat)
    rows, prev, i = [], bytearray(stride), 0
    for _ in range(h):
        f = raw[i]
        line = bytearray(raw[i + 1:i + 1 + stride])
        i += 1 + stride
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + b) & 255
            elif f == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif f == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(line)
        prev = line
    pal = chunks.get(b'PLTE', b'')
    out = []
    for line in rows:
        px = []
        for x in range(w):
            if ctype == 3:
                k = line[x]
                px.append(tuple(pal[k * 3:k * 3 + 3]))
            elif ctype in (0, 4):
                g = line[x * bpp]
                px.append((g, g, g))
            else:
                px.append(tuple(line[x * bpp:x * bpp + 3]))
        out.append(px)
    return w, h, out


def kmeans(pixels, k):
    """k colours for the pixels, starting from colours spread through them
    by brightness."""
    distinct = sorted(set(pixels), key=lambda c: c[0] * 2 + c[1] * 5 + c[2])
    if len(distinct) <= k:
        return distinct
    centres = [distinct[(len(distinct) - 1) * i // (k - 1)] for i in range(k)]
    for _ in range(50):
        groups = [[] for _ in centres]
        for c in pixels:
            j = min(range(len(centres)), key=lambda n: sum((c[m] - centres[n][m]) ** 2 for m in range(3)))
            groups[j].append(c)
        new = [tuple(round(sum(c[m] for c in g) / len(g)) for m in range(3)) if g else centres[n]
               for n, g in enumerate(groups)]
        if new == centres:
            break
        centres = new
    return centres


def main():
    src, dst = sys.argv[1:3]
    w, h, rows = read_png(src)
    if (w, h) != (32, 32):
        sys.exit(f'{src}: the icon must be 32x32')
    colours = kmeans([c for r in rows for c in r], 15)
    palette = [(255, 0, 255)] + colours + [(0, 0, 0)] * (15 - len(colours))

    def nearest(c):
        return 1 + min(range(len(colours)), key=lambda n: sum((c[m] - colours[n][m]) ** 2 for m in range(3)))

    pixels = b''
    for r in reversed(rows):                    # BMP rows go bottom up
        idx = [nearest(c) for c in r]
        pixels += bytes(idx[x] << 4 | idx[x + 1] for x in range(0, 32, 2))
    pal = b''.join(bytes((b, g, r, 0)) for r, g, b in palette)
    header = struct.pack('<IiiHHIIiiII', 40, 32, 32, 1, 4, 0, len(pixels), 2835, 2835, 16, 16)
    offset = 14 + len(header) + len(pal)
    with open(dst, 'wb') as f:
        f.write(b'BM' + struct.pack('<IHHI', offset + len(pixels), 0, 0, offset))
        f.write(header + pal + pixels)


if __name__ == '__main__':
    main()
