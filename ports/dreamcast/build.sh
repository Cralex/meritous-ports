#!/bin/sh
# Builds the Dreamcast version in the kazade/dreamcast-sdk Docker image, which
# has KallistiOS and mkdcdisc.  Arguments are passed to make, for example
#     ports/dreamcast/build.sh            build-dc/meritous.cdi
#     ports/dreamcast/build.sh clean
# Set DC_SDK_IMAGE to use a different image.
set -e
cd "$(dirname "$0")/../.."
IMAGE=${DC_SDK_IMAGE:-kazade/dreamcast-sdk}
exec docker run --rm --platform linux/amd64 -v "$PWD":/src -w /src "$IMAGE" \
	bash -c 'source /opt/toolchains/dc/kos/environ.sh && make -f Makefile.dreamcast -j"$(nproc)" "$@"' make "$@"
