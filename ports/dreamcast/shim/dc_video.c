/*
 * dc_video.c - the 640x480 screen for the Dreamcast port of Meritous.
 *
 * The game draws into an 8-bit surface in main RAM (ports/common/shim/
 * surface.c).  SDL_UpdateRect converts it through a 256-entry RGB565 table
 * into a hidden framebuffer in video RAM, writing through the SH-4 store
 * queues, and shows that framebuffer from the next vertical blank.
 * Palette changes only rebuild the table; every palette change in the game
 * is followed by a screen update, which shows it.
 *
 * At 60 Hz each frame is shown for exactly two refreshes: a flip waits until
 * the second vertical blank after the previous one, so the game's 30 fps
 * follow the display instead of drifting against it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <kos.h>
#include <dc/video.h>
#include <dc/vblank.h>
#include <dc/sq.h>
#include <zlib.h>

#include "SDL.h"
#include "port.h"
#include "dc.h"

static SDL_Surface *screen = NULL;
static int video_active = 0;

/* Palette index -> RGB565, for the first and second pixel of each 32-bit
 * word (little-endian: the first pixel is the low half). */
static uint32_t lut_lo[256], lut_hi[256];
static SDL_Color hw_palette[256];     /* the palette in effect */

static volatile uint32_t vbl_count = 0;
static uint32_t last_flip_vbl = 0;
static int pace = 0;                  /* show each frame for two refreshes */
static float refresh_hz = 0;

unsigned long port_frames_shown = 0;
unsigned long port_frame_hist[64];
static uint64_t last_present = 0;
uint64_t dc_convert_us = 0, dc_wait_us = 0;   /* time spent presenting, for 'p' */

static void vblank_handler(uint32_t code, void *data)
{
	(void)code; (void)data;
	vbl_count++;
}

static float measure_refresh(void)
{
	uint32_t c0;
	uint64_t t0, t1;

	c0 = vbl_count;
	while (vbl_count == c0) thd_pass();
	t0 = timer_us_gettime64();
	c0 = vbl_count;
	while (vbl_count - c0 < 30) thd_pass();
	t1 = timer_us_gettime64();
	return 30.0f * 1000000.0f / (float)(t1 - t0);
}

static void set_lut(int first, int n, const SDL_Color *c)
{
	int i;
	for (i = 0; i < n; i++) {
		uint32_t v = ((c[i].r >> 3) << 11) | ((c[i].g >> 2) << 5) | (c[i].b >> 3);
		lut_lo[first + i] = v;
		lut_hi[first + i] = v << 16;
	}
}

SDL_Surface *SDL_SetVideoMode(int width, int height, int bpp, Uint32 flags)
{
	int i;
	(void)flags;

	if (video_active) return screen;
	if (width != 640 || height != 480 || bpp != 8) {
		fprintf(stderr, "Only 640x480x8 is supported.\n");
		return NULL;
	}

	vid_set_mode(DM_640x480 | DM_MULTIBUFFER, PM_RGB565);
	vid_empty();
	vblank_handler_add(vblank_handler, NULL);

	for (i = 0; i < 256; i++) {
		hw_palette[i].r = hw_palette[i].g = hw_palette[i].b = i;
	}
	set_lut(0, 256, hw_palette);

	refresh_hz = measure_refresh();
	pace = refresh_hz > 55.0f && refresh_hz < 61.0f;

	screen = port_create_surface(width, height);
	if (screen == NULL) {
		fprintf(stderr, "Not enough memory for the screen.\n");
		exit(1);
	}
	port_screen = screen;
	video_active = 1;
	return screen;
}

static void record_present(void)
{
	uint64_t now = timer_ms_gettime64();
	if (last_present) {
		uint64_t ms = now - last_present;
		port_frame_hist[ms < 63 ? ms : 63]++;
	}
	last_present = now;
}

#define PAIR(w, shift) (lut_lo[((w) >> (shift)) & 0xFF] | lut_hi[((w) >> ((shift) + 8)) & 0xFF])

/* Converts the whole 640x480 frame into the framebuffer at vram: 16 pixels
 * (one 32-byte store queue burst) per step, straight from the 8-bit pixels
 * to video RAM.  The screen surface is packed (pitch 640), so the frame is
 * one run of 640*480 bytes. */
static void convert_frame(void *vram)
{
	const uint32_t *src = (const uint32_t *)screen->pixels;
	const uint32_t *end = src + 640 * 480 / 4;
	uint32_t *sq = sq_lock(vram);
	uint32_t *d = sq;

	while (src < end) {
		uint32_t a = src[0], b = src[1], c = src[2], e = src[3];
		__builtin_prefetch(src + 8);
		d[0] = PAIR(a, 0);
		d[1] = PAIR(a, 16);
		d[2] = PAIR(b, 0);
		d[3] = PAIR(b, 16);
		d[4] = PAIR(c, 0);
		d[5] = PAIR(c, 16);
		d[6] = PAIR(e, 0);
		d[7] = PAIR(e, 16);
		sq_flush(d);
		d += 8;
		src += 4;
	}
	sq_wait();
	sq_unlock();
}

