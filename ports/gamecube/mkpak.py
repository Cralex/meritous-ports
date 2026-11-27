#!/usr/bin/env python3
"""mkpak.py <out.pak> <name>=<file> ... - packs the game's data into one
archive, which the GameCube build links into the program (gc_sys.c finds
files in it by name).

Format (big-endian, like the GameCube):
  "MPAK", u32 count, then count entries of
    64 bytes  name, NUL-padded ("dat/i/title.png")
    u32       offset of the data from the start of the archive
    u32       size
  then the files, each starting on a 32-byte boundary.
"""
import struct
import sys


def main():
    out = sys.argv[1]
    files = []
    for arg in sys.argv[2:]:
        name, path = arg.split('=', 1)
        if len(name.encode()) >= 64:
            sys.exit(f'{name}: name too long')
        files.append((name, open(path, 'rb').read()))
    files.sort()

    offset = 8 + len(files) * 72
    index, blobs = b'', b''
    for name, data in files:
        pad = -(offset + len(blobs)) % 32
        blobs += bytes(pad)
        index += name.encode().ljust(64, b'\0') + struct.pack('>II', offset + len(blobs), len(data))
        blobs += data
    with open(out, 'wb') as f:
        f.write(b'MPAK' + struct.pack('>I', len(files)) + index + blobs)


if __name__ == '__main__':
    main()
