#!/usr/bin/env python3
"""mkarchive.py <out> <folder>: the libultra build's data archive (see
lu_sys.c): every file under <folder>, named by its path from there."""
import os, struct, sys

out, root = sys.argv[1], sys.argv[2]
names = []
for d, _, fs in os.walk(root):
    for f in fs:
        names.append(os.path.relpath(os.path.join(d, f), root).replace(os.sep, "/"))
names.sort()
head = 8 + 64 * len(names)
data, table = bytearray(), bytearray()
for n in names:
    b = open(os.path.join(root, n), "rb").read()
    if len(n.encode()) >= 56:
        sys.exit("name too long: " + n)
    off = (head + len(data) + 7) & ~7
    data += bytes(off - head - len(data)) + b
    table += n.encode().ljust(56, b"\0") + struct.pack(">II", off, len(b))
blob = b"MRTA" + struct.pack(">I", len(names)) + table + data
blob += bytes(-len(blob) % 16)
open(out, "wb").write(blob)
