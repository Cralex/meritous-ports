/*
 * ps2_video.c - the screen for the PS2 port of Meritous, through gsKit.
 *
 * The game draws 640x480 frames in 256 colours, which the Graphics
 * Synthesizer takes as they are: each frame is uploaded as an 8-bit
 * texture (PSMT8) with the palette as its 256-entry lookup table (CLUT),
 * and drawn as one sprite into the back framebuffer, which is shown from
 * the next vertical blank.  The display is the console's standard
 * interlaced one, 640x448 on NTSC or 640x512 on PAL.  The game's status
 * lines run to the top and bottom edges, which a TV (or PCSX2) crops, so
 * the picture is shrunk to 14/15 of its size, 598x448, and centred; it's
 * filtered so that no rows are dropped, which also steadies thin lines
 * on an interlaced display.
 *
 * At 60 Hz each frame is shown for exactly two refreshes: a flip waits for
 * the second vertical blank after the previous one (counted by a vsync
 * handler), so the game's 30 fps follow the display instead of drifting
 * against it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#include <kernel.h>
#include <gsKit.h>
#include <dmaKit.h>
#include <zlib.h>

#include "SDL.h"
#include "port.h"
#include "ps2.h"

static GSGLOBAL *gs = NULL;
static GSTEXTURE tex;
static SDL_Surface *screen = NULL;
static int video_active = 0;
static int pic_x, pic_y, pic_w, pic_h;  /* where the picture goes on the display */

static SDL_Color hw_palette[256];      /* the palette in effect */

static volatile u32 vblanks = 0;
static u32 last_flip = 0;
static int vsync_id = -1;

unsigned long port_frames_shown = 0;
unsigned long port_frame_hist[64];
static Uint32 last_present = 0;

static int vsync_handler(int cause)
{
	(void)cause;
	vblanks++;
	ExitHandler();
	return 0;
}

/* The CLUT for an 8-bit texture is stored with entries 8-15 and 16-23 of
 * every 32 swapped (CSM1). */
static int clut_index(int i)
{
	return (i & 0xE7) | ((i & 0x08) << 1) | ((i & 0x10) >> 1);
}

SDL_Surface *SDL_SetVideoMode(int width, int height, int bpp, Uint32 flags)
{
	(void)flags;
	if (video_active) return screen;
	if (bpp != 8 || width != 640 || height > 512) {
		fprintf(stderr, "Unsupported video mode %dx%d at %d bits.\n", width, height, bpp);
		return NULL;
	}

	dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC, D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
	dmaKit_chan_init(DMA_CHANNEL_GIF);

	gs = gsKit_init_global();
	gs->PSM = GS_PSM_CT32;
	gs->PSMZ = GS_PSMZ_16S;
	gs->ZBuffering = GS_SETTING_OFF;
	gs->DoubleBuffering = GS_SETTING_ON;
	gs->PrimAlphaEnable = GS_SETTING_OFF;
	gs->Width = 640;
	gs->Height = gs->Mode == GS_MODE_PAL ? 512 : 448;
	pic_w = width * 14 / 15;
	pic_h = height * 14 / 15;
	pic_x = (gs->Width - pic_w) / 2;
	pic_y = (gs->Height - pic_h) / 2;
	gsKit_init_screen(gs);
	gsKit_mode_switch(gs, GS_ONESHOT);
	gsKit_set_clamp(gs, GS_CMODE_CLAMP);

	memset(&tex, 0, sizeof(tex));
	tex.Width = width;
	tex.Height = height;
	tex.PSM = GS_PSM_T8;
	tex.ClutPSM = GS_PSM_CT32;
	tex.Filter = GS_FILTER_LINEAR;
	tex.Mem = memalign(128, width * height);
	tex.Clut = memalign(128, 256 * 4);
	tex.Vram = gsKit_vram_alloc(gs, gsKit_texture_size(width, height, GS_PSM_T8), GSKIT_ALLOC_USERBUFFER);
	tex.VramClut = gsKit_vram_alloc(gs, gsKit_texture_size(16, 16, GS_PSM_CT32), GSKIT_ALLOC_USERBUFFER);
	if (tex.Mem == NULL || tex.Clut == NULL) return NULL;
	memset(tex.Clut, 0, 256 * 4);

	screen = port_create_surface(width, height);
	if (screen == NULL) return NULL;
	port_screen = screen;

	vsync_id = gsKit_add_vsync_handler(vsync_handler);
	video_active = 1;
	fprintf(stderr, "screen: %dx%d %s, the game shown at %dx%d from (%d, %d)\n", gs->Width, gs->Height,
	        gs->Mode == GS_MODE_PAL ? "PAL" : "NTSC", pic_w, pic_h, pic_x, pic_y);
	return screen;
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

	memcpy(tex.Mem, screen->pixels, screen->w * screen->h);
	SyncDCache(tex.Mem, (u8 *)tex.Mem + screen->w * screen->h);
	SyncDCache(tex.Clut, (u8 *)tex.Clut + 256 * 4);
	gsKit_texture_upload(gs, &tex);
	gsKit_clear(gs, GS_SETREG_RGBAQ(0, 0, 0, 0x80, 0));   /* the border */
	gsKit_prim_sprite_texture(gs, &tex, pic_x, pic_y, 0, 0, pic_x + pic_w, pic_y + pic_h,
	                          screen->w, screen->h, 1, GS_SETREG_RGBAQ(0x80, 0x80, 0x80, 0x80, 0x00));
	gsKit_queue_exec(gs);

	/* The previous frame went up at last_flip: wait for the next blank,
	 * so that the flip at the one after keeps it there for two. */
	while (vblanks - last_flip < 1) gsKit_vsync_wait();
	gsKit_sync_flip(gs);
	last_flip = vblanks;

	record_present();
	port_frames_shown++;
}

