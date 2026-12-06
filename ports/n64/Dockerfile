# The N64 build environment: libdragon's toolchain image (GCC 14.2 for the
# VR4300; built for x86-64 only, so Docker runs it under emulation on an
# ARM Mac), with libdragon itself built from a pinned commit of its trunk.
# ports/n64/build.sh builds this image the first time it runs.
#
# libdragon gives the program a 64 KB stack at the top of memory.  The game
# keeps arrays of up to 80 KB on the stack (ActivateRand in demon.c, the
# dungeon generator's queue in mapgen.c), so the stack is made 256 KB.
FROM --platform=linux/amd64 ghcr.io/anacierdem/libdragon@sha256:c5e518a7c303f35f030092b3e5bffa0a1a25e904b6f4730a657aa5369d1864bb
ARG LIBDRAGON_COMMIT=e356bf3f56f7afbf7e5246329562f145965cfdfc
RUN git clone https://github.com/DragonMinded/libdragon /tmp/libdragon \
 && cd /tmp/libdragon && git checkout -q $LIBDRAGON_COMMIT \
 && grep -q '^#define STACK_SIZE 0x10000$' src/system.c \
 && sed -i 's/^#define STACK_SIZE 0x10000$/#define STACK_SIZE 0x40000/' src/system.c \
 && make -j"$(nproc)" install tools-install \
 && rm -rf /tmp/libdragon
