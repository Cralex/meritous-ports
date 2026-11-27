/*
 * nds_compat.h - included ahead of the game's and the common shim's source
 * files in the DSi build (gcc -include): fopen() reads the data built into
 * the program, and anything else (the saved game) from the save folder on
 * the SD card; a save is written under a temporary name and renamed when
 * it's complete (nds_sys.c).
 */
#ifndef MERITOUS_NDS_COMPAT_H
#define MERITOUS_NDS_COMPAT_H

#include <stdio.h>
#include <zlib.h>

FILE  *nds_fopen(const char *path, const char *mode);
gzFile nds_gzopen(const char *path, const char *mode);
int    nds_gzclose(gzFile f);

#define fopen   nds_fopen
#define gzopen  nds_gzopen
#define gzclose nds_gzclose

/* The blitter's row copy (ports/common/shim/surface.c): newlib's memcpy
 * falls back to bytes when the source and destination are misaligned,
 * which they are whenever the map scrolls by other than 4 pixels. */
void nds_copy_row(void *dst, const void *src, int n);
#define PORT_COPY_ROW nds_copy_row

#endif
