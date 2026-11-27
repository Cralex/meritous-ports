/*
 * gc_video.c - the screen for the GameCube port of Meritous.
 *
 * The game draws 640x480 frames in 256 colours.  Each frame goes to the
 * graphics chip as it would in a GameCube game: SDL_UpdateRect copies the
 * frame into CI8 textures (8-bit colour indices, in the chip's 8x4-pixel
 * tiles) with the palette as their lookup table (TLUT), the chip draws them
 * as rectangles filling its embedded framebuffer (EFB), and the EFB is
 * copied to one of two external framebuffers (XFB), converting it to the
 * YUV the video interface shows.  The new XFB is shown from the next
 * vertical blank.  (On a Wii set to widescreen, the 4:3 picture goes in the
 * middle of the 16:9 one.)  At 60 Hz each frame is shown for exactly two refreshes:
 * a flip waits for the second vertical blank after the previous one, so
 * the game's 30 fps follow the display instead of drifting against it
 * (which showed some frames for one refresh and some for three, and made
 * scrolling stutter).  On a PAL console the copy stretches the picture to the
 * taller screen.
 *
 * An earlier version converted frames to YUV with the CPU and wrote the
 * XFB directly.  That works on a GameCube, but Dolphin reads such an XFB
 * out of the console's memory on a thread of its own, a little behind the
 * game, and the picture tore while scrolling.  Dolphin emulates EFB copies
 * exactly.
 *
 * The frame is cut into 300 textures of 32x32 pixels rather than drawn as
 * one.  Dolphin keeps the textures it has seen and reuses one while its
 * data seems unchanged, judging (at its default accuracy) from 128 samples
 * of 8 bytes; a 300 KB texture was mostly unsampled, so small changes (a
 * cursor, the progress bar, part of a scroll) were missed and old pictures
 * shown.  A 1 KB texture is sampled completely.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#include <gccore.h>
#include <ogc/lwp_watchdog.h>
#include <zlib.h>

#include "SDL.h"
#include "port.h"
#include "gc.h"

#define FIFO_SIZE (256 * 1024)

static GXRModeObj *rmode = NULL;
static void *xfb[2];
static int shown = 0;                 /* the XFB on display */
static u32 last_flip = 0;             /* retrace count when it went up */
static int pace = 0;                  /* show each frame for two refreshes */
static float refresh_hz = 0;
static volatile u32 retraces = 0;     /* vertical blanks so far */

static void count_retrace(u32 n)
{
	(void)n;
	retraces++;
}

static u32 VIDEO_GetRetraceCount(void) { return retraces; }

static SDL_Surface *screen = NULL;
static int video_active = 0;

#define TILE      32                  /* pixels: a 1 KB CI8 texture */
#define MAX_TILES ((640 / TILE) * (480 / TILE))
static u8 *texture = NULL;            /* the frame as CI8 textures, one after another */
static int tiles_x, tiles_y;
static u16 tlut[256] __attribute__((aligned(32)));  /* the palette, RGB565 */
static GXTexObj tex_obj[MAX_TILES];
static GXTlutObj tlut_obj;
static f32 pic_x, pic_w;              /* where the picture goes in the EFB */

static SDL_Color hw_palette[256];     /* the palette in effect */

unsigned long port_frames_shown = 0;
unsigned long port_frame_hist[64];
static Uint32 last_present = 0;

