#!/bin/sh
# Builds the Wii version in devkitPro's devkitpro/devkitppc Docker image,
# which has devkitPPC, libogc, libfat and elf2dol.  Arguments are passed to
# make, for example
#     ports/wii/build.sh             build-wii/meritous-wii.zip
#     ports/wii/build.sh clean
# Set GC_SDK_IMAGE to use a different image.
set -e
cd "$(dirname "$0")/../.."
IMAGE=${GC_SDK_IMAGE:-devkitpro/devkitppc}
exec docker run --rm -v "$PWD":/src -w /src "$IMAGE" \
	sh -c 'make -f Makefile.wii -j"$(nproc)" "$@"' make "$@"
