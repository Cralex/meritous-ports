/*
 * ps2_compat.h - included ahead of the game's and the common shim's source
 * files in the PS2 build (gcc -include).
 *
 * The game's data (dat/) is built into the program and read from memory;
 * any other file (the saved game) goes in the game's folder on the memory
 * card in slot 1 (ps2_sys.c).  A save is written under a temporary name
 * and renamed when it's complete, so an interrupted save keeps the old one.
 */
#ifndef MERITOUS_PS2_COMPAT_H
#define MERITOUS_PS2_COMPAT_H

#include <stdio.h>
#include <zlib.h>

FILE  *ps2_fopen(const char *path, const char *mode);
gzFile ps2_gzopen(const char *path, const char *mode);
int    ps2_gzclose(gzFile f);

#define fopen   ps2_fopen
#define gzopen  ps2_gzopen
#define gzclose ps2_gzclose

#endif
