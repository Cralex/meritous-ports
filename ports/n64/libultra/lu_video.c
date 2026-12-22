/*
 * lu_video.c - the libultra build's screen: 640x480, interlaced, in
 * 16-bit colour, two framebuffers at the top of memory.
 *
 * The game draws 8-bit frames with a palette.  Each frame goes on the
 * screen as a retail game's 2D background would: a display list for
 * Nintendo's S2DEX2 microcode loads the palette as a TLUT and copies the
 * frame (a CI8 image) into the framebuffer with gSPBgRectCopy.  Emulators
 * that imitate retail games' microcode (GLideN64) draw that, as they
 * don't draw libdragon's.
 *
 * Such emulators draw with the computer's graphics chip and don't put what
 * the RDP draws back into the N64's memory, so the CPU draws everything in
 * the frame, the map included (port_hw_*, as cpu_map in n64_video.c).
 */
#include "lu.h"
#include <PR/gs2dex.h>
#include "lu_dragon.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#include <zlib.h>

#include "SDL.h"
#include "port.h"
#include "n64.h"

#define FB_W 640
#define FB_H 480
#define FB_BYTES (FB_W * FB_H * 2)

/* The framebuffers, 64-byte aligned, at the top of memory; the heap ends
 * below them (lu_sys.c's sbrk). */
static u16 *fb[2];
char *lu_heap_limit;

static SDL_Surface *screen = NULL;
static int video_active = 0;
static Uint8 *frame_buf = NULL;       /* the game's frame (screen->pixels) */

static u16 tlut[256] __attribute__((aligned(16)));    /* the palette, RGBA 5551 */
static SDL_Color hw_palette[256];
static int draw = 0;                  /* the framebuffer to draw next */
static u16 *last_fb = NULL;
static int shown = 0;                 /* frames shown */

unsigned long port_frames_shown = 0;
unsigned long port_frame_hist[64];
static Uint32 last_present = 0;

/* ------------------------------------------------------------------ */
/* The RSP's task */

#define FIFO_SIZE (16 * 1024)
static u64 rdp_fifo[FIFO_SIZE / 8] __attribute__((aligned(16)));
static u64 yield_data[OS_YIELD_DATA_SIZE / 8] __attribute__((aligned(16)));
static Gfx glist[64] __attribute__((aligned(16)));
static uObjBg bg __attribute__((aligned(16)));

static OSMesgQueue sp_queue, dp_queue, retrace_queue;
static OSMesg sp_msg, dp_msg, retrace_msg;

static OSTask task;

static void draw_frame(u16 *target)
{
	Gfx *g = glist;

	gSPSegment(g++, 0, 0);
	gDPPipeSync(g++);
	gDPSetColorImage(g++, G_IM_FMT_RGBA, G_IM_SIZ_16b, FB_W, target);
	gDPSetScissor(g++, G_SC_NON_INTERLACE, 0, 0, FB_W, FB_H);
	gDPPipelineMode(g++, G_PM_1PRIMITIVE);
	gDPSetTexturePersp(g++, G_TP_NONE);
	gDPSetTextureLOD(g++, G_TL_TILE);
	gDPSetTextureDetail(g++, G_TD_CLAMP);
	gDPSetTextureFilter(g++, G_TF_POINT);
	gDPSetTextureConvert(g++, G_TC_FILT);
	gDPSetCombineKey(g++, G_CK_NONE);
	gDPSetAlphaCompare(g++, G_AC_NONE);
	gDPSetColorDither(g++, G_CD_DISABLE);
	gDPSetCycleType(g++, G_CYC_COPY);
	gDPSetRenderMode(g++, G_RM_NOOP, G_RM_NOOP2);
	gDPSetTextureLUT(g++, G_TT_RGBA16);
	gDPLoadTLUT_pal256(g++, tlut);
	gSPBgRectCopy(g++, &bg);
	gDPPipeSync(g++);
	gDPFullSync(g++);
	gSPEndDisplayList(g++);

	osWritebackDCache(glist, (u32)g - (u32)glist);
	task.t.type = M_GFXTASK;
	task.t.flags = OS_TASK_DP_WAIT;
	task.t.ucode_boot = (u64 *)rspbootTextStart;
	task.t.ucode_boot_size = (u32)rspbootTextEnd - (u32)rspbootTextStart;
	task.t.ucode = gspS2DEX2_fifoTextStart;
	task.t.ucode_size = SP_UCODE_SIZE;
	task.t.ucode_data = gspS2DEX2_fifoDataStart;
	task.t.ucode_data_size = SP_UCODE_DATA_SIZE;
	task.t.dram_stack = NULL;
	task.t.dram_stack_size = 0;
	task.t.output_buff = rdp_fifo;
	task.t.output_buff_size = rdp_fifo + FIFO_SIZE / 8;
	task.t.data_ptr = (u64 *)glist;
	task.t.data_size = (u32)g - (u32)glist;
	task.t.yield_data_ptr = yield_data;
	task.t.yield_data_size = OS_YIELD_DATA_SIZE;
	osSpTaskStart(&task);
	lu_wait(&sp_queue);
	lu_wait(&dp_queue);
}

