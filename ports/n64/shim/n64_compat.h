/*
 * n64_compat.h - included ahead of the game's and the common shim's source
 * files in the N64 build (gcc -include).
 *
 * The game's data (dat/) stays on the cartridge, in libdragon's DragonFS,
 * and fopen() reads it from there (n64_sys.c).  Nothing can be written:
 * games are saved in the compact format (src/savedelta.c), in the
 * cartridge's SRAM (n64_save.c).
 */
#ifndef MERITOUS_N64_COMPAT_H
#define MERITOUS_N64_COMPAT_H

#include <stdio.h>

FILE  *n64_fopen(const char *path, const char *mode);

#define fopen  n64_fopen

/* Rows of blits (ports/common/shim/surface.c), 8 bytes at a time at any
 * alignment (n64_video.c). */
void n64_copy_row(void *dst, const void *src, int n);
#define PORT_COPY_ROW n64_copy_row

#endif
