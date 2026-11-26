/*
 * port.h - the interface between the shared SDL replacement in
 * ports/common/shim and each platform backend (ports/<platform>/shim).
 *
 * The common code provides surfaces and blits, the sound mixer and music
 * player, image loading, the event queue and the test script reader.  A
 * backend provides the screen, sound output, input, timing and start-up.
 */
#ifndef MERITOUS_PORT_H
#define MERITOUS_PORT_H

#include "SDL.h"

/* ------------------------------------------------------------------ */
/* Provided by the common code */

/* events.c */
void port_set_error(const char *fmt, ...);
void port_push_event(const SDL_Event *e);
void port_push_key(SDLKey sym, int down);
int  port_pop_event(SDL_Event *e);     /* 1 if an event was taken */

/* surface.c */
extern SDL_Surface *port_screen;   /* the backend sets this; it is never freed */
SDL_Surface *port_create_surface(int w, int h);
int port_save_bmp(SDL_Surface *s, const SDL_Color *pal, const char *file);

/* mixer.c: the backend calls port_mix() for each block of output.  It
 * fills n frames, as 16-bit signed stereo (stereo16) or 8-bit unsigned
 * mono, in the format the backend chose in port_audio_start(). */
void port_mix(void *out, int frames);

/* test.c: scripted input.  Returns 1 and fills *e when a key event is due. */
int port_test_poll(SDL_Event *e);

/* ------------------------------------------------------------------ */
/* Provided by each backend */

/* Sound output.  port_audio_start() opens the device and returns 1 with the
 * output rate and format, or 0 to run silently.  Until port_audio_stop(),
 * the backend calls port_mix() to fill its buffer, either from
 * port_audio_pump() (called often from the game thread) or from a thread of
 * its own, in which case port_audio_lock() and port_audio_unlock() must
 * keep the game thread and the mixer apart. */
int  port_audio_start(int *rate, int *stereo16);
void port_audio_stop(void);
void port_audio_pump(void);
void port_audio_lock(void);
void port_audio_unlock(void);

/* Input: called from SDL_PollEvent; pushes key events with port_push_key. */
void port_input_poll(void);

/* Test hooks (used by test.c). */
const char *port_test_script(void);         /* script file name, or NULL */
int  port_save_displayed(const char *file); /* screen with the palette on display */
long port_video_verify(void);               /* bytes on display differing from the frame */
const char *port_video_info(void);          /* how frames are presented */
void port_test_command(char cmd, int arg); /* platform-specific commands */
extern unsigned long port_frames_shown;
extern unsigned long port_frame_hist[64];   /* intervals between frames, in ms */

#endif
