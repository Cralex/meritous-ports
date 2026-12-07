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
SDL_Surface *port_surface_from(int w, int h, void *pixels);   /* takes the malloc'd pixels */
unsigned char **port_img_load_rows(const char *file, int *w, int *h);          /* image.c: a PNG's rows, each a block */
void port_img_free_rows(unsigned char **rows, int h);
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

/* Drawing by a graphics chip (PORT_HWBLIT, defined by a backend that has
 * one).  Between port_hw_begin() and port_hw_end(), which the game calls
 * around drawing the map (DrawLevel, MERITOUS_PORT_HWBLIT), fills of the
 * screen and blits to it without a colour key go to the backend, which may
 * only queue them: nothing may touch the screen's pixels until
 * port_hw_end() has returned.  The rectangles are already clipped.
 * port_hw_begin() is told the map's horizontal scroll (its tiles lie on a
 * 32-pixel grid moved by it), and may move the screen's pixels within
 * their buffer (screen->pixels) for the frame. */
#ifdef PORT_HWBLIT
extern int port_hw_active;
void port_hw_begin(int scroll_x);
void port_hw_end(void);
void port_hw_fill(int x, int y, int w, int h, Uint8 color);
void port_hw_blit(SDL_Surface *src, int sx, int sy, int w, int h, int dx, int dy);
#endif

/* Test hooks (used by test.c). */
const char *port_test_script(void);         /* script file name, or NULL */
int  port_save_displayed(const char *file); /* screen with the palette on display */
long port_video_verify(void);               /* bytes on display differing from the frame */
const char *port_video_info(void);          /* how frames are presented */
void port_test_command(char cmd, int arg); /* platform-specific commands */
extern unsigned long port_frames_shown;
extern unsigned long port_frame_hist[64];   /* intervals between frames, in ms */

#endif