void SDL_UpdateRect(SDL_Surface *s, Sint32 x, Sint32 y, Uint32 w, Uint32 h)
{
	uint64_t t0, t1;
	uint32_t old_front;
	volatile uint32_t *touch;
	(void)x; (void)y; (void)w; (void)h;

	if (s != screen || !video_active) return;

	/* vram_s points at the framebuffer after the one on display. */
	t0 = timer_us_gettime64();
	convert_frame((void *)vram_s);
	t1 = timer_us_gettime64();
	dc_convert_us += t1 - t0;
	if (pace) {
		/* The previous frame went up at the blank after last_flip_vbl;
		 * flipping after the next one keeps it there for two refreshes. */
		while (vbl_count - last_flip_vbl < 2) thd_pass();
	}
	dc_wait_us += timer_us_gettime64() - t1;
	old_front = vid_get_start(-1);
	vid_flip(-1);
	last_flip_vbl = vbl_count;

	/* Emulators such as Flycast only show a framebuffer drawn by the CPU
	 * when they see a write to the one on display at the last vertical
	 * blank, and every frame here is drawn into a hidden one.  Rewriting a
	 * word of the old and the new front buffer with its own value tells
	 * them the picture changed; real hardware ignores it. */
	touch = (volatile uint32_t *)(PVR_RAM_BASE + old_front);
	*touch = *touch;
	touch = (volatile uint32_t *)(PVR_RAM_BASE + vid_get_start(-1));
	*touch = *touch;

	record_present();
	port_frames_shown++;
}

int SDL_SetPalette(SDL_Surface *s, int flags, SDL_Color *colors, int first, int n)
{
	if (s == NULL || colors == NULL) return 0;
	if (first < 0 || first + n > 256) return 0;

	if ((flags & SDL_LOGPAL) || s != screen) {
		memcpy(s->format->palette->colors + first, colors, n * sizeof(SDL_Color));
	}
	if ((flags & SDL_PHYSPAL) && s == screen) {
		memcpy(hw_palette + first, colors, n * sizeof(SDL_Color));
		set_lut(first, n, colors);
	}
	return 1;
}

/* ------------------------------------------------------------------ */
/* Test hooks */

/* Files written inside the Dreamcast are hard to get at, so screenshots
 * go to the log: the BMP is compressed with zlib and written as hex lines
 * ("shot <name> <hex>"), which ports/dreamcast/shots.py turns back into
 * BMP files. */
int port_save_displayed(const char *file)
{
	char path[64];
	unsigned char *bmp = NULL, *z = NULL;
	long size;
	uLongf zsize;
	FILE *f;
	long i;
	int ok = -1;

	if (screen == NULL) return -1;
	snprintf(path, sizeof(path), "/ram/%s", file);
	if (port_save_bmp(screen, hw_palette, path) != 0) return -1;
	f = fopen(path, "rb");
	if (f == NULL) return -1;
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);
	bmp = malloc(size);
	zsize = compressBound(size);
	z = malloc(zsize);
	if (bmp && z && fread(bmp, 1, size, f) == (size_t)size && compress2(z, &zsize, bmp, size, 6) == Z_OK) {
		for (i = 0; i < (long)zsize; i += 64) {
			char line[200], *o = line;
			long j, n = (long)zsize - i < 64 ? (long)zsize - i : 64;
			o += sprintf(o, "shot %s ", file);
			for (j = 0; j < n; j++) o += sprintf(o, "%02x", z[i + j]);
			fprintf(stderr, "%s\n", line);
		}
		ok = 0;
	}
	fclose(f);
	remove(path);
	free(bmp);
	free(z);
	return ok;
}

/* Bytes (pixels) on display that differ from the last frame converted
 * through the current palette. */
long port_video_verify(void)
{
	const uint16_t *fb;
	long diff = 0;
	int i;

	if (!video_active) return -1;
	fb = (const uint16_t *)(PVR_RAM_BASE + vid_get_start(-1));   /* framebuffer on display */
	for (i = 0; i < 640 * 480; i++) {
		diff += fb[i] != lut_lo[((const uint8_t *)screen->pixels)[i]];
	}
	return diff;
}

const char *port_video_info(void)
{
	static char buf[96];
	snprintf(buf, sizeof(buf), "%s, %.2f Hz, %s", dc_cable_name(), (double)refresh_hz,
	         pace ? "two refreshes per frame" : "flip when ready");
	return buf;
}

void dc_video_shutdown(void)
{
	video_active = 0;
}
