/*
 * SDL.h - minimal SDL 1.2 compatible API for the DOS (DJGPP) port of Meritous.
 *
 * Implements only the subset of SDL 1.2 that Meritous uses: 8-bit paletted
 * surfaces, color-keyed blits, a 640x480x8 VESA screen, keyboard events and
 * millisecond timing.  See dos/README.md.
 */
#ifndef MERITOUS_DOS_SDL_H
#define MERITOUS_DOS_SDL_H

#include <stdint.h>
/* Real SDL.h pulls these in too, and the game relies on it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint8_t  Uint8;
typedef int8_t   Sint8;
typedef uint16_t Uint16;
typedef int16_t  Sint16;
typedef uint32_t Uint32;
typedef int32_t  Sint32;

/* --- init --- */
#define SDL_INIT_TIMER    0x00000001
#define SDL_INIT_AUDIO    0x00000010
#define SDL_INIT_VIDEO    0x00000020
#define SDL_INIT_JOYSTICK 0x00000200

int  SDL_Init(Uint32 flags);
void SDL_Quit(void);
char *SDL_GetError(void);

/* --- video --- */
#define SDL_SWSURFACE   0x00000000
#define SDL_FULLSCREEN  0x80000000
#define SDL_SRCCOLORKEY 0x00001000
#define SDL_RLEACCEL    0x00004000

#define SDL_LOGPAL  0x01
#define SDL_PHYSPAL 0x02

#define SDL_DISABLE 0
#define SDL_ENABLE  1

typedef struct SDL_Color {
	Uint8 r, g, b, unused;
} SDL_Color;

typedef struct SDL_Palette {
	int ncolors;
	SDL_Color *colors;
} SDL_Palette;

typedef struct SDL_PixelFormat {
	SDL_Palette *palette;
	Uint8 BitsPerPixel;
	Uint8 BytesPerPixel;
	Uint32 colorkey;
} SDL_PixelFormat;

typedef struct SDL_Rect {
	Sint16 x, y;
	Uint16 w, h;
} SDL_Rect;

typedef struct SDL_Surface {
	Uint32 flags;
	SDL_PixelFormat *format;
	int w, h;
	Uint16 pitch;
	void *pixels;
	SDL_Rect clip_rect;
	int refcount;
} SDL_Surface;

SDL_Surface *SDL_SetVideoMode(int width, int height, int bpp, Uint32 flags);
SDL_Surface *SDL_CreateRGBSurface(Uint32 flags, int width, int height, int depth,
                                  Uint32 Rmask, Uint32 Gmask, Uint32 Bmask, Uint32 Amask);
void SDL_FreeSurface(SDL_Surface *surface);
int  SDL_BlitSurface(SDL_Surface *src, SDL_Rect *srcrect, SDL_Surface *dst, SDL_Rect *dstrect);
int  SDL_FillRect(SDL_Surface *dst, SDL_Rect *dstrect, Uint32 color);
int  SDL_SetColorKey(SDL_Surface *surface, Uint32 flag, Uint32 key);
int  SDL_SetPalette(SDL_Surface *surface, int flags, SDL_Color *colors, int firstcolor, int ncolors);
void SDL_UpdateRect(SDL_Surface *screen, Sint32 x, Sint32 y, Uint32 w, Uint32 h);
int  SDL_SaveBMP(SDL_Surface *surface, const char *file);
int  SDL_ShowCursor(int toggle);
void SDL_WM_SetCaption(const char *title, const char *icon);
void SDL_WM_SetIcon(SDL_Surface *icon, Uint8 *mask);

/* --- timer --- */
Uint32 SDL_GetTicks(void);
void   SDL_Delay(Uint32 ms);

