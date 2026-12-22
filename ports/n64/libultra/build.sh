#!/bin/sh
# Builds the libultra N64 ROM (personal use only; see README.md) in a
# Docker image made from ports/n64/libultra/Dockerfile and a clone of
# n64sdkmod (N64SDKMOD, by default ~/Claude/n64-sdk/n64sdkmod).  Arguments
# are passed to make, for example
#     ports/n64/libultra/build.sh          build-n64u/meritous-libultra.z64
#     ports/n64/libultra/build.sh clean
set -e
cd "$(dirname "$0")/../../.."
IMAGE=${N64_LIBULTRA_IMAGE:-meritous-libultra}
SDK=${N64SDKMOD:-$HOME/Claude/n64-sdk/n64sdkmod}
if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
	docker build --platform linux/amd64 -t "$IMAGE" -f ports/n64/libultra/Dockerfile "$SDK" >&2
fi
exec docker run --rm --platform linux/amd64 -v "$PWD":/src -w /src "$IMAGE" \
	sh -c 'make -f Makefile.n64-libultra -j"$(nproc)" "$@"' make "$@"
