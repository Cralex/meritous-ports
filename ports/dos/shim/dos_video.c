/*
 * dos_video.c - a VESA 640x480x256 screen for the DOS port of Meritous.
 *
 * All drawing happens in a system-memory surface (ports/common/shim/
 * surface.c); SDL_UpdateRect copies it to video memory through the linear
 * frame buffer (VBE 2.0) or, failing that, through the 64 KB bank window.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dpmi.h>
#include <go32.h>
#include <pc.h>
#include <sys/farptr.h>
#include <sys/movedata.h>
#include <time.h>

#include "SDL.h"
#include "port.h"
#include "dos.h"

#pragma pack(push, 1)
typedef struct {
	char     signature[4];
	uint16_t version;
	uint32_t oem_string;
	uint32_t capabilities;
	uint32_t mode_list;
	uint16_t total_memory;
	uint8_t  reserved[492];
} vbe_info_t;

typedef struct {
	uint16_t attributes;
	uint8_t  win_a_attributes, win_b_attributes;
	uint16_t win_granularity, win_size;
	uint16_t win_a_segment, win_b_segment;
	uint32_t win_func;
	uint16_t bytes_per_line;
	uint16_t x_res, y_res;
	uint8_t  x_char, y_char, planes, bpp, banks, memory_model, bank_size;
	uint8_t  image_pages, reserved0;
	uint8_t  red_mask, red_pos, green_mask, green_pos, blue_mask, blue_pos;
	uint8_t  rsvd_mask, rsvd_pos, direct_color_info;
	uint32_t phys_base;
	uint32_t offscreen_offset;
	uint16_t offscreen_size;
	uint8_t  reserved1[206];
} vbe_mode_info_t;
#pragma pack(pop)

#define MODE_ATTR_SUPPORTED 0x0001
#define MODE_ATTR_GRAPHICS  0x0010
#define MODE_ATTR_LFB       0x0080

static SDL_Surface *screen = NULL;
static int video_active = 0;

static int use_lfb = 0;
static int lfb_selector = -1;
static __dpmi_meminfo lfb_mapping;
static int lfb_mapped = 0;

static unsigned long bank_window;   /* linear address of window A */
static unsigned long bank_gran;     /* bank granularity in bytes */
static unsigned long bank_winsize;  /* window size in bytes */
static int current_bank = -1;

static int dst_pitch;

/* Double buffering: on VBE 2.0 cards with room for two pages, each frame is
 * copied to the hidden page, which the BIOS then shows from the next
 * vertical retrace (function 4F07h, BL=80h).  Otherwise the copy starts at
 * a retrace, ahead of the beam.  Either way the picture does not tear. */
static int num_pages = 1;
static int front_page = 0;          /* page on display */
static unsigned long page_bytes;
static unsigned long retrace_period = 0;  /* in uclock ticks; 0 = no pacing */
static uclock_t last_flip = 0;
static int dac_shift = 2;           /* 8-bit colour -> 6-bit DAC */
static SDL_Color hw_palette[256];   /* what the DAC currently shows */
unsigned long port_frames_shown = 0; /* screen updates, for the test hook */
unsigned long port_frame_hist[64];   /* intervals between updates, in ms */
static uclock_t last_present = 0;

static void record_present(void)
{
	uclock_t now = uclock();
	if (last_present) {
		unsigned long ms = (unsigned long)((now - last_present) * 1000 / UCLOCKS_PER_SEC);
		port_frame_hist[ms < 63 ? ms : 63]++;
	}
	last_present = now;
}

/* ------------------------------------------------------------------ */
/* VESA */

static int vbe_call(__dpmi_regs *r)
{
	__dpmi_int(0x10, r);
	return r->x.ax == 0x004F;
}

static int vbe_get_mode_info(int mode, vbe_mode_info_t *mi)
{
	__dpmi_regs r;
	memset(&r, 0, sizeof(r));
	r.x.ax = 0x4F01;
	r.x.cx = mode;
	r.x.es = __tb >> 4;
	r.x.di = __tb & 0x0F;
	if (!vbe_call(&r)) return 0;
	dosmemget(__tb, sizeof(*mi), mi);
	return 1;
}

static int mode_matches(const vbe_mode_info_t *mi, int w, int h)
{
	return (mi->attributes & (MODE_ATTR_SUPPORTED | MODE_ATTR_GRAPHICS))
	           == (MODE_ATTR_SUPPORTED | MODE_ATTR_GRAPHICS)
	    && mi->x_res == w && mi->y_res == h && mi->bpp == 8
	    && mi->memory_model == 4;   /* packed pixel */
}

