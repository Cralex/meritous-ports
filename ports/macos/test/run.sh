#!/bin/sh
# run.sh [script] - installs the current build on an emulated Mac's disk and
# boots it in QEMU.  macOS host only (it mounts the Mac OS 9 disk, an HFS+
# volume, with hdiutil).
#
#   MAC_DISK=<image> ports/macos/test/run.sh
#       Puts build-mac/Meritous.bin and dat/ in "Macintosh HD:Meritous" and
#       boots the Mac, so the game can be started by hand.
#   MAC_DISK=<image> ports/macos/test/run.sh TEST.TXT
#       Also puts the script there as TEST.TXT, and "Launch Meritous" in
#       Startup Items, so the game runs it as soon as the Mac starts; at the
#       end the game switches the Mac off.  MERITOUS.LOG and any SHOTnn.BMP
#       are then copied to build-mac/test-out.
#
# MAC_DISK is a raw disk image with Mac OS 8.6-9.2 installed on a volume
# named "Macintosh HD".  QEMU_SCREEN sets the emulated screen (default
# 1024x768x32); HEADLESS=1 runs without a window; TIMEOUT (seconds, default
# 300) stops a test run that hangs.  While it runs, QEMU's monitor is on
# the socket build-mac/qemu-monitor.sock (for example, "screendump x.ppm").
set -e
cd "$(dirname "$0")/../../.."
DISK=${MAC_DISK:?set MAC_DISK to the Mac OS 9 disk image}
SCRIPT=$1
OUT=build-mac/test-out
M=ports/macos/test

attach() {
	VOL=$(hdiutil attach -imagekey diskimage-class=CRawDiskImage -nobrowse -noautoopen "$DISK" \
	      | awk -F'\t' '/Apple_HFS/ { print $NF }' | sed 's/^ *//')
	[ -d "$VOL" ] || { echo "could not mount $DISK" >&2; exit 1; }
}
detach() { hdiutil detach -quiet "$VOL"; }

attach
GAME="$VOL/Meritous"
STARTUP="$VOL/System Folder/Startup Items/Launch Meritous"
# Replace the application and data; keep the saved game.
mkdir -p "$GAME"
rm -rf "$GAME/Meritous" "$GAME/dat" "$GAME"/SHOT*.BMP "$GAME/MERITOUS.LOG"
python3 -I $M/macbin.py build-mac/Meritous.bin "$GAME/Meritous"
cp -R dat "$GAME/dat"
if [ -n "$SCRIPT" ]; then
	cp "$SCRIPT" "$GAME/TEST.TXT"
	python3 -I $M/macbin.py build-mac/LaunchMeritous.bin "$STARTUP"
else
	rm -f "$STARTUP"
fi
detach

DISPLAY_OPT=
[ -n "$HEADLESS" ] && DISPLAY_OPT="-display none"
qemu-system-ppc -M mac99,via=pmu -m 512 -g "${QEMU_SCREEN:-1024x768x32}" $DISPLAY_OPT \
	-drive file="$DISK",format=raw,media=disk -boot c -prom-env 'auto-boot?=true' \
	-monitor unix:build-mac/qemu-monitor.sock,server,nowait &
QEMU=$!

if [ -z "$SCRIPT" ]; then
	wait $QEMU
	exit 0
fi

# Wait for the game to switch the Mac off, or give up.
n=0
while kill -0 $QEMU 2>/dev/null; do
	n=$((n + 1))
	if [ $n -gt "${TIMEOUT:-300}" ]; then
		echo "timed out after ${TIMEOUT:-300} s" >&2
		kill $QEMU
		sleep 2
		break
	fi
	sleep 1
done

attach
rm -rf "$OUT"
mkdir -p "$OUT"
cp "$GAME"/MERITOUS.LOG "$OUT"/ 2>/dev/null || echo "no MERITOUS.LOG" >&2
cp "$GAME"/SHOT*.BMP "$OUT"/ 2>/dev/null || true
rm -f "$STARTUP" "$GAME/TEST.TXT"
detach
ls "$OUT"
