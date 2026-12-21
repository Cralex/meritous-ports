/*
 * n64_video.c - the N64 prototype's screen: 640x480, interlaced, in 16-bit
 * colour (two framebuffers of 615 KB, 656 pixels wide).
 *
 * The game draws 8-bit frames with a palette.  The RDP turns each into the
 * framebuffer's colours itself: the frame is a CI8 texture, the palette a
 * TLUT, and copy mode looks each pixel up as it copies (rdpq_tex_blit cuts
 * the frame into pieces that fit the RDP's texture memory).  The CPU only
 * writes the frame back from its cache first.
 *
 * The RDP also draws the map into the game's frame (see the end of this
 * file), which is why the frame can start one byte into its buffer.
 *
 * The whole frame is on the TV (see show_whole_frame): the VI's standard
 * timing shows 474 of its 480 lines and blanks 8 pixels at each side,
 * where the game draws its status lines.
 *
 * Built with N64_CPU_DRAW (meritous-compat.z64), the RSP is never used:
 * the CPU writes the RDP's commands itself (see rdp_run), and the screen
 * is libdragon's standard 640x480.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#include <libdragon.h>
#include <zlib.h>

#include "SDL.h"
#include "port.h"
#include "n64.h"

static SDL_Surface *screen = NULL;
static int video_active = 0;

/* The frame's buffer: 64-byte aligned, as the RDP needs of an image it
 * draws into, with a row to spare.  The game's frame (screen->pixels)
 * starts at its first or second byte (frame_shift; see port_hw_begin). */
static Uint8 *frame_buf = NULL;
static int frame_shift = 0;
#define FRAME_BUF_ROWS 481

static uint16_t tlut[256] __attribute__((aligned(16)));  /* the palette, RGBA 5551 */
static SDL_Color hw_palette[256];     /* the palette in effect */
static surface_t *last_fb = NULL;     /* the framebuffer last shown */

unsigned long port_frames_shown = 0;
unsigned long port_frame_hist[64];
static Uint32 last_present = 0;

/* The framebuffers are FB_MARGIN pixels wider than the frame on each side,
 * and stay black there. */
#define FB_MARGIN 8

#ifdef N64_CPU_DRAW
/* ------------------------------------------------------------------ */
/* The RDP without the RSP.  rdpq sends the RDP's commands through code
 * running on the RSP, which emulators that imitate the RSP's code for
 * retail games ("high-level emulation"), such as RetroArch's ParaLLEl-N64,
 * don't run.  They do run commands the CPU gives the RDP itself.  So in
 * this build the CPU writes the commands into a list, starts the RDP on
 * it, and waits for it to finish.  The commands are the ones rdpq would
 * send for the same drawing. */
#define DP_REG(n) ((volatile uint32_t *)0xA4100000)[n]   /* start, end, current, status */
#define RDP_WORDS 4096                  /* the list: 32 KB */
static uint64_t *rdp_list;              /* uncached */
static int rdp_n;

#define RDP_CMD(id) ((uint64_t)(id) << 56)
/* A point in 10.2 fixed point, as most commands take them. */
#define RDP_XY(x, y) ((uint64_t)(((x) * 4) & 0xFFF) << 12 | (uint64_t)(((y) * 4) & 0xFFF))

static void rdp_run(void)
{
	uint32_t start, end;
	uint64_t t0;
	if (rdp_n == 0) return;
	start = PhysicalAddr(rdp_list);
	end = start + rdp_n * 8;
	DP_REG(3) = 1;                      /* the list is in RDRAM */
	DP_REG(0) = start;
	DP_REG(1) = end;
	t0 = get_ticks_ms();
	while ((DP_REG(3) & 0x60) || DP_REG(2) != end)   /* its pipeline or command reader busy */
		if (get_ticks_ms() - t0 > 1000) {
			fprintf(stderr, "screen: the RDP didn't finish (status %08lx)\n", (unsigned long)DP_REG(3));
			break;
		}
	rdp_n = 0;
}

/* Room for n words; a full list is run first (a command is never split). */
static uint64_t *rdp_room(int n)
{
	if (rdp_n + n > RDP_WORDS) rdp_run();
	rdp_n += n;
	return rdp_list + rdp_n - n;
}
static void rdp1(uint64_t a) { *rdp_room(1) = a; }

/* Draws into buf: 16-bit pixels, w by h. */
static void rdp_target(void *buf, int w, int h)
{
	rdp1(RDP_CMD(0x27));                                    /* sync pipe */
	rdp1(RDP_CMD(0x3F) | (uint64_t)2 << 51 | (uint64_t)(w - 1) << 32 | PhysicalAddr(buf));
	rdp1(RDP_CMD(0x2D) | RDP_XY(0, 0) << 32 | RDP_XY(w, h));   /* scissor */
}

static void rdp_fill_mode(void)
{
	rdp1(RDP_CMD(0x27));
	rdp1(RDP_CMD(0x2F) | (uint64_t)3 << 52);                /* other modes: fill */
}

static void rdp_fill_color(uint32_t c)
{
	rdp1(RDP_CMD(0x27));
	rdp1(RDP_CMD(0x37) | c);
}