int SDL_SetPalette(SDL_Surface *s, int flags, SDL_Color *colors, int first, int n)
{
	int i;
	if (s == NULL || colors == NULL) return 0;
	if (first < 0 || n <= 0 || first + n > 256) return 0;
	if ((flags & SDL_LOGPAL) || s != screen)
		memcpy(s->format->palette->colors + first, colors, n * sizeof(SDL_Color));
	if (!(flags & SDL_PHYSPAL) || s != screen) return 1;
	/* The new colours appear with the next frame; the game always draws
	 * one after changing the palette.  Alpha 0x80 is opaque on the GS. */
	memcpy(hw_palette + first, colors, n * sizeof(SDL_Color));
	for (i = first; i < first + n; i++)
		tex.Clut[clut_index(i)] = (u32)colors[i - first].r | (u32)colors[i - first].g << 8
		                          | (u32)colors[i - first].b << 16 | 0x80u << 24;
	return 1;
}

void ps2_video_shutdown(void)
{
	if (!video_active) return;
	video_active = 0;
	if (vsync_id >= 0) gsKit_remove_vsync_handler(vsync_id);
	vsync_id = -1;
}

/* ------------------------------------------------------------------ */
/* Test hooks */

/* Pixels in the uploaded texture that differ from the frame. */
long port_video_verify(void)
{
	long diff = 0;
	int i, n;
	if (!video_active) return -1;
	n = screen->w * screen->h;
	for (i = 0; i < n; i++) diff += ((u8 *)tex.Mem)[i] != ((u8 *)screen->pixels)[i];
	return diff;
}

const char *port_video_info(void)
{
	static char buf[80];
	snprintf(buf, sizeof(buf), "8-bit texture with a CLUT, %dx%d %s", gs ? gs->Width : 0,
	         gs ? gs->Height : 0, gs && gs->Mode == GS_MODE_PAL ? "PAL" : "NTSC");
	return buf;
}

static void put16(u8 *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
static void put32(u8 *p, unsigned long v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

/* The game's frame with the palette on display, as an 8-bit BMP,
 * compressed and written to the log as hex lines ("shot <name> <hex>"),
 * which ports/dreamcast/shots.py turns back into files. */
int port_save_displayed(const char *file)
{
	int row_size, y, i;
	unsigned long data_size, size;
	uLongf zsize;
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
