/*
 * gc_video.c - the screen for the GameCube port of Meritous.
 *
 * The GameCube's video interface shows an external framebuffer (XFB) in
 * YUV 4:2:2: each 32-bit word holds two pixels as Y1 U Y2 V, the pair
 * sharing their colour.  The game draws 640x480 frames in 256 colours;
 * SDL_UpdateRect converts a frame through tables built from the palette
 * (a brightness for each colour, and its colour difference to average with
 * its neighbour's) into the hidden one of two framebuffers, and shows it
 * from the next vertical blank.  On a PAL console (574 lines) the picture
 * is centred, with black bars above and below.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <gccore.h>
#include <ogc/lwp_watchdog.h>
#include <zlib.h>

#include "SDL.h"
#include "port.h"
#include "gc.h"

#define BLACK 0x10801080   /* two black pixels: Y 16, U and V 128 */

static GXRModeObj *rmode = NULL;
static u32 *xfb[2] = { NULL, NULL };
static int back = 1;                  /* the framebuffer not on display */
static int xfb_w, xfb_h, off_y;

static SDL_Surface *screen = NULL;
static int video_active = 0;

static SDL_Color hw_palette[256];     /* the palette in effect */
static u32 y_hi[256], y_lo[256];      /* brightness, as the first or second pixel */
static u32 uv[256];                   /* colour difference: U << 16 | V */

unsigned long port_frames_shown = 0;
unsigned long port_frame_hist[64];
static Uint32 last_present = 0;

static void clear_xfb(u32 *fb)
{
	int i, n = xfb_w * xfb_h / 2;
	for (i = 0; i < n; i++) fb[i] = BLACK;
	DCFlushRange(fb, n * 4);
}

void gc_video_init(void)
{
	VIDEO_Init();
	rmode = VIDEO_GetPreferredMode(NULL);
	xfb_w = rmode->fbWidth;
	xfb_h = rmode->xfbHeight;
	xfb[0] = (u32 *)SYS_AllocateFramebuffer(rmode);
	xfb[1] = (u32 *)SYS_AllocateFramebuffer(rmode);
	clear_xfb(xfb[0]);
	clear_xfb(xfb[1]);
	VIDEO_Configure(rmode);
	VIDEO_SetNextFramebuffer(MEM_K0_TO_K1(xfb[0]));
	VIDEO_SetBlack(false);
	VIDEO_Flush();
	VIDEO_WaitVSync();
	if (rmode->viTVMode & VI_NON_INTERLACE) VIDEO_WaitVSync();
	back = 1;
}

/* BT.601 YUV for each palette entry. */
static void set_tables(int first, int n, const SDL_Color *c)
{
	int i;
	for (i = 0; i < n; i++) {
		int r = c[i].r, g = c[i].g, b = c[i].b;
		int y = 16 + ((66 * r + 129 * g + 25 * b + 128) >> 8);
		int u = 128 + ((-38 * r - 74 * g + 112 * b + 128) >> 8);
		int v = 128 + ((112 * r - 94 * g - 18 * b + 128) >> 8);
		y_hi[first + i] = (u32)y << 24;
		y_lo[first + i] = (u32)y << 8;
		uv[first + i] = ((u32)u << 16) | (u32)v;
	}
}

SDL_Surface *SDL_SetVideoMode(int width, int height, int bpp, Uint32 flags)
{
	(void)flags;
	if (video_active) return screen;
	if (bpp != 8 || width > xfb_w || height > xfb_h) {
		fprintf(stderr, "Unsupported video mode %dx%d at %d bits.\n", width, height, bpp);
		return NULL;
	}
	screen = port_create_surface(width, height);
	if (screen == NULL) return NULL;
	port_screen = screen;
	off_y = (xfb_h - height) / 2;
	video_active = 1;
	fprintf(stderr, "screen: %dx%d framebuffer, %s, the game at line %d\n", xfb_w, xfb_h,
	        (rmode->viTVMode & VI_NON_INTERLACE) ? "progressive" : "interlaced", off_y);
	return screen;
}

/* Two pixels a, b -> Y1 U Y2 V, with the pair's colour averaged. */
static inline u32 pair(unsigned a, unsigned b)
{
	return y_hi[a] | y_lo[b] | (((uv[a] + uv[b]) >> 1) & 0x00FF00FF);
}

static void convert_frame(u32 *fb)
{
	int row, i;
	int pairs = screen->w / 2, stride = xfb_w / 2;
	for (row = 0; row < screen->h; row++) {
		const u8 *src = (const u8 *)screen->pixels + row * screen->pitch;
		u32 *dst = fb + (off_y + row) * stride + (xfb_w - screen->w) / 4;
		for (i = 0; i < pairs; i++) dst[i] = pair(src[2 * i], src[2 * i + 1]);
	}
	DCFlushRange(fb + off_y * stride, screen->h * xfb_w * 2);
}

