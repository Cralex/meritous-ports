/*
 * wii_compat.h - included ahead of the game's and the common shim's source
 * files in the Wii build (gcc -include).
 *
 * The game's data (dat/) is built into the program and read from memory;
 * any other file (the saved game) goes in the save folder on the SD card or
 * USB drive (wii_sys.c).  A save is written under a temporary name and
 * renamed when it's complete, so an interrupted save keeps the old one.
 */
#ifndef MERITOUS_WII_COMPAT_H
#define MERITOUS_WII_COMPAT_H

#include <stdio.h>
#include <zlib.h>

FILE  *wii_fopen(const char *path, const char *mode);
gzFile wii_gzopen(const char *path, const char *mode);
int    wii_gzclose(gzFile f);

#define fopen   wii_fopen
#define gzopen  wii_gzopen
#define gzclose wii_gzclose

#endif
