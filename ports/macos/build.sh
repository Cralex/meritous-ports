#!/bin/sh
# Builds the classic Mac OS version in the ghcr.io/autc04/retro68 Docker
# image, which has Retro68's PowerPC toolchain and hfsutils.  Arguments are
# passed to make, for example
#     ports/macos/build.sh            build-mac/Meritous.dsk
#     ports/macos/build.sh clean
# Set RETRO68_IMAGE to use a different image.
set -e
cd "$(dirname "$0")/../.."
IMAGE=${RETRO68_IMAGE:-ghcr.io/autc04/retro68:latest}
exec docker run --rm --platform linux/amd64 -v "$PWD":/src -w /src "$IMAGE" \
	bash -c 'make -f Makefile.macos -j"$(nproc)" "$@"' make "$@"