static int find_mode(int w, int h, vbe_info_t *info, vbe_mode_info_t *mi)
{
	__dpmi_regs r;
	unsigned short modes[256];
	unsigned long addr;
	int n = 0, i;

	memset(info, 0, sizeof(*info));
	memcpy(info->signature, "VBE2", 4);
	dosmemput(info, sizeof(*info), __tb);
	memset(&r, 0, sizeof(r));
	r.x.ax = 0x4F00;
	r.x.es = __tb >> 4;
	r.x.di = __tb & 0x0F;
	if (!vbe_call(&r)) return -1;
	dosmemget(__tb, sizeof(*info), info);
	if (memcmp(info->signature, "VESA", 4) != 0) return -1;

	/* Copy the mode list first: it may live inside the transfer buffer,
	 * which the mode info calls below overwrite. */
	addr = ((info->mode_list >> 16) << 4) + (info->mode_list & 0xFFFF);
	while (n < 255) {
		unsigned short m = _farpeekw(_dos_ds, addr + n * 2);
		if (m == 0xFFFF) break;
		modes[n++] = m;
	}
	for (i = 0; i < n; i++) {
		if (vbe_get_mode_info(modes[i], mi) && mode_matches(mi, w, h))
			return modes[i];
	}
	/* Some BIOSes leave standard modes out of the list. */
	if (vbe_get_mode_info(0x101, mi) && mode_matches(mi, w, h))
		return 0x101;
	return -1;
}

static int map_lfb(const vbe_mode_info_t *mi, int h)
{
	unsigned long size = ((unsigned long)mi->bytes_per_line * h + 0xFFF) & ~0xFFFUL;

	lfb_mapping.address = mi->phys_base;
	lfb_mapping.size = size;
	if (__dpmi_physical_address_mapping(&lfb_mapping) != 0) return 0;
	lfb_mapped = 1;

	lfb_selector = __dpmi_allocate_ldt_descriptors(1);
	if (lfb_selector < 0) return 0;
	if (__dpmi_set_segment_base_address(lfb_selector, lfb_mapping.address) != 0) return 0;
	if (__dpmi_set_segment_limit(lfb_selector, size - 1) != 0) return 0;
	return 1;
}

static void unmap_lfb(void)
{
	if (lfb_selector >= 0) {
		__dpmi_free_ldt_descriptor(lfb_selector);
		lfb_selector = -1;
	}
	if (lfb_mapped) {
		__dpmi_free_physical_address_mapping(&lfb_mapping);
		lfb_mapped = 0;
	}
}

static int set_vbe_mode(int mode)
{
	__dpmi_regs r;
	memset(&r, 0, sizeof(r));
	r.x.ax = 0x4F02;
	r.x.bx = mode;
	return vbe_call(&r);
}

static void try_8bit_dac(const vbe_info_t *info)
{
	__dpmi_regs r;
	if (!(info->capabilities & 1)) return;
	memset(&r, 0, sizeof(r));
	r.x.ax = 0x4F08;
	r.x.bx = 0x0800;   /* BL=0 set, BH=8 bits */
	if (vbe_call(&r) && r.h.bh == 8) dac_shift = 0;
}

static void wait_retrace(void)
{
	while (inportb(0x3DA) & 0x08) ;     /* let a retrace in progress finish */
	while (!(inportb(0x3DA) & 0x08)) ;  /* wait for the next one to start */
}

/* Shows the given page from the next vertical retrace (VBE 2.0). */
static int set_display_page(int page)
{
	__dpmi_regs r;
	memset(&r, 0, sizeof(r));
	r.x.ax = 0x4F07;
	r.x.bx = 0x0080;
	r.x.cx = 0;
	r.x.dx = (int)(page_bytes / dst_pitch) * page;
	return vbe_call(&r);
}

static double measure_refresh(int frames)
{
	uclock_t t0;
	int i;
	wait_retrace();
	t0 = uclock();
	for (i = 0; i < frames; i++) wait_retrace();
	return (double)frames * UCLOCKS_PER_SEC / (uclock() - t0);
}

static int running_in_dosbox(void)
{
	static char bios[0x10000];
	int i;
	dosmemget(0xF0000, sizeof(bios), bios);
	for (i = 0; i + 6 <= (int)sizeof(bios); i++) {
		if (memcmp(bios + i, "DOSBox", 6) == 0) return 1;
	}
	return 0;
}

static unsigned char read_sr(int i) { outportb(0x3C4, i); return inportb(0x3C5); }
static void write_sr(int i, int v) { outportb(0x3C4, i); outportb(0x3C5, v); }

static void s3_load_dclk(int sr12, int sr13)
{
	unsigned char sr15 = read_sr(0x15);
	write_sr(0x12, sr12);
	write_sr(0x13, sr13);
	write_sr(0x15, sr15 | 0x22);   /* load the new DCLK values */
	write_sr(0x15, sr15);
}

