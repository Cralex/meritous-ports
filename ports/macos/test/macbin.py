#!/usr/bin/env python3
"""macbin.py <file.bin> <destination> - unpacks a MacBinary file onto an
HFS+ volume mounted on a Mac host (macOS keeps resource forks and Finder
info there): the data fork goes to <destination>, the resource fork to
<destination>/..namedfork/rsrc, and the type, creator and Finder flags to
the Finder info.  Used to install builds onto the emulated Mac's disk."""
import os
import subprocess
import sys


def main():
    src, dst = sys.argv[1], sys.argv[2]
    data = open(src, 'rb').read()
    if len(data) < 128 or data[0] != 0 or data[74] != 0:
        sys.exit(f'{src}: not a MacBinary file')
    ftype, creator = data[65:69], data[69:73]
    dlen = int.from_bytes(data[83:87], 'big')
    rlen = int.from_bytes(data[87:91], 'big')
    dstart = 128
    rstart = dstart + (dlen + 127) // 128 * 128
    with open(dst, 'wb') as f:
        f.write(data[dstart:dstart + dlen])
    with open(os.path.join(dst, '..namedfork', 'rsrc'), 'wb') as f:
        f.write(data[rstart:rstart + rlen])
    # Finder flags: the high byte at 73, the low byte (MacBinary II) at 101.
    # "Has been inited" is cleared so that the Finder reads the bundle.
    flags = (data[73] << 8 | data[101]) & ~0x0100
    finder_info = ftype + creator + flags.to_bytes(2, 'big') + bytes(22)
    subprocess.run(['xattr', '-wx', 'com.apple.FinderInfo', finder_info.hex(), dst], check=True)


if __name__ == '__main__':
    main()
