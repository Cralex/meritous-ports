#!/bin/sh
# Builds the PS2 version in the ps2dev/ps2dev Docker image, which has the
# EE toolchain, ps2sdk, gsKit and the drivers.  Arguments are passed to
# make, for example
#     ports/ps2/build.sh             build-ps2/meritous.elf
#     ports/ps2/build.sh clean
# Set PS2_SDK_IMAGE to use a different image.
set -e
cd "$(dirname "$0")/../.."
IMAGE=${PS2_SDK_IMAGE:-ps2dev/ps2dev}
exec docker run --rm -v "$PWD":/src -w /src "$IMAGE" \
	sh -c 'apk add --no-cache python3 make >/dev/null 2>&1 || true; make -f Makefile.ps2 -j"$(nproc)" "$@"' make "$@"
