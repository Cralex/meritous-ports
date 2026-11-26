/*
 * dos_compat.h - included ahead of every game source file in the DOS build
 * (gcc -include).
 *
 * Sound is mixed on the game's own thread (dos_sb.c), so it needs
 * port_audio_pump() to be called well within its 70 ms lead.  Saving and
 * loading compress or expand about 600 KB a byte at a time with gzputc and
 * gzgetc, and the game only updates its progress bar every few thousand
 * records, so on slower machines the music broke up while a save was being
 * written.  These wrappers pump the audio every 2 KB.
 */
#ifndef MERITOUS_DOS_COMPAT_H
#define MERITOUS_DOS_COMPAT_H

#include <zlib.h>

int dos_gzputc(gzFile file, int c);
int dos_gzgetc(gzFile file);

#undef gzputc
#undef gzgetc
#define gzputc dos_gzputc
#define gzgetc dos_gzgetc

#endif