/* ------------------------------------------------------------------ */

void n64_video_init(void)
{
	int mode = osTvType == OS_TV_PAL ? OS_VI_PAL_HPF1 : osTvType == OS_TV_MPAL ? OS_VI_MPAL_HPF1 : OS_VI_NTSC_HPF1;
	u32 top = 0x80000000u + osMemSize;

	fb[1] = (u16 *)((top - FB_BYTES) & ~63u);
	fb[0] = (u16 *)(((u32)fb[1] - FB_BYTES) & ~63u);
	lu_heap_limit = (char *)fb[0];
	memset(fb[0], 0, FB_BYTES);
	memset(fb[1], 0, FB_BYTES);
	osWritebackDCache(fb[0], FB_BYTES);
	osWritebackDCache(fb[1], FB_BYTES);

	osCreateMesgQueue(&sp_queue, &sp_msg, 1);
	osCreateMesgQueue(&dp_queue, &dp_msg, 1);
	osCreateMesgQueue(&retrace_queue, &retrace_msg, 1);
	osSetEventMesg(OS_EVENT_SP, &sp_queue, NULL);
	osSetEventMesg(OS_EVENT_DP, &dp_queue, NULL);
	osViSetEvent(&retrace_queue, NULL, 1);

	osViSetMode(&osViModeTable[mode]);
	osViSetSpecialFeatures(OS_VI_GAMMA_OFF | OS_VI_GAMMA_DITHER_OFF | OS_VI_DIVOT_OFF | OS_VI_DITHER_FILTER_OFF);
	osViBlack(TRUE);
	osViSwapBuffer(fb[1]);
}

/* Called before the first malloc: the heap's end must be known first. */
void lu_video_early(void)
{
	u32 top = 0x80000000u + osMemSize;
	lu_heap_limit = (char *)((((top - FB_BYTES) & ~63u) - FB_BYTES) & ~63u);
}

