/*
 * nds_compat.h - included ahead of the game's and the common shim's source
 * files in the DSi prototype (gcc -include): fopen() reads the data built
 * into the program (nds_sys.c).
 */
#ifndef MERITOUS_NDS_COMPAT_H
#define MERITOUS_NDS_COMPAT_H

#include <stdio.h>

FILE *nds_fopen(const char *path, const char *mode);

#define fopen nds_fopen

/* The blitter's row copy (ports/common/shim/surface.c): newlib's memcpy
 * falls back to bytes when the source and destination are misaligned,
 * which they are whenever the map scrolls by other than 4 pixels. */
void nds_copy_row(void *dst, const void *src, int n);
#define PORT_COPY_ROW nds_copy_row

#endif
