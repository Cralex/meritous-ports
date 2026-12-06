/*
 * n64_compat.h - included ahead of the game's and the common shim's source
 * files in the N64 build (gcc -include).
 *
 * The game's data (dat/) stays on the cartridge, in libdragon's DragonFS,
 * and fopen() reads it from there (n64_sys.c).  The prototype can't save:
 * there is nowhere to write files, and a save the game tries to write
 * shows a notice instead.
 */
#ifndef MERITOUS_N64_COMPAT_H
#define MERITOUS_N64_COMPAT_H

#include <stdio.h>
#include <zlib.h>

FILE  *n64_fopen(const char *path, const char *mode);
gzFile n64_gzopen(const char *path, const char *mode);

#define fopen  n64_fopen
#define gzopen n64_gzopen

#endif
