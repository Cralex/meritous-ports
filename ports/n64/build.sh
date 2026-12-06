#!/bin/sh
# Builds the N64 prototype with libdragon, in a Docker image made from
# ports/n64/Dockerfile (built the first time, which takes a few minutes).
# Arguments are passed to make, for example
#     ports/n64/build.sh             build-n64/meritous.z64
#     ports/n64/build.sh clean
# Set N64_SDK_IMAGE to use a different image.
set -e
cd "$(dirname "$0")/../.."
IMAGE=${N64_SDK_IMAGE:-meritous-libdragon}
if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
	docker build --platform linux/amd64 -t "$IMAGE" ports/n64 >&2
fi
exec docker run --rm --platform linux/amd64 -v "$PWD":/src -w /src "$IMAGE" \
	sh -c 'make -f Makefile.n64 -j"$(nproc)" "$@"' make "$@"