/* The game runs at 30 frames per second.  DOSBox shows its S3 640x480
 * modes at 70 Hz, where 30 fps cannot be paced evenly: frames alternate
 * between two and three refreshes, which makes scrolling stutter.  The
 * CRTC timing is the standard 640x480 one (800x525), so setting the S3
 * dot clock PLL to 25.2 MHz turns it into 60 Hz, where every frame lasts
 * exactly two refreshes.  This is only done in DOSBox, and undone if the
 * refresh does not come out near 60 Hz: on real hardware the clock setup
 * is chip-specific, and VESA BIOSes normally use 60 Hz for 640x480 anyway. */
static void use_60hz_in_dosbox(void)
{
	unsigned char sr8, sr12, sr13;
	double hz;

	if (!running_in_dosbox()) return;
	measure_refresh(2);
	if (measure_refresh(10) < 65.0) return;

	sr8 = read_sr(0x08);
	write_sr(0x08, 0x06);                       /* unlock S3 extensions */
	sr12 = read_sr(0x12);
	sr13 = read_sr(0x13);
	s3_load_dclk(19 | (1 << 5), 72);            /* 14.318 MHz * 74 / (21 * 2) = 25.2 MHz */
	measure_refresh(2);
	hz = measure_refresh(10);
	if (hz < 55.0 || hz > 65.0) s3_load_dclk(sr12, sr13);
	write_sr(0x08, sr8);
}

SDL_Surface *SDL_SetVideoMode(int width, int height, int bpp, Uint32 flags)
{
	vbe_info_t info;
	vbe_mode_info_t mi;
	int mode;

	(void)flags;
	if (video_active) return screen;

	if (bpp != 8) {
		fprintf(stderr, "Only 8-bit video modes are supported.\n");
		return NULL;
	}

	mode = find_mode(width, height, &info, &mi);
	if (mode < 0) {
		fprintf(stderr,
		        "Meritous needs a VESA %dx%d 256-colour video mode, and this\n"
		        "video card or BIOS does not offer one.  On real hardware, try a\n"
		        "VESA driver such as UniVBE.\n", width, height);
		exit(1);
	}

	num_pages = mi.image_pages >= 1 ? 2 : 1;
	use_lfb = 0;
	if ((mi.attributes & MODE_ATTR_LFB) && info.version >= 0x0200 && mi.phys_base) {
		if (map_lfb(&mi, height * num_pages) && set_vbe_mode(mode | 0x4000))
			use_lfb = 1;
		else
			unmap_lfb();
	}
	if (!use_lfb) {
		if (!set_vbe_mode(mode)) {
			fprintf(stderr, "Could not switch to VESA mode 0x%X.\n", mode);
			exit(1);
		}
		bank_window = (unsigned long)mi.win_a_segment << 4;
		bank_gran = (unsigned long)mi.win_granularity * 1024;
		bank_winsize = (unsigned long)mi.win_size * 1024;
		if (bank_gran == 0) bank_gran = 65536;
		if (bank_winsize == 0) bank_winsize = 65536;
		if (bank_window == 0) bank_window = 0xA0000;
		current_bank = -1;
	}
	dst_pitch = mi.bytes_per_line;
	page_bytes = (unsigned long)dst_pitch * height;
	video_active = 1;
	try_8bit_dac(&info);

	if (width == 640 && height == 480) use_60hz_in_dosbox();

	front_page = 0;
	if (info.version < 0x0200 || (num_pages == 2 && !set_display_page(0))) num_pages = 1;

	/* Pace flips by the display when two refreshes last a little longer than
	 * the game's 33 ms frame (about 55-61 Hz): each flip then waits for the
	 * second retrace after the previous one, so every frame is shown for
	 * exactly two refreshes.  The game's own 33 ms timer then never has to
	 * wait, so it cannot drift against the display.  Otherwise (for example
	 * at 70 Hz) frames are shown as soon as they are ready. */
	if (num_pages == 2) {
		double hz;
		measure_refresh(2);
		hz = measure_refresh(20);
		if (hz > 55.0 && hz < 61.0) retrace_period = (unsigned long)(UCLOCKS_PER_SEC / hz);
	}

	screen = port_create_surface(width, height);
	if (screen == NULL) exit(1);
	port_screen = screen;

	dos_sys_start();
	return screen;
}

static void set_bank(int bank)
{
	__dpmi_regs r;
	if (bank == current_bank) return;
	memset(&r, 0, sizeof(r));
	r.x.ax = 0x4F05;
	r.x.bx = 0;
	r.x.dx = bank;
	__dpmi_int(0x10, &r);
	current_bank = bank;
}

static void copy_banked(const Uint8 *src, unsigned long off, unsigned long n)
{
	while (n > 0) {
		unsigned long bank = off / bank_gran;
		unsigned long within = off % bank_gran;
		unsigned long chunk = bank_winsize - within;
		if (chunk > n) chunk = n;
		set_bank(bank);
		dosmemput(src, chunk, bank_window + within);
		src += chunk;
		off += chunk;
		n -= chunk;
	}
}

