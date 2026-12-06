#!/bin/sh
# run.sh <script> - runs the DSi prototype in melonDS, in DSi mode.
#
#   DSI_FILES=<folder> ports/nds/test/run.sh TEST.TXT
#       Builds build-nds/meritous-test.nds with the script in it, runs it in
#       melonDS, and copies the game's log (MERITOUS.LOG) and screenshots to
#       build-nds/test-out.
#
# DSI_FILES is a folder holding dsi_bios7.bin, dsi_bios9.bin,
# dsi_firmware.bin and dsi_nand.bin, dumped from your own DSi or 3DS.  The
# NAND is copied to build-nds/melonds once, and melonDS uses the copy.
#
# melonDS has a single settings file, so the run saves it, switches it to
# DSi mode with these files and an SD card image of its own
# (build-nds/melonds/dsisd.bin, kept between runs), and puts it back
# afterwards.  Don't use melonDS
# while a test runs.  The speed limit is turned off: emulated time follows
# emulated cycles, so the timings don't depend on the host.  MELONDS sets
# the program (default: the macOS app in /Applications); TIMEOUT (seconds,
# default 300) stops a run that hangs.  MUSIC=rom builds the test ROM with
# the music in it (Makefile.nds).  DS_MODE=1 runs it on a DS instead, which
# the game refuses.
set -e
cd "$(dirname "$0")/../../.."
SCRIPT=${1:?usage: DSI_FILES=<folder> run.sh <script>}
FILES=${DSI_FILES:?set DSI_FILES to the folder with the DSi BIOS, firmware and NAND}
MELONDS=${MELONDS:-/Applications/melonDS.app/Contents/MacOS/melonDS}
CONF="$HOME/Library/Preferences/melonDS/melonDS.toml"
W=$PWD/build-nds/melonds
OUT=build-nds/test-out

ports/nds/build.sh test-nds TEST_SCRIPT="$SCRIPT" MUSIC="${MUSIC:-sd}" >/dev/null

mkdir -p "$W"
[ -f "$W/dsi_nand.bin" ] || cp "$FILES/dsi_nand.bin" "$W/dsi_nand.bin"

cp "$CONF" "$W/melonDS.toml.saved"
restore() { cp "$W/melonDS.toml.saved" "$CONF"; }
trap restore EXIT INT TERM

python3 -I - "$CONF" "$FILES" "$W" "${DLDI_FOLDER:-}" "${DS_MODE:-}" <<'EOF'
# Sets the keys melonDS needs for a DSi-mode test, section by section.
import os, sys
conf, files, work, dldi, ds_mode = sys.argv[1:6]
want = {
    # A homebrew (DLDI) card, which the game sees as fat:, made from the
    # folder DLDI_FOLDER if it's set.
    "DLDI": {"Enable": "true" if dldi else "false", "FolderSync": "true" if dldi else "false",
             "FolderPath": f'"{os.path.abspath(dldi)}"' if dldi else '""',
             "ImagePath": f'"{work}/dldi.bin"', "ImageSize": "1", "ReadOnly": "false"},
    "": {"LimitFPS": "false"},
    "Emu": {"ConsoleType": "0" if ds_mode else "1", "ExternalBIOSEnable": "false", "DirectBoot": "true"},
    "JIT": {"Enable": "false"},
    "Instance0.Window0": {"ScreenSizing": "0"},     # both screens, the same size
    # An SD card for the DSi, kept between runs (one can save, the next
    # continue).  melonDS 1.1's card doesn't get past calico's SD driver's
    # set-up, so the game finds no SD card; on a DSi or 3DS it does.
    "DSi.SD": {"Enable": "true", "ImagePath": f'"{work}/dsisd.bin"', "ImageSize": "1", "ReadOnly": "false",
               "FolderSync": "false"},
    "DSi": {"BIOS9Path": f'"{files}/dsi_bios9.bin"', "BIOS7Path": f'"{files}/dsi_bios7.bin"',
            "FirmwarePath": f'"{files}/dsi_firmware.bin"', "NANDPath": f'"{work}/dsi_nand.bin"',
            "FullBIOSBoot": "false"},
}
lines, section, seen = open(conf).read().split("\n"), "", set()
for i, line in enumerate(lines):
    s = line.strip()
    if s.startswith("[") and s.endswith("]"):
        section = s[1:-1]
        continue
    key = s.split("=")[0].strip()
    if section in want and key in want[section]:
        lines[i] = f"{key} = {want[section][key]}"
        seen.add((section, key))
missing = [(s, k) for s in want for k in want[s] if (s, k) not in seen]
if missing:
    sys.exit(f"melonDS.toml lacks {missing}")
open(conf, "w").write("\n".join(lines))
EOF

rm -rf "$OUT"
mkdir -p "$OUT"
# melonDS buffers its output when it goes to a file, so it runs on a
# pseudo-terminal, which it writes to line by line; it's stopped once the
# game has finished.
python3 -I - "$MELONDS" build-nds/meritous-test.nds "$OUT/melonds.log" "${TIMEOUT:-300}" <<'EOF'
import os, pty, select, subprocess, sys, time
melonds, rom, log, timeout = sys.argv[1], sys.argv[2], sys.argv[3], float(sys.argv[4])
master, slave = pty.openpty()
p = subprocess.Popen([melonds, rom], stdin=subprocess.DEVNULL, stdout=slave, stderr=slave)
os.close(slave)
end, seen = time.time() + timeout, b""
with open(log, "wb") as out:
    while p.poll() is None:
        if time.time() > end:
            print(f"timed out after {timeout:.0f} s", file=sys.stderr)
            break
        r, _, _ = select.select([master], [], [], 0.5)
        if r:
            try: data = os.read(master, 65536)
            except OSError:
                time.sleep(0.5)
                continue
            out.write(data); out.flush()
            seen = (seen + data)[-4096:]
            if b"meritous: exit" in seen:
                break
    p.terminate()
    try: p.wait(5)
    except subprocess.TimeoutExpired:
        p.kill()
        p.wait()
EOF

tr -d '\r' < "$OUT/melonds.log" > "$OUT/MERITOUS.LOG"
python3 -I ports/dreamcast/shots.py "$OUT/MERITOUS.LOG" "$OUT" >/dev/null
grep -v '^shot ' "$OUT/MERITOUS.LOG" > "$OUT/MERITOUS.LOG.tmp" && mv "$OUT/MERITOUS.LOG.tmp" "$OUT/MERITOUS.LOG"
ls "$OUT"