void gc_video_init(void)
{
	static u8 fifo[FIFO_SIZE] __attribute__((aligned(32)));
	GXColor black = { 0, 0, 0, 255 };
	f32 yscale;
	u32 xfb_lines;

	VIDEO_Init();
	rmode = VIDEO_GetPreferredMode(NULL);
	xfb[0] = MEM_K0_TO_K1(SYS_AllocateFramebuffer(rmode));
	xfb[1] = MEM_K0_TO_K1(SYS_AllocateFramebuffer(rmode));
	VIDEO_ClearFrameBuffer(rmode, xfb[0], COLOR_BLACK);
	VIDEO_ClearFrameBuffer(rmode, xfb[1], COLOR_BLACK);
	VIDEO_SetPostRetraceCallback(count_retrace);
	VIDEO_Configure(rmode);
	VIDEO_SetNextFramebuffer(xfb[0]);
	VIDEO_SetBlack(false);
	VIDEO_Flush();
	VIDEO_WaitVSync();
	if (rmode->viTVMode & VI_NON_INTERLACE) VIDEO_WaitVSync();
	shown = 0;

	/* Measure the refresh rate: pacing suits 60 Hz, not PAL's 50. */
	{
		u32 c0 = VIDEO_GetRetraceCount();
		u64 t0 = gettime();
		while (VIDEO_GetRetraceCount() - c0 < 30) VIDEO_WaitVSync();
		refresh_hz = 30.0f * 1000.0f / (float)ticks_to_millisecs(gettime() - t0);
		pace = refresh_hz > 55.0f && refresh_hz < 65.0f;
		last_flip = VIDEO_GetRetraceCount();
	}

	memset(fifo, 0, FIFO_SIZE);
	GX_Init(fifo, FIFO_SIZE);
	GX_SetCopyClear(black, GX_MAX_Z24);
	GX_SetViewport(0, 0, rmode->fbWidth, rmode->efbHeight, 0, 1);
	yscale = GX_GetYScaleFactor(rmode->efbHeight, rmode->xfbHeight);
	xfb_lines = GX_SetDispCopyYScale(yscale);
	GX_SetScissor(0, 0, rmode->fbWidth, rmode->efbHeight);
	GX_SetDispCopySrc(0, 0, rmode->fbWidth, rmode->efbHeight);
	GX_SetDispCopyDst(rmode->fbWidth, xfb_lines);
	/* No vertical filter: the game's pixels stay sharp. */
	GX_SetCopyFilter(rmode->aa, rmode->sample_pattern, GX_FALSE, rmode->vfilter);
	GX_SetFieldMode(rmode->field_rendering,
	                rmode->viHeight == 2 * rmode->xfbHeight ? GX_ENABLE : GX_DISABLE);
	GX_SetPixelFmt(GX_PF_RGB8_Z24, GX_ZC_LINEAR);
	GX_SetCullMode(GX_CULL_NONE);
	GX_SetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);
	GX_SetColorUpdate(GX_TRUE);
	GX_SetDispCopyGamma(GX_GM_1_0);

	/* Positions in screen pixels, texture coordinates 0..1. */
	GX_ClearVtxDesc();
	GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
	GX_SetVtxDesc(GX_VA_TEX0, GX_DIRECT);
	GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XY, GX_F32, 0);
	GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);

	/* The texture's colour, nothing else. */
	GX_SetNumChans(0);
	GX_SetNumTexGens(1);
	GX_SetTexCoordGen(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
	GX_SetNumTevStages(1);
	GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLORNULL);
	GX_SetTevOp(GX_TEVSTAGE0, GX_REPLACE);
	GX_SetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_CLEAR);
}

SDL_Surface *SDL_SetVideoMode(int width, int height, int bpp, Uint32 flags)
{
	Mtx44 proj;
	Mtx view;

	(void)flags;
	if (video_active) return screen;
	if (bpp != 8 || width % TILE || height % TILE || (width / TILE) * (height / TILE) > MAX_TILES) {
		fprintf(stderr, "Unsupported video mode %dx%d at %d bits.\n", width, height, bpp);
		return NULL;
	}
	screen = port_create_surface(width, height);
	texture = memalign(32, width * height);
	if (screen == NULL || texture == NULL) return NULL;
	port_screen = screen;

	/* The frame fills the EFB; on PAL (528 lines) that stretches it. */
	guOrtho(proj, 0, rmode->efbHeight, 0, rmode->fbWidth, 0, 1);
	pic_x = 0;
	pic_w = rmode->fbWidth;
#ifdef HW_RVL
	/* A Wii set to 16:9 sends a picture the TV stretches to widescreen:
	 * draw the game's 4:3 in the middle three quarters, with black bars
	 * (the EFB is cleared to black after every copy). */
	if (CONF_GetAspectRatio() == CONF_ASPECT_16_9) {
		pic_w = rmode->fbWidth * 3.0f / 4.0f;
		pic_x = (rmode->fbWidth - pic_w) / 2;
	}
#endif
	GX_LoadProjectionMtx(proj, GX_ORTHOGRAPHIC);
	guMtxIdentity(view);
	GX_LoadPosMtxImm(view, GX_PNMTX0);

	tiles_x = width / TILE;
	tiles_y = height / TILE;
	{
		int i;
		for (i = 0; i < tiles_x * tiles_y; i++) {
			GX_InitTexObjCI(&tex_obj[i], texture + i * TILE * TILE, TILE, TILE, GX_TF_CI8,
			                GX_CLAMP, GX_CLAMP, GX_FALSE, GX_TLUT0);
			GX_InitTexObjLOD(&tex_obj[i], GX_NEAR, GX_NEAR, 0, 0, 0, GX_FALSE, GX_FALSE, GX_ANISO_1);
		}
	}
	GX_InitTlutObj(&tlut_obj, tlut, GX_TL_RGB565, 256);

	video_active = 1;
	fprintf(stderr, "screen: %dx%d EFB, %d-line XFB, %s, %.2f Hz%s%s\n", rmode->fbWidth, rmode->efbHeight,
	        rmode->xfbHeight, (rmode->viTVMode & VI_NON_INTERLACE) ? "progressive" : "interlaced",
	        refresh_hz, pace ? ", each frame shown for two refreshes" : "",
	        pic_w < rmode->fbWidth ? ", 4:3 in 16:9" : "");
	return screen;
}

