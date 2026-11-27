#!/bin/sh
# Builds the GameCube version in devkitPro's devkitpro/devkitppc Docker
# image, which has devkitPPC, libogc and elf2dol.  Arguments are passed to
# make, for example
#     ports/gamecube/build.sh             build-gc/meritous.dol
#     ports/gamecube/build.sh clean
# Set GC_SDK_IMAGE to use a different image.
set -e
cd "$(dirname "$0")/../.."
IMAGE=${GC_SDK_IMAGE:-devkitpro/devkitppc}
exec docker run --rm -v "$PWD":/src -w /src "$IMAGE" \
	sh -c 'make -f Makefile.gamecube -j"$(nproc)" "$@"' make "$@"
