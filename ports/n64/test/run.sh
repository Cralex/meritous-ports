#!/bin/sh
# run.sh [script] - runs the N64 prototype in ares.
#
#   ports/n64/test/run.sh
#       Opens build-n64/meritous.z64 in ares, to play.
#   ports/n64/test/run.sh TEST.TXT
#       Builds build-n64/meritous-test.z64 with the script in it, runs it
#       with the sound muted, and puts the game's log (MERITOUS.LOG) and its
#       screenshots in build-n64/test-out.
#
# ares prints what the game writes to the IS-Viewer (stderr), which is how
# the log gets out.  It runs with the Expansion Pak and keeps running when
# its window isn't in front (Input/Defocus=Allow); the settings are given
# on the command line, so your own ares settings aren't changed.  ARES sets
# the ares program (default: /Applications/ares.app); TIMEOUT (seconds,
# default 300) stops a run that hangs; ARES_ARGS adds options, such as
# --setting Nintendo64/ExpansionPak=false; SAVETYPE=flashram builds the test
# ROM to save in FlashRAM instead of SRAM.
set -e
cd "$(dirname "$0")/../../.."
SCRIPT=$1
ARES=${ARES:-/Applications/ares.app/Contents/MacOS/ares}
OUT=build-n64/test-out
SETTINGS="--setting Nintendo64/ExpansionPak=true --setting Input/Defocus=Allow --no-file-prompt"

if [ -z "$SCRIPT" ]; then
	exec "$ARES" --system "Nintendo 64" $SETTINGS $ARES_ARGS build-n64/meritous.z64
fi

ports/n64/build.sh test-z64 TEST_SCRIPT="$SCRIPT" SAVETYPE="${SAVETYPE:-sram1m}" >/dev/null
rm -rf "$OUT"
mkdir -p "$OUT"

"$ARES" --system "Nintendo 64" $SETTINGS --setting Audio/Mute=true $ARES_ARGS \
	build-n64/meritous-test.z64 > "$OUT/ares.log" 2>&1 &
PID=$!
n=0
while kill -0 $PID 2>/dev/null; do
	if grep -q "meritous: exit" "$OUT/ares.log" 2>/dev/null; then break; fi
	n=$((n + 1))
	if [ $n -gt "${TIMEOUT:-300}" ]; then echo "timed out after ${TIMEOUT:-300} s" >&2; break; fi
	perl -e 'select(undef, undef, undef, 1)'
done
perl -e 'select(undef, undef, undef, 1)'
kill $PID 2>/dev/null || true
wait $PID 2>/dev/null || true

tr -d '\r' < "$OUT/ares.log" > "$OUT/MERITOUS.LOG"
python3 -I ports/dreamcast/shots.py "$OUT/MERITOUS.LOG" "$OUT" >/dev/null
grep -v '^shot ' "$OUT/MERITOUS.LOG" > "$OUT/MERITOUS.LOG.tmp" && mv "$OUT/MERITOUS.LOG.tmp" "$OUT/MERITOUS.LOG"
ls "$OUT"
