#!/usr/bin/env python3
"""mkicon.py <title.png> <icon.png> - makes the Homebrew Channel's 128x48
icon for the Wii port: the logo from the top of the game's title screen,
coloured as the title screen colours it (SetTitlePalette2 in levelblit.c,
once it has settled).

title.png is an 8-bit greyscale PNG; only the standard library is used, so
this runs in the devkitpro/devkitppc image."""
import math
import struct
import sys
import zlib

W, H = 128, 48
CROP_W, CROP_H = 640, 240   # the logo, above the menu


def read_grey_png(path):
    data = open(path, 'rb').read()
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        sys.exit(f'{path}: not a PNG')
    pos, idat = 8, b''
    while pos < len(data):
        length, kind = struct.unpack('>I4s', data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b'IHDR':
            w, h, depth, ctype, _, _, interlace = struct.unpack('>IIBBBBB', body)
        elif kind == b'IDAT':
            idat += body
    if depth != 8 or ctype != 0 or interlace:
        sys.exit(f'{path}: expected an 8-bit greyscale PNG')
    raw = zlib.decompress(idat)
    rows, prev = [], bytearray(w)
    for y in range(h):
        f = raw[y * (w + 1)]
        line = bytearray(raw[y * (w + 1) + 1:(y + 1) * (w + 1)])
        for i in range(w):
            a = line[i - 1] if i else 0
            b = prev[i]
            c = prev[i - 1] if i else 0
            if f == 1: line[i] = (line[i] + a) & 255
            elif f == 2: line[i] = (line[i] + b) & 255
            elif f == 3: line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(line)
        prev = line
    return w, h, rows


def title_colour(v):
    ip = v / 255.0
    r = (math.cos(ip * math.pi / 2 + math.pi) + 1) * 255
    g = (math.sin(ip * math.pi / 2) * 255 + v) / 2
    b = math.sin(ip * math.pi / 2) * 255
    return bytes((int(r), int(g), int(b)))


def main():
    w, h, rows = read_grey_png(sys.argv[1])
    out = b''
    for y in range(H):
        out += b'\0'   # filter: none
        y0, y1 = y * CROP_H // H, (y + 1) * CROP_H // H
        for x in range(W):
            x0, x1 = x * CROP_W // W, (x + 1) * CROP_W // W
            total = sum(rows[sy][sx] for sy in range(y0, y1) for sx in range(x0, x1))
            out += title_colour(total // ((y1 - y0) * (x1 - x0)))

    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body))

    png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', W, H, 8, 2, 0, 0, 0))
    png += chunk(b'IDAT', zlib.compress(out, 9)) + chunk(b'IEND', b'')
    open(sys.argv[2], 'wb').write(png)


if __name__ == '__main__':
    main()
