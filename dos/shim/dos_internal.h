/* dos_internal.h - shared declarations between the DOS backend files. */
#ifndef MERITOUS_DOS_INTERNAL_H
#define MERITOUS_DOS_INTERNAL_H

#include "SDL.h"

/* dos_sys.c */
void dos_set_error(const char *fmt, ...);
void dos_sys_start(void);      /* keyboard handler, exit hooks, log file */
void dos_shutdown(void);       /* restores the machine; safe to call twice */
void dos_idle(void);           /* called while waiting: pumps audio, yields */

/* dos_video.c */
void dos_video_shutdown(void);
SDL_Surface *dos_create_surface(int w, int h);
int dos_save_displayed(const char *file);  /* screen with its hardware palette */
long dos_video_verify(void);               /* VRAM bytes differing from the frame */
extern unsigned long dos_frames_shown;
const char *dos_video_info(void);
extern unsigned long dos_frame_hist[64];

/* dos_test.c */
int dos_test_poll(SDL_Event *e);

/* dos_audio.c */
void dos_audio_shutdown(void);

#endif
