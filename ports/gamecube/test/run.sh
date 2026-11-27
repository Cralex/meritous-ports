#!/bin/sh
# run.sh [script] - runs the GameCube build in Dolphin.
#
#   ports/gamecube/test/run.sh
#       Opens build-gc/meritous.dol in Dolphin, to play.
#   ports/gamecube/test/run.sh TEST.TXT
#       Builds build-gc/meritous-test.dol with the script in it, runs it
#       without a window or sound output, and copies the game's log
#       (MERITOUS.LOG), its screenshots and the sound it played
#       (sound.wav) to build-gc/test-out.
#
# Dolphin gets a user folder of its own, build-gc/dolphin-user (settings,
# memory cards, logs), so tests never touch your own Dolphin set-up or
# saves; its memory cards are kept between runs, so one run can save and
# the next continue.  DOLPHIN sets the Dolphin program (default: the macOS
# app in /Applications); TIMEOUT (seconds, default 300) stops a run that
# hangs; DOLPHIN_ARGS adds options (such as -C settings) to the Dolphin
# command line.
set -e
cd "$(dirname "$0")/../../.."
SCRIPT=$1
DOLPHIN=${DOLPHIN:-/Applications/Dolphin.app/Contents/MacOS/Dolphin}
U=build-gc/dolphin-user
OUT=build-gc/test-out

if [ -z "$SCRIPT" ]; then
	exec "$DOLPHIN" -e build-gc/meritous.dol
fi

ports/gamecube/build.sh test-dol TEST_SCRIPT="$SCRIPT" >/dev/null

mkdir -p "$U/Config"
cat > "$U/Config/Dolphin.ini" <<INI
[Analytics]
PermissionAsked = True
Enabled = False
[Interface]
ConfirmStop = False
UsePanicHandlers = False
[DSP]
Backend = No Audio Output
DumpAudio = True
INI
cat > "$U/Config/Logger.ini" <<INI
[Options]
Verbosity = 5
WriteToFile = True
WriteToConsole = False
WriteToWindow = False
[Logs]
OSREPORT = True
OSREPORT_HLE = True
INI
rm -rf "$U/Logs" "$U/Dump" "$OUT"
mkdir -p "$OUT"

"$DOLPHIN" -u "$U" -b ${DOLPHIN_VIDEO:+-v "$DOLPHIN_VIDEO"} $DOLPHIN_ARGS -e build-gc/meritous-test.dol >/dev/null 2>&1 &
PID=$!
n=0
while kill -0 $PID 2>/dev/null; do
	if grep -q "meritous: exit" "$U/Logs/dolphin.log" 2>/dev/null; then break; fi
	n=$((n + 1))
	if [ $n -gt "${TIMEOUT:-300}" ]; then echo "timed out after ${TIMEOUT:-300} s" >&2; break; fi
	perl -e 'select(undef, undef, undef, 1)'
done
perl -e 'select(undef, undef, undef, 1)'
kill $PID 2>/dev/null || true
wait $PID 2>/dev/null || true

# The game's own lines, without Dolphin's time and source prefix.
sed -n 's/^.*\[OSREPORT[A-Z_]*\]: //p' "$U/Logs/dolphin.log" | tr -d '\r' > "$OUT/MERITOUS.LOG"
python3 -I ports/dreamcast/shots.py "$OUT/MERITOUS.LOG" "$OUT" >/dev/null
# dspdump.wav is what the audio interface played (dtkdump.wav, disc
# streaming, is unused).
find "$U/Dump" -name '*dspdump.wav' -exec cp {} "$OUT/sound.wav" \; 2>/dev/null || true
grep -v '^shot ' "$OUT/MERITOUS.LOG" > "$OUT/MERITOUS.LOG.tmp" && mv "$OUT/MERITOUS.LOG.tmp" "$OUT/MERITOUS.LOG"
ls "$OUT"
