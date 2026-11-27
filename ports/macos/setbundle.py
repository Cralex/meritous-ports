#!/usr/bin/env python3
"""setbundle.py <file.bin> - sets the Finder's "has bundle" flag in a
MacBinary file's header and updates the header's checksum.  Retro68's Rez
can't set Finder flags, and without this flag the Finder ignores the
application's BNDL resource and shows a generic icon."""
import sys

HAS_BUNDLE = 0x20   # kHasBundle (0x2000): the high byte of the Finder flags


def crc16(data):
    crc = 0
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else crc << 1
            crc &= 0xFFFF
    return crc


def main():
    path = sys.argv[1]
    with open(path, 'r+b') as f:
        header = bytearray(f.read(128))
        if len(header) < 128 or header[0] != 0 or header[74] != 0:
            sys.exit(f'{path}: not a MacBinary file')
        header[73] |= HAS_BUNDLE          # Finder flags, high byte
        header[124:126] = crc16(header[:124]).to_bytes(2, 'big')
        f.seek(0)
        f.write(header)


if __name__ == '__main__':
    main()
