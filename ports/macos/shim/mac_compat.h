/*
 * mac_compat.h - included ahead of the game's and the common shim's
 * source files in the classic Mac OS build (gcc -include).
 *
 * The game names its files "dat/i/title.png", relative to its own folder.
 * Retro68's C library hands paths to the File Manager unchanged, and Mac
 * paths separate folders with colons and start a relative path with one,
 * so these wrappers turn "dat/i/title.png" into ":dat:i:title.png".
 *
 * rand(): sound is mixed on the game's own thread, and the game makes long
 * stretches of random choices without drawing anything (building the
 * dungeon, placing its monsters).  mac_rand() tops up the sound queue every
 * so many calls, so the music keeps playing through them on slower Macs.
 */
#ifndef MERITOUS_MAC_COMPAT_H
#define MERITOUS_MAC_COMPAT_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

FILE  *mac_fopen(const char *path, const char *mode);
FILE  *mac_freopen(const char *path, const char *mode, FILE *f);
gzFile mac_gzopen(const char *path, const char *mode);
int    mac_rand(void);
void  *mac_malloc(size_t size);
void  *mac_calloc(size_t n, size_t size);
void  *mac_realloc(void *p, size_t size);
void   mac_free(void *p);
char  *mac_strdup(const char *s);

#define fopen   mac_fopen
#define freopen mac_freopen
#define gzopen  mac_gzopen
#define rand    mac_rand
#define malloc  mac_malloc
#define calloc  mac_calloc
#define realloc mac_realloc
#define free    mac_free
#define strdup  mac_strdup

#endif
