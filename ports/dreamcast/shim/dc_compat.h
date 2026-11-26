/*
 * dc_compat.h - included ahead of every game source file in the Dreamcast
 * build (gcc -include).  The game opens its data as "dat/..." relative to
 * the current directory, which is the disc (/cd).  Anything else it might
 * write (such as screenshots or a recording) can't go there, so these
 * wrappers send every relative path outside dat/ to the RAM disk (dc_sys.c).
 * Saved games don't use files: they go to a VMU (dc_save.c).
 */
#ifndef MERITOUS_DC_COMPAT_H
#define MERITOUS_DC_COMPAT_H

#include <stdio.h>
#include <zlib.h>

FILE  *dc_fopen(const char *path, const char *mode);
gzFile dc_gzopen(const char *path, const char *mode);

#define fopen  dc_fopen
#define gzopen dc_gzopen

#endif