/* Rectangles take their last column and row in fill and copy modes. */
static void rdp_fill_rect(int x0, int y0, int x1, int y1)
{
	rdp1(RDP_CMD(0x36) | RDP_XY(x1 - 1, y1 - 1) << 32 | RDP_XY(x0, y0));
}

/* Copy mode, with the palette in TMEM (tlut) or without. */
static void rdp_copy_mode(int tlut)
{
	rdp1(RDP_CMD(0x27));
	rdp1(RDP_CMD(0x2F) | (uint64_t)2 << 52 | (uint64_t)tlut << 47);
}

/* Texels s0..s1-1, t0..t1-1 of tex (16-bit) into TMEM, for tile 0.  The
 * load starts on a whole 8 bytes. */
static void rdp_load16(const surface_t *tex, int s0, int t0, int s1, int t1)
{
	int line;
	s0 &= ~3;
	line = ((s1 - s0) * 2 + 7) / 8;
	rdp1(RDP_CMD(0x26));                                    /* sync load */
	rdp1(RDP_CMD(0x3D) | (uint64_t)2 << 51 | (uint64_t)(tex->stride / 2 - 1) << 32 | PhysicalAddr(tex->buffer));
	rdp1(RDP_CMD(0x28));                                    /* sync tile */
	rdp1(RDP_CMD(0x35) | (uint64_t)2 << 51 | (uint64_t)line << 41);   /* tile 0: RGBA16 at TMEM 0 */
	rdp1(RDP_CMD(0x34) | RDP_XY(s0, t0) << 32 | RDP_XY(s1 - 1, t1 - 1));
}

/* Copies x0..x1-1, y0..y1-1 from tile 0's texel (s, t), in copy mode. */
static void rdp_copy_rect(int x0, int y0, int x1, int y1, int s, int t)
{
	uint64_t *p = rdp_room(2);
	p[0] = RDP_CMD(0x24) | RDP_XY(x1 - 1, y1 - 1) << 32 | RDP_XY(x0, y0);
	p[1] = (uint64_t)((s << 5) & 0xFFFF) << 48 | (uint64_t)((t << 5) & 0xFFFF) << 32 |
	       (uint64_t)(4 << 10) << 16 | (1 << 10);       /* 4 texels a step across in copy mode */
}

/* Whether what the RDP draws reaches memory: in an emulator that draws
 * with the computer's graphics chip instead (as ParaLLEl-N64's GLideN64,
 * glide64 and Rice do), only the picture on the screen may be copied back,
 * so the map, which the RDP draws into the game's frame, would be lost.
 * The RDP fills a small image and copies a texture into another, and the
 * CPU reads them back.  If either is wrong, the CPU draws the map. */
static int rdp_reaches_memory;

static void rdp_load16(const surface_t *tex, int s0, int t0, int s1, int t1);
static void rdp_copy_rect(int x0, int y0, int x1, int y1, int s, int t);

static void rdp_check_memory(void)
{
	uint32_t *fill = malloc_uncached(64), *copy = malloc_uncached(64), *tex = malloc_uncached(64);
	surface_t t;
	int i, ok = 1;
	if (fill == NULL || copy == NULL || tex == NULL) return;
	for (i = 0; i < 16; i++) {
		fill[i] = copy[i] = 0;
		tex[i] = 0x9E37A5C3u * (i + 1);
	}
	t = surface_make(tex, FMT_RGBA16, 8, 4, 16);
	rdp_target(fill, 8, 4);
	rdp_fill_mode();
	rdp_fill_color(0x5A3CC3A5u);
	rdp_fill_rect(0, 0, 8, 4);
	rdp_target(copy, 8, 4);
	rdp_copy_mode(0);
	rdp_load16(&t, 0, 0, 8, 4);
	rdp_copy_rect(0, 0, 8, 4, 0, 0);
	rdp1(RDP_CMD(0x29));
	rdp_run();
	for (i = 0; i < 16; i++) ok &= fill[i] == 0x5A3CC3A5u && copy[i] == tex[i];
	rdp_reaches_memory = ok;
	fprintf(stderr, "screen: %s\n", ok ? "the RDP's drawing reaches memory: it draws the map"
	        : "the RDP's drawing doesn't reach memory (the emulator draws with the computer's graphics chip): the CPU draws the map");
	free_uncached(fill); free_uncached(copy); free_uncached(tex);
}

/* w x h texels from (s, t) of tex to (x, y), loaded in pieces that fit
 * TMEM. */
static void rdp_blit16(const surface_t *tex, int x, int y, int s, int t, int w, int h)
{
	int line = (((s + w) - (s & ~3)) * 2 + 7) / 8 * 8, rows = 4096 / line, r;
	for (r = 0; r < h; r += rows) {
		int n = h - r < rows ? h - r : rows;
		rdp_load16(tex, s, t + r, s + w, t + r + n);
		rdp_copy_rect(x, y + r, x + w, y + r + n, s, t + r);
	}
}
#endif

/* The VI's registers (libdragon keeps its own definitions private). */
#define VI_REG(n) ((volatile uint32_t *)0xA4400000)[n]
#define VI_H_VIDEO_REG VI_REG(9)
#define VI_V_VIDEO_REG VI_REG(10)
#define VI_X_SCALE_REG VI_REG(12)

