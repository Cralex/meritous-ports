#!/bin/sh
# mkdisk.sh <image> <app.bin> - makes an HFS disk image holding a "Meritous"
# folder with the application (MacBinary, so its resources survive) and the
# game's dat/ folder.  Uses hfsutils (hformat, hmount, hcopy...), from $HFS
# if set.  Run from the top of the source tree.
set -e
IMAGE=$1
APP=$2
H=${HFS:+$HFS/}

# The data plus 2 MB for the application and the file system.
KB=$(( $(du -sk dat | cut -f1) + 2048 ))
rm -f "$IMAGE"
dd if=/dev/zero of="$IMAGE" bs=1024 count=$KB 2>/dev/null
${H}hformat -l Meritous "$IMAGE" >/dev/null
${H}hmount "$IMAGE" >/dev/null
${H}hmkdir :Meritous
${H}hcopy -m "$APP" :Meritous:Meritous
find dat -type d | while read -r d; do
	${H}hmkdir ":Meritous:$(echo "$d" | tr / :)"
done
find dat -type f | while read -r f; do
	${H}hcopy -r "$f" ":Meritous:$(echo "$f" | tr / :)"
done
${H}humount