static void record_present(void)
{
	Uint32 now = SDL_GetTicks();
	if (last_present) {
		Uint32 ms = now - last_present;
		port_frame_hist[ms < 63 ? ms : 63]++;
	}
	last_present = now;
}

void SDL_UpdateRect(SDL_Surface *s, Sint32 x, Sint32 y, Uint32 w, Uint32 h)
{
	(void)x; (void)y; (void)w; (void)h;
	if (s != screen || !video_active) return;
	convert_frame(xfb[back]);
	VIDEO_SetNextFramebuffer(MEM_K0_TO_K1(xfb[back]));
	VIDEO_Flush();
	VIDEO_WaitVSync();          /* the new frame is on display from here */
	back ^= 1;
	record_present();
	port_frames_shown++;
}

int SDL_SetPalette(SDL_Surface *s, int flags, SDL_Color *colors, int first, int n)
{
	if (s == NULL || colors == NULL) return 0;
	if (first < 0 || n <= 0 || first + n > 256) return 0;
	if ((flags & SDL_LOGPAL) || s != screen)
		memcpy(s->format->palette->colors + first, colors, n * sizeof(SDL_Color));
	if (!(flags & SDL_PHYSPAL) || s != screen) return 1;
	/* The new colours appear with the next frame; the game always draws
	 * one after changing the palette. */
	memcpy(hw_palette + first, colors, n * sizeof(SDL_Color));
	set_tables(first, n, colors);
	return 1;
}

void gc_video_shutdown(void)
{
	if (!video_active) return;
	video_active = 0;
	VIDEO_SetBlack(true);
	VIDEO_Flush();
	VIDEO_WaitVSync();
}

/* ------------------------------------------------------------------ */
/* Test hooks */

/* Words on display that differ from the last frame converted through the
 * current palette. */
long port_video_verify(void)
{
	const u32 *fb = xfb[back ^ 1];
	int row, i, pairs, stride;
	long diff = 0;

	if (!video_active) return -1;
	pairs = screen->w / 2;
	stride = xfb_w / 2;
	DCInvalidateRange((void *)fb, xfb_w * xfb_h * 2);
	for (row = 0; row < screen->h; row++) {
		const u8 *src = (const u8 *)screen->pixels + row * screen->pitch;
		const u32 *d = fb + (off_y + row) * stride + (xfb_w - screen->w) / 4;
		for (i = 0; i < pairs; i++) diff += d[i] != pair(src[2 * i], src[2 * i + 1]);
	}
	return diff;
}

const char *port_video_info(void)
{
	static char buf[80];
	snprintf(buf, sizeof(buf), "%dx%d YUV framebuffer, %s", xfb_w, xfb_h,
	         (rmode->viTVMode & VI_NON_INTERLACE) ? "progressive" : "interlaced");
	return buf;
}

static void put16(u8 *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
static void put32(u8 *p, unsigned long v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

/* The game's frame with the palette on display, as an 8-bit BMP.  The
 * GameCube has nowhere to write files, so the BMP is compressed with zlib
 * and written to the log as hex lines ("shot <name> <hex>"), which
 * ports/dreamcast/shots.py turns back into files. */
int port_save_displayed(const char *file)
{
	int row_size, y, i;
	unsigned long data_size, size, zsize;
	u8 *bmp, *z, *p;

	if (screen == NULL) return -1;
	row_size = (screen->w + 3) & ~3;
	data_size = (unsigned long)row_size * screen->h;
	size = 14 + 40 + 1024 + data_size;
	bmp = calloc(1, size);
	zsize = compressBound(size);
	z = malloc(zsize);
	if (bmp == NULL || z == NULL) { free(bmp); free(z); return -1; }

	p = bmp;
	p[0] = 'B'; p[1] = 'M';
	put32(p + 2, size);
	put32(p + 10, 14 + 40 + 1024);
	put32(p + 14, 40);
	put32(p + 18, screen->w);
	put32(p + 22, screen->h);
	put16(p + 26, 1);
	put16(p + 28, 8);
	put32(p + 34, data_size);
	put32(p + 38, 2835);
	put32(p + 42, 2835);
	put32(p + 46, 256);
	p += 54;
	for (i = 0; i < 256; i++, p += 4) {
		p[0] = hw_palette[i].b; p[1] = hw_palette[i].g; p[2] = hw_palette[i].r;
	}
	for (y = screen->h - 1; y >= 0; y--, p += row_size)
		memcpy(p, (u8 *)screen->pixels + y * screen->pitch, screen->w);

	if (compress2(z, &zsize, bmp, size, 6) == Z_OK) {
		unsigned long off;
		for (off = 0; off < zsize; off += 64) {
			char line[200], *o = line;
			unsigned long j, n = zsize - off < 64 ? zsize - off : 64;
			o += sprintf(o, "shot %s ", file);
			for (j = 0; j < n; j++) o += sprintf(o, "%02x", z[off + j]);
			fprintf(stderr, "%s\n", line);
		}
	}
	free(bmp);
	free(z);
	return 0;
}