/* libdragon's timing for 640x480 (the standard one) starts the picture
 * where the TV's active line does and ends it 474 lines down.  The VI
 * doesn't show the first 8 pixels or the last 7 of a picture that starts
 * inside the active line, and the game's status lines are at its edges:
 * at the top, text from x = 3; at the bottom, rows 466 to 479.  So the
 * picture starts FB_MARGIN pixels earlier and ends as many later, on the
 * framebuffer's black margins, at one framebuffer pixel per screen pixel,
 * and it runs to 480 lines (half-lines, counted from its start). */
#ifndef N64_CPU_DRAW
static void show_whole_frame(void)
{
	uint32_t h = VI_H_VIDEO_REG, v = VI_V_VIDEO_REG;
	uint32_t h_start = (h >> 16) & 0x3FF, h_end = h & 0x3FF;
	uint32_t v_start = (v >> 16) & 0x3FF;
	VI_H_VIDEO_REG = (h_start - FB_MARGIN) << 16 | (h_end + FB_MARGIN);
	VI_V_VIDEO_REG = v_start << 16 | (v_start + 480);
	VI_X_SCALE_REG = 0x400;         /* 1.0: no scaling across */
	fprintf(stderr, "screen: VI picture %03lx-%03lx across, %03lx-%03lx down (half-lines)\n",
	        (unsigned long)(VI_H_VIDEO_REG >> 16 & 0x3FF), (unsigned long)(VI_H_VIDEO_REG & 0x3FF),
	        (unsigned long)(VI_V_VIDEO_REG >> 16 & 0x3FF), (unsigned long)(VI_V_VIDEO_REG & 0x3FF));
}
#endif

void n64_video_init(void)
{
#ifdef N64_CPU_DRAW
	display_init(RESOLUTION_640x480, DEPTH_16_BPP, 2, GAMMA_NONE, FILTERS_RESAMPLE);
	rdp_list = malloc_uncached(RDP_WORDS * 8);
	rdp_check_memory();
#else
	display_init((resolution_t){ 640 + 2 * FB_MARGIN, 480, true }, DEPTH_16_BPP, 2,
	             GAMMA_NONE, FILTERS_DISABLED);
	show_whole_frame();
	rdpq_init();
#endif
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
	frame_buf = memalign(64, 640 * FRAME_BUF_ROWS);
	if (frame_buf == NULL) return NULL;
	memset(frame_buf, 0, 640 * FRAME_BUF_ROWS);
	free(screen->pixels);
	screen->pixels = frame_buf;
	port_screen = screen;
	video_active = 1;
#ifdef N64_CPU_DRAW
	fprintf(stderr, "screen: 640x480 interlaced, 16-bit, two framebuffers; frames drawn by the RDP, without the RSP\n");
#else
	fprintf(stderr, "screen: 640x480 interlaced, 16-bit, two framebuffers; frames drawn by the RDP\n");
#endif
	return screen;
}

#ifdef N64_CPU_DRAW
/* The frame through the palette into fb, as rdpq_tex_blit would: the
 * palette into TMEM's upper half, then the frame (8-bit) three rows at a
 * time, 641 texels a row as the frame can start one byte in (frame_shift).
 * The CPU has written both back from its cache. */
static void rdp_present(surface_t *fb)
{
	int y;
	rdp_target(fb->buffer, 640, 480);
	rdp_copy_mode(1);
	rdp1(RDP_CMD(0x26));
	rdp1(RDP_CMD(0x3D) | (uint64_t)2 << 51 | (uint64_t)(256 - 1) << 32 | PhysicalAddr(tlut));
	rdp1(RDP_CMD(0x28));
	rdp1(RDP_CMD(0x35) | (uint64_t)0x100 << 32 | (uint64_t)7 << 24);   /* tile 7 at TMEM 0x800 */
	rdp1(RDP_CMD(0x30) | RDP_XY(0, 0) << 32 | (uint64_t)7 << 24 | RDP_XY(255, 0));   /* load the palette */
	rdp1(RDP_CMD(0x26));
	rdp1(RDP_CMD(0x3D) | (uint64_t)2 << 53 | (uint64_t)1 << 51 | (uint64_t)(640 - 1) << 32 | PhysicalAddr(frame_buf));
	rdp1(RDP_CMD(0x28));
	rdp1(RDP_CMD(0x35) | (uint64_t)2 << 53 | (uint64_t)1 << 51 | (uint64_t)81 << 41);   /* tile 0: CI8, rows of 81 words */
	for (y = 0; y < 480; y += 3) {
		int n = 480 - y < 3 ? 480 - y : 3;
		rdp1(RDP_CMD(0x26));
		rdp1(RDP_CMD(0x34) | RDP_XY(0, y) << 32 | RDP_XY(640, y + n - 1));
		rdp_copy_rect(0, y, 640, y + n, frame_shift, y);
	}
	rdp1(RDP_CMD(0x29));                /* sync full */
	rdp_run();
}
#endif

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
	surface_t *fb, frame;
	uint64_t t0;
	(void)x; (void)y; (void)w; (void)h;

	if (s != screen || !video_active) return;
	port_audio_pump();
	t0 = get_ticks();
	data_cache_hit_writeback(frame_buf, 640 * FRAME_BUF_ROWS);
	data_cache_hit_writeback(tlut, sizeof(tlut));

	fb = display_get();             /* waits for a framebuffer that's free */
