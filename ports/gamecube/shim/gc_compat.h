/*
 * gc_compat.h - included ahead of the game's and the common shim's source
 * files in the GameCube build (gcc -include).
 *
 * The GameCube has no file system the game can use: its data (dat/) is
 * built into the program, and fopen() reads it from memory (gc_sys.c).
 * Saved games go to a memory card (gc_save.c), not files.
 */
#ifndef MERITOUS_GC_COMPAT_H
#define MERITOUS_GC_COMPAT_H

#include <stdio.h>

FILE *gc_fopen(const char *path, const char *mode);

#define fopen gc_fopen

#endif