/* The frame -> 32x32 CI8 textures, in rows; within each, the chip's tiles
 * of 8x4 pixels (32 bytes), in rows. */
static void make_texture(void)
{
	int bx, by, tx, ty, y;
	u64 *out = (u64 *)texture;
	for (by = 0; by < tiles_y; by++)
		for (bx = 0; bx < tiles_x; bx++)
			for (ty = 0; ty < TILE; ty += 4)
				for (tx = 0; tx < TILE; tx += 8)
					for (y = ty; y < ty + 4; y++)
						*out++ = *(const u64 *)((const u8 *)screen->pixels
						         + (by * TILE + y) * screen->pitch + bx * TILE + tx);
	DCFlushRange(texture, screen->w * screen->h);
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
	int next, tx, ty;
	f32 fw, fh;
	(void)x; (void)y; (void)w; (void)h;

	if (s != screen || !video_active) return;
	make_texture();
	DCFlushRange(tlut, sizeof(tlut));
	GX_InvalidateTexAll();
	GX_LoadTlut(&tlut_obj, GX_TLUT0);

	/* Each texture's share of the picture (on PAL, taller than 480 lines;
	 * on a widescreen Wii, narrower than the EFB). */
	fw = pic_w / tiles_x;
	fh = (f32)rmode->efbHeight / tiles_y;
	for (ty = 0; ty < tiles_y; ty++)
		for (tx = 0; tx < tiles_x; tx++) {
			f32 x0 = pic_x + tx * fw, y0 = ty * fh, x1 = x0 + fw, y1 = y0 + fh;
			GX_LoadTexObj(&tex_obj[ty * tiles_x + tx], GX_TEXMAP0);
			GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
			GX_Position2f32(x0, y0); GX_TexCoord2f32(0, 0);
			GX_Position2f32(x1, y0); GX_TexCoord2f32(1, 0);
			GX_Position2f32(x1, y1); GX_TexCoord2f32(1, 1);
			GX_Position2f32(x0, y1); GX_TexCoord2f32(0, 1);
			GX_End();
		}

	next = shown ^ 1;
	GX_CopyDisp(xfb[next], GX_TRUE);
	GX_DrawDone();              /* the texture can be rewritten from here */
	/* The previous frame went up at last_flip; a flip requested after the
	 * next blank takes effect at the one after, two refreshes later. */
	if (pace)
		while (VIDEO_GetRetraceCount() - last_flip < 1) VIDEO_WaitVSync();
	VIDEO_SetNextFramebuffer(xfb[next]);
	VIDEO_Flush();
	VIDEO_WaitVSync();          /* the new frame is on display from here */
	last_flip = VIDEO_GetRetraceCount();
	shown = next;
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
	 * one after changing the palette. */
	memcpy(hw_palette + first, colors, n * sizeof(SDL_Color));
	for (i = 0; i < n; i++)
		tlut[first + i] = (u16)((colors[i].r >> 3) << 11 | (colors[i].g >> 2) << 5 | colors[i].b >> 3);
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

/* Pixels whose colour index in the texture differs from the frame: checks
 * the tiling.  (The picture itself is made by the graphics chip.) */
long port_video_verify(void)
{
	int x, y, w, h;
	long diff = 0;
	if (!video_active) return -1;
	w = screen->w;
	h = screen->h;
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			int block = (y / TILE) * tiles_x + x / TILE;
			int bx = x % TILE, by = y % TILE;
			u8 t = texture[block * TILE * TILE + ((by / 4) * (TILE / 8) + bx / 8) * 32 + (by % 4) * 8 + bx % 8];
			diff += t != ((const u8 *)screen->pixels)[y * screen->pitch + x];
		}
	return diff;
}

const char *port_video_info(void)
{
	static char buf[80];
	snprintf(buf, sizeof(buf), "CI8 textures through an EFB copy, %d-line XFB, %s", rmode->xfbHeight,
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