#ifdef N64_CPU_DRAW
	(void)frame;
	rdp_present(fb);
	display_show(fb);
#else
	rdpq_attach(fb, NULL);
	rdpq_set_mode_copy(false);
	rdpq_mode_tlut(TLUT_RGBA16);
	rdpq_tex_upload_tlut(tlut, 0, 256);
	/* 641 wide: when the frame starts one byte in, each row's last pixel
	 * is the byte after the buffer's row. */
	frame = surface_make(frame_buf, FMT_CI8, 641, FRAME_BUF_ROWS, 640);
	rdpq_tex_blit(&frame, FB_MARGIN, 0, &(rdpq_blitparms_t){ .s0 = frame_shift, .width = 640, .height = 480 });
	rdpq_detach_show();
	rspq_wait();                    /* the frame can be drawn on again from here */
#endif
	last_fb = fb;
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
	/* The new colours appear with the next frame; the game always draws
	 * one after changing the palette. */
	memcpy(hw_palette + first, colors, n * sizeof(SDL_Color));
	for (i = 0; i < n; i++)
		tlut[first + i] = (uint16_t)((colors[i].r >> 3) << 11 | (colors[i].g >> 3) << 6 |
		                             (colors[i].b >> 3) << 1 | 1);
	return 1;
}

/* Copies a row of a blit.  The map is 32x32 tiles, so 32-byte rows,
 * mostly not on 8-byte boundaries: the VR4300's unaligned loads and stores
 * (which GCC uses for the unaligned type) copy 8 bytes in four
 * instructions, without newlib memcpy's work per call.  It matters where
 * the CPU draws the map, as meritous-compat.z64 does in some emulators,
 * which count each instruction alike: about 10,000 rows a frame. */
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
/* Test hooks */

/* Pixels of the framebuffer last shown that aren't the frame's colour
 * through the palette: checks the RDP's work. */
long port_video_verify(void)
{
	long diff = 0;
	int x, y;
	if (!video_active || last_fb == NULL) return -1;
#ifdef N64_CPU_DRAW
	for (y = 0; y < screen->h; y++) {
		const uint16_t *row = (const uint16_t *)((const uint8_t *)last_fb->buffer + y * last_fb->stride);
		const Uint8 *src = (const Uint8 *)screen->pixels + y * screen->pitch;
		for (x = 0; x < screen->w; x++)
			diff += row[x] != tlut[src[x]];
	}
	return diff;
#else
	rspq_wait();
	for (y = 0; y < screen->h; y++) {
		const uint16_t *row = (const uint16_t *)((const uint8_t *)last_fb->buffer + y * last_fb->stride);
		const Uint8 *src = (const Uint8 *)screen->pixels + y * screen->pitch;
		for (x = 0; x < screen->w; x++)
			diff += row[FB_MARGIN + x] != tlut[src[x]];
		for (x = 0; x < FB_MARGIN; x++)     /* the margins stay black */
			diff += (row[x] >> 1) != 0 || (row[FB_MARGIN + screen->w + x] >> 1) != 0;
	}
	return diff;
#endif
}

const char *port_video_info(void)
{
#ifdef N64_CPU_DRAW
	return "CI8 frame through the RDP's TLUT (commands from the CPU), 640x480 interlaced, 16-bit";
#else
	return "CI8 frame through the RDP's TLUT, 640x480 interlaced, 16-bit, the whole frame shown";
#endif
}