SDL_Surface *SDL_SetVideoMode(int width, int height, int bpp, Uint32 flags)
{
	(void)flags;
	if (video_active) return screen;
	if (bpp != 8 || width != 640 || height != 480) {
		fprintf(stderr, "Unsupported video mode %dx%d at %d bits.\n", width, height, bpp);
		return NULL;
	}
	screen = port_create_surface(width, height);
	if (screen == NULL) return NULL;
	frame_buf = memalign(64, 640 * 480);
	if (frame_buf == NULL) return NULL;
	memset(frame_buf, 0, 640 * 480);
	free(screen->pixels);
	screen->pixels = frame_buf;
	port_screen = screen;
	video_active = 1;

	memset(&bg, 0, sizeof(bg));
	bg.b.imageX = 0;
	bg.b.imageW = FB_W << 2;
	bg.b.frameX = 0;
	bg.b.frameW = FB_W << 2;
	bg.b.imageY = 0;
	bg.b.imageH = FB_H << 2;
	bg.b.frameY = 0;
	bg.b.frameH = FB_H << 2;
	bg.b.imagePtr = (u64 *)frame_buf;
	bg.b.imageLoad = G_BGLT_LOADTILE;
	bg.b.imageFmt = G_IM_FMT_CI;
	bg.b.imageSiz = G_IM_SIZ_8b;
	bg.b.imagePal = 0;
	bg.b.imageFlip = 0;
	guS2DInitBg(&bg);
	osWritebackDCache(&bg, sizeof(bg));

	fprintf(stderr, "screen: 640x480 interlaced, 16-bit, two framebuffers; frames drawn by S2DEX2 (libultra)\n");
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
	uint64_t t0;
	(void)x; (void)y; (void)w; (void)h;

	if (s != screen || !video_active) return;
	port_audio_pump();
	t0 = get_ticks();
	osWritebackDCache(frame_buf, 640 * 480);
	osWritebackDCache(tlut, sizeof(tlut));

	/* The framebuffer to draw in may still be on the screen until the
	 * swap asked for last time takes effect, at a retrace. */
	while (osViGetCurrentFramebuffer() != osViGetNextFramebuffer()) lu_wait(&retrace_queue);
	draw_frame(fb[draw]);
	osViSwapBuffer(fb[draw]);
	if (shown++ == 0) osViBlack(FALSE);
	last_fb = fb[draw];
	draw ^= 1;

	n64_ticks_video += get_ticks() - t0;
	record_present();
	port_frames_shown++;
	port_audio_pump();
}

int SDL_SetPalette(SDL_Surface *s, int flags, SDL_Color *colors, int first, int n)
{
	int i;
	if (s == NULL || colors == NULL) return 0;
	if (first < 0 || n <= 0 || first + n > 256) return 0;
	if ((flags & SDL_LOGPAL) || s != screen)
		memcpy(s->format->palette->colors + first, colors, n * sizeof(SDL_Color));
	if (!(flags & SDL_PHYSPAL) || s != screen) return 1;
	memcpy(hw_palette + first, colors, n * sizeof(SDL_Color));
	for (i = 0; i < n; i++)
		tlut[first + i] = (u16)((colors[i].r >> 3) << 11 | (colors[i].g >> 3) << 6 |
		                        (colors[i].b >> 3) << 1 | 1);
	return 1;
}

/* Rows of blits, 8 bytes at a time at any alignment (n64_video.c). */
typedef uint64_t u64_unaligned __attribute__((aligned(1), may_alias));

void n64_copy_row(void *dst, const void *src, int n)
{
	Uint8 *d = dst;
	const Uint8 *s = src;
	while (n >= 8) {
		*(u64_unaligned *)d = *(const u64_unaligned *)s;
		d += 8; s += 8; n -= 8;
	}
	while (n-- > 0) *d++ = *s++;
}

/* ------------------------------------------------------------------ */
/* The map (PORT_HWBLIT), drawn by the CPU: the fill of the whole frame is
 * left out, as the map's tiles cover it, and tile rows are copied inline
 * (cpu_map in n64_video.c). */

int port_hw_active = 0;

void port_hw_begin(int scroll_x)
{
	(void)scroll_x;
	if (!video_active || port_hw_active) return;
	port_hw_active = 1;
}

void port_hw_fill(int x, int y, int w, int h, Uint8 color)
{
	int r;
	if (x == 0 && y == 0 && w == 640 && h == 480) return;   /* the tiles cover it */
	for (r = 0; r < h; r++) memset(frame_buf + (y + r) * 640 + x, color, w);
}