/* --- keyboard / events (SDL 1.2 key values) --- */
typedef enum {
	SDLK_UNKNOWN   = 0,
	SDLK_BACKSPACE = 8,
	SDLK_TAB       = 9,
	SDLK_RETURN    = 13,
	SDLK_PAUSE     = 19,
	SDLK_ESCAPE    = 27,
	SDLK_SPACE     = 32,
	SDLK_QUOTE     = 39,
	SDLK_COMMA     = 44,
	SDLK_MINUS     = 45,
	SDLK_PERIOD    = 46,
	SDLK_SLASH     = 47,
	SDLK_0 = 48, SDLK_1, SDLK_2, SDLK_3, SDLK_4,
	SDLK_5, SDLK_6, SDLK_7, SDLK_8, SDLK_9,
	SDLK_SEMICOLON = 59,
	SDLK_EQUALS    = 61,
	SDLK_LEFTBRACKET  = 91,
	SDLK_BACKSLASH    = 92,
	SDLK_RIGHTBRACKET = 93,
	SDLK_BACKQUOTE    = 96,
	SDLK_a = 97, SDLK_b, SDLK_c, SDLK_d, SDLK_e, SDLK_f, SDLK_g,
	SDLK_h, SDLK_i, SDLK_j, SDLK_k, SDLK_l, SDLK_m, SDLK_n, SDLK_o,
	SDLK_p, SDLK_q, SDLK_r, SDLK_s, SDLK_t, SDLK_u, SDLK_v, SDLK_w,
	SDLK_x, SDLK_y, SDLK_z,
	SDLK_DELETE    = 127,
	SDLK_KP_ENTER  = 271,
	SDLK_UP        = 273,
	SDLK_DOWN      = 274,
	SDLK_RIGHT     = 275,
	SDLK_LEFT      = 276,
	SDLK_INSERT    = 277,
	SDLK_HOME      = 278,
	SDLK_END       = 279,
	SDLK_PAGEUP    = 280,
	SDLK_PAGEDOWN  = 281,
	SDLK_F1 = 282, SDLK_F2, SDLK_F3, SDLK_F4, SDLK_F5, SDLK_F6,
	SDLK_F7, SDLK_F8, SDLK_F9, SDLK_F10, SDLK_F11, SDLK_F12,
	SDLK_RSHIFT    = 303,
	SDLK_LSHIFT    = 304,
	SDLK_RCTRL     = 305,
	SDLK_LCTRL     = 306,
	SDLK_RALT      = 307,
	SDLK_LALT      = 308
} SDLKey;

typedef enum { KMOD_NONE = 0 } SDLMod;

typedef struct SDL_keysym {
	Uint8 scancode;
	SDLKey sym;
	SDLMod mod;
	Uint16 unicode;
} SDL_keysym;

enum {
	SDL_NOEVENT = 0,
	SDL_KEYDOWN = 2,
	SDL_KEYUP   = 3,
	SDL_QUIT    = 12
};

typedef struct SDL_KeyboardEvent {
	Uint8 type;
	Uint8 which;
	Uint8 state;
	SDL_keysym keysym;
} SDL_KeyboardEvent;

typedef union SDL_Event {
	Uint8 type;
	SDL_KeyboardEvent key;
} SDL_Event;

int SDL_PollEvent(SDL_Event *event);

/* --- joystick: no joysticks are reported on DOS --- */
typedef struct _SDL_Joystick SDL_Joystick;
int  SDL_NumJoysticks(void);
const char *SDL_JoystickName(int index);
SDL_Joystick *SDL_JoystickOpen(int index);
int  SDL_JoystickNumAxes(SDL_Joystick *joystick);
int  SDL_JoystickNumButtons(SDL_Joystick *joystick);
int  SDL_JoystickNumBalls(SDL_Joystick *joystick);
int  SDL_JoystickNumHats(SDL_Joystick *joystick);
void SDL_JoystickUpdate(void);
Sint16 SDL_JoystickGetAxis(SDL_Joystick *joystick, int axis);
Uint8  SDL_JoystickGetButton(SDL_Joystick *joystick, int button);

/* --- internal hooks shared by the DOS backend files --- */
void dos_audio_pump(void);

#ifdef __cplusplus
}
#endif

#endif
