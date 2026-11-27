#!/bin/sh
# run.sh [script] - runs the PS2 build in PCSX2.
#
#   PS2_BIOS=<bios.bin> ports/ps2/test/run.sh TEST.TXT
#       Builds build-ps2/meritous-test.elf with the script in it, runs it
#       in PCSX2, and copies the game's log (MERITOUS.LOG) and its
#       screenshots to build-ps2/test-out.
#
# PCSX2 needs a BIOS dumped from a PS2: PS2_BIOS names the file.  PCSX2
# gets a data folder of its own, build-ps2/pcsx2-data (settings, the BIOS,
# memory cards, logs), so tests never touch your own PCSX2 set-up or
# saves; its memory card is kept between runs, so one run can save and the
# next continue.  PCSX2 sets the program (default: the macOS app in
# /Applications); TIMEOUT (seconds, default 300) stops a run that hangs.
set -e
cd "$(dirname "$0")/../../.."
SCRIPT=${1:?usage: PS2_BIOS=<bios.bin> run.sh <script>}
BIOS=${PS2_BIOS:?set PS2_BIOS to a PS2 BIOS file}
PCSX2=${PCSX2:-/Applications/PCSX2.app/Contents/MacOS/PCSX2}
D=$PWD/build-ps2/pcsx2-data
OUT=build-ps2/test-out

ports/ps2/build.sh test-elf TEST_SCRIPT="$SCRIPT" >/dev/null

# PCSX2 keeps its data in a PCSX2 folder inside the data path.
R=$D/PCSX2
mkdir -p "$R/bios" "$R/inis" "$R/memcards" "$R/logs"
cp "$BIOS" "$R/bios/"
cat > "$R/inis/PCSX2.ini" <<INI
[UI]
SettingsVersion = 1
SetupWizardIncomplete = false
ConfirmShutdown = false
StartFullscreen = false
[Folders]
Bios = bios
MemoryCards = memcards
Logs = logs
[Filenames]
BIOS = $(basename "$BIOS")
[EmuCore]
EnableFastBoot = true
[Logging]
EnableSystemConsole = false
EnableFileLogging = true
EnableTimestamps = false
EnableEEConsole = true
EnableIOPConsole = true
[MemoryCards]
Slot1_Enable = true
Slot1_Filename = Mcd001.ps2
Slot2_Enable = false
[SPU2/Output]
OutputModule = nullout
INI
rm -rf "$OUT" "$D/emulog.txt"
mkdir -p "$OUT"

"$PCSX2" -datapath "$D" -batch -nogui -fastboot -logfile "$D/emulog.txt" -- "$PWD/build-ps2/meritous-test.elf" >/dev/null 2>&1 &
PID=$!
n=0
while kill -0 $PID 2>/dev/null; do
	if grep -q "meritous: exit" "$D/emulog.txt" 2>/dev/null; then break; fi
	n=$((n + 1))
	if [ $n -gt "${TIMEOUT:-300}" ]; then echo "timed out after ${TIMEOUT:-300} s" >&2; break; fi
	perl -e 'select(undef, undef, undef, 1)'
done
perl -e 'select(undef, undef, undef, 1)'
kill $PID 2>/dev/null || true
wait $PID 2>/dev/null || true

cp "$D/emulog.txt" "$OUT/pcsx2.log" 2>/dev/null || true
tr -d '\r' < "$OUT/pcsx2.log" > "$OUT/MERITOUS.LOG"
python3 -I ports/dreamcast/shots.py "$OUT/MERITOUS.LOG" "$OUT" >/dev/null
grep -v '^shot ' "$OUT/MERITOUS.LOG" > "$OUT/MERITOUS.LOG.tmp" && mv "$OUT/MERITOUS.LOG.tmp" "$OUT/MERITOUS.LOG"
ls "$OUT"