void port_hw_blit(SDL_Surface *src, int sx, int sy, int w, int h, int dx, int dy)
{
	const Uint8 *s = (const Uint8 *)src->pixels + sy * src->pitch + sx;
	Uint8 *d = frame_buf + dy * 640 + dx;
	int r;
	if (w == 32 && ((uintptr_t)s & 7) == 0 && (src->pitch & 7) == 0) {
		for (r = 0; r < h; r++, s += src->pitch, d += 640) {
			const uint64_t *q = (const uint64_t *)s;
			uint64_t a = q[0], b = q[1], c = q[2], e = q[3];
			((u64_unaligned *)d)[0] = a;
			((u64_unaligned *)d)[1] = b;
			((u64_unaligned *)d)[2] = c;
			((u64_unaligned *)d)[3] = e;
		}
	} else {
		for (r = 0; r < h; r++, s += src->pitch, d += 640) n64_copy_row(d, s, w);
	}
}

void port_hw_end(void)
{
	port_hw_active = 0;
}

void n64_hw_verify(int on)
{
	(void)on;
	fprintf(stderr, "map check: none in the libultra build (the CPU draws the map)\n");
}

/* ------------------------------------------------------------------ */
/* Test hooks */

/* Pixels of the framebuffer last shown that aren't the frame's colour
 * through the palette.  Only where the emulator puts the RDP's drawing in
 * memory (not GLideN64, normally). */
long port_video_verify(void)
{
	long diff = 0;
	int x, y;
	if (!video_active || last_fb == NULL) return -1;
	osInvalDCache(last_fb, FB_BYTES);
	for (y = 0; y < FB_H; y++) {
		const u16 *row = last_fb + y * FB_W;
		const Uint8 *src = frame_buf + y * 640;
		for (x = 0; x < FB_W; x++) diff += row[x] != tlut[src[x]];
	}
	return diff;
}

const char *port_video_info(void)
{
	return "CI8 frame through S2DEX2's background copy (libultra), 640x480 interlaced, 16-bit";
}

static void put16(uint8_t *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
static void put32(uint8_t *p, unsigned long v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

/* The game's frame with the palette on display, as an 8-bit BMP, written
 * to the log as hex lines (as in n64_video.c). */
static void shot_out(z_stream *zs, const char *file, uint8_t *out, size_t out_size, int flush)
{
	do {
		size_t n, off;
		zs->next_out = out;
		zs->avail_out = out_size;
		deflate(zs, flush);
		n = out_size - zs->avail_out;
		for (off = 0; off < n; off += 64) {
			char line[200], *o = line;
			size_t j, m = n - off < 64 ? n - off : 64;
			o += sprintf(o, "shot %s ", file);
			for (j = 0; j < m; j++) o += sprintf(o, "%02x", out[off + j]);
			fprintf(stderr, "%s\n", line);
		}
	} while (zs->avail_out == 0);
}

int port_save_displayed(const char *file)
{
	static uint8_t head[14 + 40 + 1024], row[640], out[1024];
	z_stream zs;
	int row_size, y, i;
	unsigned long data_size, size;
	uint8_t *p;

	if (screen == NULL || screen->w > (int)sizeof(row)) return -1;
	row_size = (screen->w + 3) & ~3;
	data_size = (unsigned long)row_size * screen->h;
	size = sizeof(head) + data_size;

	memset(head, 0, sizeof(head));
	p = head;
	p[0] = 'B'; p[1] = 'M';
	put32(p + 2, size);
	put32(p + 10, sizeof(head));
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

	memset(&zs, 0, sizeof(zs));
	if (deflateInit2(&zs, 6, Z_DEFLATED, 10, 2, Z_DEFAULT_STRATEGY) != Z_OK) return -1;
	zs.next_in = head;
	zs.avail_in = sizeof(head);
	shot_out(&zs, file, out, sizeof(out), Z_NO_FLUSH);
	memset(row, 0, sizeof(row));
	for (y = screen->h - 1; y >= 0; y--) {
		memcpy(row, (uint8_t *)screen->pixels + y * screen->pitch, screen->w);
		zs.next_in = row;
		zs.avail_in = row_size;
		shot_out(&zs, file, out, sizeof(out), y == 0 ? Z_FINISH : Z_NO_FLUSH);
	}
	deflateEnd(&zs);
	return 0;
}