static void put16(uint8_t *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
static void put32(uint8_t *p, unsigned long v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

/* The game's frame with the palette on display, as an 8-bit BMP.  There's
 * nowhere to write files, so the BMP is compressed with zlib and written
 * to the log as hex lines ("shot <name> <hex>"), which
 * ports/dreamcast/shots.py turns back into files.  It's compressed as it's
 * made, a row at a time with a small window, so that it needs only a few
 * KB: during play there isn't room for the whole picture twice. */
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


/* ------------------------------------------------------------------ */
/* The map, drawn by the RDP (PORT_HWBLIT, ports/common/shim/port.h).
 *
 * The CPU is slow at writing memory: clearing the 640x480 frame takes it
 * 19 ms, and copying the map's tiles 29 ms.  So while the game draws the
 * map (DrawLevel), its fill and tile blits are queued for the RDP.
 *
 * The RDP's copy mode only draws into 16-bit images, so it draws into the
 * frame as one: 320 16-bit pixels a row, each two of the game's 8-bit
 * pixels, with the tile sheets read as 16-bit textures the same way.
 * Copy mode moves 16-bit texels as they are, so the bytes arrive intact,
 * but only in pairs that start on an even byte.  The map's tiles lie on a
 * 32-pixel grid scrolled by the map's position: when that is odd, the game's
 * frame is moved one byte into its buffer for the frame (frame_shift), so
 * the tiles' edges fall on even bytes again; the final copy to the screen
 * starts one byte in.  What doesn't fall into whole pairs (the frame's
 * first and last columns when it's moved, and any blit or fill that isn't
 * aligned like the map) is done by the CPU: the odd columns once the RDP
 * has finished, anything else straight away, after waiting for the RDP.
 *
 * The frame is written back from the CPU's cache and dropped from it when
 * the RDP starts, so that the CPU, which draws everything else on top
 * afterwards, reads what the RDP drew. */

int port_hw_active = 0;
static int hw_attached = 0;
static enum { HW_NONE, HW_FILL, HW_COPY } hw_mode;
static Uint8 hw_fill_color;      /* in the RDP's register now */

/* Columns left for the CPU: h pixels down from dst, from src. */
struct hw_column { Uint8 *dst; const Uint8 *src; int src_pitch, h; };
#define HW_MAX_COLUMNS 64
static struct hw_column hw_columns[HW_MAX_COLUMNS];
static int hw_ncolumns = 0;

static unsigned long hw_cpu_ops = 0;   /* done by the CPU instead */

static void hw_flush_copies(void);

static void hw_attach(void)
{
	data_cache_hit_writeback_invalidate(frame_buf, 640 * FRAME_BUF_ROWS);
#ifdef N64_CPU_DRAW
	rdp_target(frame_buf, 320, FRAME_BUF_ROWS);
#else
	{
		surface_t view = surface_make(frame_buf, FMT_RGBA16, 320, FRAME_BUF_ROWS, 640);
		rdpq_attach(&view, NULL);
	}
#endif
	hw_mode = HW_NONE;
	hw_attached = 1;
}

/* Waits for the RDP and does the columns left for the CPU. */
static void hw_finish(void)
{
	int i, r;
	if (!hw_attached) return;
	hw_flush_copies();
#ifdef N64_CPU_DRAW
	rdp1(RDP_CMD(0x29));                /* sync full */
	rdp_run();
#else
	rdpq_detach_wait();
#endif
	hw_attached = 0;
	for (i = 0; i < hw_ncolumns; i++) {
		struct hw_column *c = &hw_columns[i];
		for (r = 0; r < c->h; r++) c->dst[r * 640] = c->src[r * c->src_pitch];
	}
	hw_ncolumns = 0;
}

/* Before the CPU draws into the frame itself. */
static void hw_cpu_takes_over(void)
{
	hw_finish();
	hw_cpu_ops++;
}

static void hw_column(Uint8 *dst, const Uint8 *src, int src_pitch, int h)
{
	if (hw_ncolumns == HW_MAX_COLUMNS) hw_finish();   /* the RDP is waited for, and attached again */
	if (!hw_attached) hw_attach();
	hw_columns[hw_ncolumns].dst = dst;
	hw_columns[hw_ncolumns].src = src;
	hw_columns[hw_ncolumns].src_pitch = src_pitch;
	hw_columns[hw_ncolumns].h = h;
	hw_ncolumns++;
}

/* For testing (the 'r' command): the same drawing done by the CPU into a
 * second frame, and compared with the RDP's. */
struct hw_op { SDL_Surface *src; int sx, sy, w, h, dx, dy; Uint8 color; };
static struct hw_op *hw_ops = NULL;
static int hw_nops = 0, hw_ops_cap = 0;
static int hw_verify = 0;
static Uint8 *hw_shadow = NULL;
static unsigned long hw_frames = 0, hw_bad_frames = 0, hw_bad_pixels = 0, hw_shifted_frames = 0;

static void hw_record(SDL_Surface *src, int sx, int sy, int w, int h, int dx, int dy, Uint8 color)
{
	if (!hw_verify) return;
	if (hw_nops == hw_ops_cap) {
		struct hw_op *n = realloc(hw_ops, (hw_ops_cap + 256) * sizeof(*n));
		if (n == NULL) return;
		hw_ops = n;
		hw_ops_cap += 256;
	}
	hw_ops[hw_nops].src = src;
	hw_ops[hw_nops].sx = sx; hw_ops[hw_nops].sy = sy;
	hw_ops[hw_nops].w = w;   hw_ops[hw_nops].h = h;
	hw_ops[hw_nops].dx = dx; hw_ops[hw_nops].dy = dy;
	hw_ops[hw_nops].color = color;
	hw_nops++;
}

#ifdef N64_CPU_DRAW
/* Where the RDP's drawing doesn't reach memory, the CPU draws the map,
 * through the same hooks, with less work than the shared code would do:
 * those emulators count each instruction alike, at about a third of the
 * N64's speed, and the map is most of a frame's drawing.  The whole-frame
 * fill is left out, as the map's tiles (21 by 16 of them, whatever the
 * scroll) cover it all, and tile rows are copied inline. */
static int cpu_map;

static void cpu_map_blit(SDL_Surface *src, int sx, int sy, int w, int h, int dx, int dy)
{
	const Uint8 *s = (const Uint8 *)src->pixels + sy * src->pitch + sx;
	Uint8 *d = (Uint8 *)screen->pixels + dy * 640 + dx;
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
#endif

void port_hw_begin(int scroll_x)
{
	if (!video_active || port_hw_active) return;
#ifdef N64_CPU_DRAW
	if (!rdp_reaches_memory) {
		frame_shift = 0;
		screen->pixels = frame_buf;
		hw_nops = 0;
		cpu_map = 1;
		port_hw_active = 1;
		return;
	}
#endif
	/* The map's tiles are drawn at x = 32 * n - scroll_x % 32: when that's
	 * odd, the frame starts at the buffer's second byte, so that they
	 * start on even bytes.  The map is drawn whole over the old frame. */
	frame_shift = scroll_x & 1;
	screen->pixels = frame_buf + frame_shift;
	if (frame_shift) hw_shifted_frames++;
	hw_nops = 0;
	hw_ncolumns = 0;
	port_hw_active = 1;
	hw_attach();
}

void port_hw_fill(int x, int y, int w, int h, Uint8 color)
{
#ifndef N64_CPU_DRAW
	extern void __rdpq_write8_syncchange(uint32_t cmd_id, uint32_t arg0, uint32_t arg1, uint32_t autosync);
#endif
	hw_record(NULL, 0, 0, w, h, x, y, color);
#ifdef N64_CPU_DRAW
	if (cpu_map) {
		int r;
		if (x == 0 && y == 0 && w == 640 && h == 480) return;   /* the tiles cover it */
		for (r = 0; r < h; r++) memset((Uint8 *)screen->pixels + (y + r) * 640 + x, color, w);
		return;
	}
#endif
	if (x != 0 || y != 0 || w != 640 || h != 480 || hw_ncolumns > 0) {
		/* Only a fill of the whole frame (as the map's) is the RDP's:
		 * filling the buffer whole is right however the frame lies in it. */
		int r;
		hw_cpu_takes_over();
		for (r = 0; r < h; r++) memset((Uint8 *)screen->pixels + (y + r) * 640 + x, color, w);
		return;
	}
	if (!hw_attached) hw_attach();
	hw_flush_copies();
	/* The fill colour goes to the RDP's register as it is, the colour
	 * index in each of its four bytes.  (rdpq_set_fill_color converts a
	 * colour for the image's format.) */
	if (hw_mode != HW_FILL) {
#ifdef N64_CPU_DRAW
		rdp_fill_mode();
#else
		rdpq_set_mode_fill(RGBA32(0, 0, 0, 0));
#endif
		hw_mode = HW_FILL;
		hw_fill_color = ~color;
	}
	if (color != hw_fill_color) {
#ifdef N64_CPU_DRAW
		rdp_fill_color(color * 0x01010101u);
#else
		__rdpq_write8_syncchange(RDPQ_CMD_SET_FILL_COLOR, 0, color * 0x01010101u, AUTOSYNC_PIPE);
#endif
		hw_fill_color = color;
	}
#ifdef N64_CPU_DRAW
	rdp_fill_rect(0, 0, 320, FRAME_BUF_ROWS);
#else
	rdpq_fill_rectangle(0, 0, 320, FRAME_BUF_ROWS);
#endif
}

/* The RDP reads textures whose rows are at most 1024 texels apart, with
 * coordinates below 1024 (the end of the area included), and the map's
 * tile sheets are 2048 pixels wide.  The first time a surface wider than
 * 1024 bytes is blitted, a copy is made with its rows cut into pieces of
 * 1024, one band below another, and kept: the tile sheets never change
 * once loaded (the fog sheet is made before its first blit).  128 KB for
 * the two. */
#define HW_BAND 1024
static struct { SDL_Surface *src; Uint8 *pixels; } hw_wide[4];

static Uint8 *hw_banded(SDL_Surface *src)
{
	int i, band, bands = (src->w + HW_BAND - 1) / HW_BAND, y;
	Uint8 *p;
	for (i = 0; i < 4 && hw_wide[i].src != NULL; i++)
		if (hw_wide[i].src == src) return hw_wide[i].pixels;
	if (i == 4) return NULL;
	p = memalign(16, (size_t)HW_BAND * src->h * bands);
	if (p == NULL) return NULL;
	memset(p, 0, (size_t)HW_BAND * src->h * bands);
	for (band = 0; band < bands; band++) {
		int x0 = band * HW_BAND, n = src->w - x0 < HW_BAND ? src->w - x0 : HW_BAND;
		for (y = 0; y < src->h; y++)
			memcpy(p + ((size_t)band * src->h + y) * HW_BAND, (Uint8 *)src->pixels + y * src->pitch + x0, n);
	}
	data_cache_hit_writeback(p, (size_t)HW_BAND * src->h * bands);
	hw_wide[i].src = src;
	hw_wide[i].pixels = p;
	fprintf(stderr, "map: a %dx%d sheet copied in %d bands for the RDP\n", src->w, src->h, bands);
	return p;
}

/* Copies, in 16-bit texels and pixels.  rdpq_tex_blit plans the loading
 * of the texture on each call, which takes the CPU about 50 us: 17 ms for
 * the map's 300-odd tiles.  But a screen of the map uses a few dozen
 * different tiles, so copies are queued, and each 16x32 block of a texture
 * (a 32x32 tile of 8-bit pixels) is loaded into TMEM once and drawn
 * wherever it's used.  Copies that don't fit in such a block are blitted
 * as they come. */
struct hw_copy { const surface_t *tex; int s, t, w, h, x, y, next; };

/* The RDP's copies: through rdpq, or the CPU's own commands. */
#ifdef N64_CPU_DRAW
#define HW_BLIT(tex, x, y, s, t, w, h)  rdp_blit16(tex, x, y, s, t, w, h)
#define HW_LOAD_BLOCK(tex, s, t)        rdp_load16(tex, s, t, (s) + 16, (t) + 32)
#define HW_RECT(x, y, w, h, s, t)       rdp_copy_rect(x, y, (x) + (w), (y) + (h), s, t)
#define HW_COPY_MODE()                  rdp_copy_mode(0)
#else
#define HW_BLIT(tex, x, y, s, t, w, h)  rdpq_tex_blit(tex, x, y, &(rdpq_blitparms_t){ .s0 = (s), .t0 = (t), .width = (w), .height = (h) })
#define HW_LOAD_BLOCK(tex, s, t)        rdpq_tex_upload_sub(TILE0, tex, NULL, s, t, (s) + 16, (t) + 32)
#define HW_RECT(x, y, w, h, s, t)       rdpq_texture_rectangle(TILE0, x, y, (x) + (w), (y) + (h), s, t)
#define HW_COPY_MODE()                  rdpq_set_mode_copy(false)
#endif
#define HW_MAX_COPIES 512
#define HW_MAX_BLOCKS 128
static struct hw_copy hw_copies[HW_MAX_COPIES];
static int hw_ncopies = 0;
static surface_t hw_texs[8];         /* the textures the queued copies use */
static int hw_ntexs = 0;

static void hw_copy_mode(void)
{
	if (hw_mode != HW_COPY) {
		HW_COPY_MODE();
		hw_mode = HW_COPY;
	}
}

/* Draws the queued copies, a block at a time. */
static void hw_flush_copies(void)
{
	struct { const surface_t *tex; int s, t, first, last; } blocks[HW_MAX_BLOCKS];
	int nblocks = 0, i, b;
	if (hw_ncopies == 0) return;
	hw_copy_mode();
	for (i = 0; i < hw_ncopies; i++) {
		struct hw_copy *c = &hw_copies[i];
		int s = c->s & ~15, t = c->t & ~31;
		c->next = -1;
		for (b = 0; b < nblocks; b++)
			if (blocks[b].tex == c->tex && blocks[b].s == s && blocks[b].t == t) break;
		if (b == nblocks) {
			if (nblocks == HW_MAX_BLOCKS) {         /* (not with the map) */
				HW_BLIT(c->tex, c->x, c->y, c->s, c->t, c->w, c->h);
				continue;
			}
			blocks[b].tex = c->tex;
			blocks[b].s = s;
			blocks[b].t = t;
			blocks[b].first = i;
			nblocks++;
		} else {
			hw_copies[blocks[b].last].next = i;
		}
		blocks[b].last = i;
	}
	for (b = 0; b < nblocks; b++) {
		HW_LOAD_BLOCK(blocks[b].tex, blocks[b].s, blocks[b].t);
		for (i = blocks[b].first; i >= 0; i = hw_copies[i].next) {
			struct hw_copy *c = &hw_copies[i];
			HW_RECT(c->x, c->y, c->w, c->h, c->s, c->t);
		}
	}
	hw_ncopies = 0;
	hw_ntexs = 0;
}

/* Copies w x h bytes (w even) from byte (sx, sy) of tex (an 8-bit image
 * read as 16-bit, sx even) to byte (bx, dy) of the buffer (bx even). */
static void hw_copy_pairs(surface_t *tex, int sx, int sy, int w, int h, int bx, int dy)
{
	int s = sx / 2, t = sy, w2 = w / 2, i;
	int bs = s & ~15, bt = t & ~31;
	if (s + w2 > bs + 16 || t + h > bt + 32 || bs + 16 > tex->width || bt + 32 > tex->height) {
		hw_copy_mode();
		HW_BLIT(tex, bx / 2, dy, s, t, w2, h);
		return;
	}
	for (i = 0; i < hw_ntexs; i++)
		if (hw_texs[i].buffer == tex->buffer && hw_texs[i].stride == tex->stride) break;
	if (i == hw_ntexs) {
		if (hw_ntexs == 8 || hw_ncopies == HW_MAX_COPIES) {
			hw_flush_copies();
			i = 0;
		}
		hw_texs[i] = *tex;
		hw_ntexs = i + 1;
	} else if (hw_ncopies == HW_MAX_COPIES) {
		hw_flush_copies();
		hw_texs[0] = *tex;
		hw_ntexs = 1;
		i = 0;
	}
	hw_copies[hw_ncopies].tex = &hw_texs[i];
	hw_copies[hw_ncopies].s = s;
	hw_copies[hw_ncopies].t = t;
	hw_copies[hw_ncopies].w = w2;
	hw_copies[hw_ncopies].h = h;
	hw_copies[hw_ncopies].x = bx / 2;
	hw_copies[hw_ncopies].y = dy;
	hw_ncopies++;
}

static void hw_cpu_blit(SDL_Surface *src, int sx, int sy, int w, int h, int dx, int dy)
{
	int r;
	hw_cpu_takes_over();
	for (r = 0; r < h; r++)
		memcpy((Uint8 *)screen->pixels + (dy + r) * 640 + dx, (Uint8 *)src->pixels + (sy + r) * src->pitch + sx, w);
}

void port_hw_blit(SDL_Surface *src, int sx, int sy, int w, int h, int dx, int dy)
{
	Uint8 *banded = NULL;
	int b0 = frame_shift + dx, b1 = b0 + w;   /* the bytes, in a row of the buffer */
	int a0 = (b0 + 1) & ~1, a1 = b1 & ~1;     /* the whole pairs among them */

	hw_record(src, sx, sy, w, h, dx, dy, 0);
#ifdef N64_CPU_DRAW
	if (cpu_map) {
		cpu_map_blit(src, sx, sy, w, h, dx, dy);
		return;
	}
#endif
	if (src->pitch > HW_BAND) banded = hw_banded(src);
	if (((b0 ^ sx) & 1) || (src->pitch > HW_BAND ? banded == NULL : (src->pitch & 7) != 0)) {
		hw_cpu_blit(src, sx, sy, w, h, dx, dy);   /* can't be paired up */
		return;
	}
	if (!hw_attached) hw_attach();
	if (b0 & 1)           /* the first column, alone in its pair */
		hw_column((Uint8 *)screen->pixels + dy * 640 + dx, (Uint8 *)src->pixels + sy * src->pitch + sx, src->pitch, h);
	if ((b1 & 1) && !((b0 & 1) && w == 1))   /* the last */
		hw_column((Uint8 *)screen->pixels + dy * 640 + dx + w - 1,
		          (Uint8 *)src->pixels + sy * src->pitch + sx + w - 1, src->pitch, h);
	if (a1 <= a0) return;
	sx += a0 - b0;
	w = a1 - a0;
	if (banded) {
		int bands = (src->w + HW_BAND - 1) / HW_BAND;
		surface_t tex = surface_make(banded, FMT_RGBA16, HW_BAND / 2, src->h * bands, HW_BAND);
		int bx = a0;
		while (w > 0) {
			int band = sx / HW_BAND, s0 = sx % HW_BAND;
			int n = HW_BAND - s0 < w ? HW_BAND - s0 : w;
			hw_copy_pairs(&tex, s0, band * src->h + sy, n, h, bx, dy);
			sx += n; bx += n; w -= n;
		}
	} else {
		surface_t tex;
		int r;
		/* The rows used, from the CPU's cache to memory, where the RDP reads. */
		for (r = 0; r < h; r++)
			data_cache_hit_writeback((Uint8 *)src->pixels + (sy + r) * src->pitch + sx, w);
		tex = surface_make(src->pixels, FMT_RGBA16, src->pitch / 2, src->h, src->pitch);
		hw_copy_pairs(&tex, sx, sy, w, h, a0, dy);
	}
}

static void hw_check(void)
{
	int i, y;
	long bad = 0;
	Uint8 *frame = screen->pixels;
	if (hw_shadow == NULL) hw_shadow = malloc(640 * 480);
	if (hw_shadow == NULL) return;
	for (i = 0; i < hw_nops; i++) {
		struct hw_op *o = &hw_ops[i];
		for (y = 0; y < o->h; y++) {
			Uint8 *d = hw_shadow + (o->dy + y) * 640 + o->dx;
			if (o->src == NULL) memset(d, o->color, o->w);
			else memcpy(d, (Uint8 *)o->src->pixels + (o->sy + y) * o->src->pitch + o->sx, o->w);
		}
	}
	for (i = 0; i < 640 * 480; i++) bad += hw_shadow[i] != frame[i];
	hw_frames++;
	if (bad) {
		if (hw_bad_frames < 3)
			for (i = 0; i < 640 * 480; i++)
				if (hw_shadow[i] != frame[i]) {
					fprintf(stderr, "map check: first difference at (%d,%d) (frame moved %d): RDP %d, CPU %d\n",
					        i % 640, i / 640, frame_shift, frame[i], hw_shadow[i]);
					break;
				}
		hw_bad_frames++;
		hw_bad_pixels += bad;
	}
}

void port_hw_end(void)
{
	if (!port_hw_active) return;
	port_hw_active = 0;
#ifdef N64_CPU_DRAW
	if (cpu_map) {
		cpu_map = 0;
		if (hw_verify) hw_check();
		return;
	}
#endif
	hw_finish();
	if (hw_verify) hw_check();
}

/* 'r 1' starts checking the RDP's map against the CPU's; 'r 0' stops and
 * reports. */
void n64_hw_verify(int on)
{
	if (!on && hw_verify)
		fprintf(stderr, "map check: %lu frames (%lu with the frame moved), %lu differed (%lu pixels); "
		        "%lu fills or blits done by the CPU\n",
		        hw_frames, hw_shifted_frames, hw_bad_frames, hw_bad_pixels, hw_cpu_ops);
	hw_verify = on;
	hw_frames = hw_bad_frames = hw_bad_pixels = hw_shifted_frames = hw_cpu_ops = 0;
	if (!on) { free(hw_shadow); hw_shadow = NULL; free(hw_ops); hw_ops = NULL; hw_ops_cap = 0; }
}
