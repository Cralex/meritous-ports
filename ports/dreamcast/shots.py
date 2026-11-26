#!/usr/bin/env python3
"""Rebuilds the screenshots a Dreamcast test run wrote to its log.

The 's' test command (ports/common/shim/test.c) makes the Dreamcast backend
write each screenshot to the serial log as "shot <name> <hex>" lines of
zlib-compressed BMP data.
Usage: shots.py <log file> <output directory>
"""
import os
import sys
import zlib

def main():
    log, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    shots = {}
    with open(log, errors="replace") as f:
        for line in f:
            parts = line.split()
            # A line cut short when the emulator was stopped is skipped.
            if len(parts) == 3 and parts[0] == "shot" and len(parts[2]) % 2 == 0:
                shots.setdefault(parts[1], bytearray()).extend(bytes.fromhex(parts[2]))
    for name, data in shots.items():
        try:
            bmp = zlib.decompress(bytes(data))
        except zlib.error:
            print(name, "incomplete, skipped (the run ended while it was being sent)")
            continue
        with open(os.path.join(out, os.path.basename(name)), "wb") as f:
            f.write(bmp)
        print(name, len(data))

if __name__ == "__main__":
    main()
