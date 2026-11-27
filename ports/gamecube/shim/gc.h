/* gc.h - declarations shared between the GameCube backend files. */
#ifndef MERITOUS_GC_H
#define MERITOUS_GC_H

#include <stddef.h>

/* gc_sys.c: the game's data, built into the program (see mkpak.py). */
const void *gc_data_find(const char *path, size_t *size);
extern int gc_test_mode;            /* a test script is running */

/* gc_video.c */
void gc_video_init(void);           /* the display, before anything is shown */
void gc_video_shutdown(void);

/* gc_audio.c */
extern unsigned long gc_audio_underruns;
extern int gc_audio_peak;

#endif
