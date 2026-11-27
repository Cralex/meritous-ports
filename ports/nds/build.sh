#!/bin/sh
# Builds the DSi prototype in the devkitpro/devkitarm Docker image, which
# has devkitARM, libnds, calico and ndstool.  Arguments are passed to make,
# for example
#     ports/nds/build.sh             build-nds/meritous.nds
#     ports/nds/build.sh clean
# Set NDS_SDK_IMAGE to use a different image.
set -e
cd "$(dirname "$0")/../.."
IMAGE=${NDS_SDK_IMAGE:-devkitpro/devkitarm}
exec docker run --rm -v "$PWD":/src -w /src "$IMAGE" \
	sh -c 'make -f Makefile.nds -j"$(nproc)" "$@"' make "$@"