void SDL_UpdateRect(SDL_Surface *s, Sint32 x, Sint32 y, Uint32 w, Uint32 h)
{
	int row, page;
	unsigned long base;
	(void)x; (void)y; (void)w; (void)h;

	if (s != screen || !video_active) return;

	if (num_pages == 2) {
		page = front_page ^ 1;
	} else {
		page = 0;
		wait_retrace();
	}
	base = page * page_bytes;

	if (use_lfb) {
		if (dst_pitch == screen->pitch) {
			movedata(_my_ds(), (unsigned)screen->pixels, lfb_selector, base,
			         screen->pitch * screen->h);
		} else {
			for (row = 0; row < screen->h; row++) {
				movedata(_my_ds(), (unsigned)screen->pixels + row * screen->pitch,
				         lfb_selector, base + row * dst_pitch, screen->w);
			}
		}
	} else if (dst_pitch == screen->pitch) {
		copy_banked(screen->pixels, base, (unsigned long)screen->pitch * screen->h);
	} else {
		for (row = 0; row < screen->h; row++) {
			copy_banked((const Uint8 *)screen->pixels + row * screen->pitch,
			            base + (unsigned long)row * dst_pitch, screen->w);
		}
	}

	if (num_pages == 2) {
		if (retrace_period) {
			/* At least 1.5 refreshes since the last flip, so the BIOS flips
			 * on the second retrace after it, not the first. */
			uclock_t earliest = last_flip + retrace_period * 3 / 2;
			while (uclock() < earliest) port_audio_pump();
		}
		if (set_display_page(page)) {
			last_flip = uclock();
			front_page = page;
		} else {
			num_pages = 1;          /* flipping failed: copy to page 0 from now on */
			set_display_page(0);
			front_page = 0;
		}
	}
	record_present();
	port_frames_shown++;
	port_audio_pump();
}

int SDL_SetPalette(SDL_Surface *s, int flags, SDL_Color *colors, int first, int n)
{
	int i;

	if (s == NULL || colors == NULL) return 0;
	if (first < 0 || first + n > 256) return 0;

	if ((flags & SDL_LOGPAL) || s != screen) {
		memcpy(s->format->palette->colors + first, colors, n * sizeof(SDL_Color));
	}
	if ((flags & SDL_PHYSPAL) && s == screen) {
		memcpy(hw_palette + first, colors, n * sizeof(SDL_Color));
	}
	if ((flags & SDL_PHYSPAL) && s == screen && video_active) {
		outportb(0x3C8, first);
		for (i = 0; i < n; i++) {
			outportb(0x3C9, colors[i].r >> dac_shift);
			outportb(0x3C9, colors[i].g >> dac_shift);
			outportb(0x3C9, colors[i].b >> dac_shift);
		}
	}
	return 1;
}

/* Test aid: read the page on display back and count bytes that differ from
 * the last frame copied there.  Returns -1 when video is not active. */
long port_video_verify(void)
{
	static Uint8 row[2048];
	long diff = 0;
	int y, x;

	if (!video_active || screen == NULL) return -1;
	for (y = 0; y < screen->h; y++) {
		unsigned long off = front_page * page_bytes + (unsigned long)y * dst_pitch;
		const Uint8 *src = (const Uint8 *)screen->pixels + y * screen->pitch;
		if (use_lfb) {
			movedata(lfb_selector, off, _my_ds(), (unsigned)row, screen->w);
		} else {
			unsigned long done = 0;
			while (done < (unsigned long)screen->w) {
				unsigned long o = off + done;
				unsigned long within = o % bank_gran;
				unsigned long chunk = bank_winsize - within;
				if (chunk > screen->w - done) chunk = screen->w - done;
				set_bank(o / bank_gran);
				dosmemget(bank_window + within, chunk, row + done);
				done += chunk;
			}
		}
		for (x = 0; x < screen->w; x++) diff += row[x] != src[x];
	}
	return diff;
}

/* Test aid: how frames reach the screen. */
const char *port_video_info(void)
{
	static char buf[120];
	sprintf(buf, "%s, %s, %s", use_lfb ? "LFB" : "banked", retrace_period ? "paced by retrace" : "timer paced",
	        num_pages == 2 ? "page flip in retrace" : "copy after retrace wait");
	return buf;
}

void dos_video_shutdown(void)
{
	__dpmi_regs r;
	if (!video_active) return;
	video_active = 0;
	memset(&r, 0, sizeof(r));
	r.x.ax = 0x0003;   /* 80x25 text mode */
	__dpmi_int(0x10, &r);
	unmap_lfb();
}

int port_save_displayed(const char *file)
{
	if (screen == NULL) return -1;
	return port_save_bmp(screen, hw_palette, file);
}
