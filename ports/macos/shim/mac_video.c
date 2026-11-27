/*
 * mac_video.c - the screen for the classic Mac OS port of Meritous.
 *
 * The game draws 640x480 frames in 256 colours and changes the palette
 * often.  The main screen is switched to 256 colours when it can be, the
 * menu bar is hidden behind a window that covers the whole screen, and each
 * frame is copied straight into screen memory, centred, with the game's
 * palette loaded into the display's colour table (SetEntries).  On a screen
 * that stays at thousands or millions of colours, frames are converted
 * through a lookup table instead.  The original depth and colours come back
 * when the game quits.
 *
 * Each frame is copied just after the display's vertical blank, counted by
 * a VBL task on the screen's slot, so that the picture doesn't tear.  If the
 * display driver never signals a vertical blank, frames are copied at once.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <Quickdraw.h>
#include <Windows.h>
#include <Menus.h>
#include <Devices.h>

#include "SDL.h"
#include "port.h"
#include "mac.h"

static SDL_Surface *screen = NULL;
static int video_active = 0;

static GDHandle device;
static int old_depth = 0;          /* depth to restore, or 0 if unchanged */
static WindowPtr cover = NULL;     /* hides the desktop and menu bar */
static RgnHandle menubar_rgn = NULL;
static short old_menubar_height = -1;

static unsigned char *fb;          /* screen memory */
static long fb_pitch;
static int fb_depth;               /* 8, 16 or 32 bits per pixel */
static int fb_w, fb_h;
static int off_x, off_y;           /* where the 640x480 picture starts */

static SDL_Color hw_palette[256];  /* what the display currently shows */
static unsigned short lut16[256];
static unsigned long lut32[256];

/* Vertical blank sync. */
#define uppVBLProcInfo 0x00009802   /* register-based: the task in A0 */
#define VBL_TIMEOUT_MS 25           /* longer than one refresh at 50 Hz */
static VBLTask vbl_task;
static UniversalProcPtr vbl_upp = NULL;
static short vbl_slot = -1;         /* the slot the task is installed on */
static volatile unsigned long vbl_count = 0;
static int vbl_misses = 0;          /* waits that timed out in a row */
static int vbl_reported = 0;

static void vbl_proc(VBLTaskPtr t)
{
	vbl_count++;
	t->vblCount = 1;                /* run again at the next vertical blank */
}

/* The slot comes from the display driver's device control entry: dCtlSlot,
 * the byte at offset 40 of an AuxDCE (not declared by Retro68's headers). */
static void vbl_start(void)
{
	DCtlHandle dce = GetDCtlEntry((**device).gdRefNum);
	short slot;
	if (dce == NULL || *dce == NULL) return;
	slot = ((unsigned char *)*dce)[40];
	vbl_upp = NewRoutineDescriptor((ProcPtr)vbl_proc, uppVBLProcInfo, GetCurrentArchitecture());
	memset(&vbl_task, 0, sizeof(vbl_task));
	vbl_task.qType = 1;             /* vType */
	vbl_task.vblAddr = (ProcPtr)vbl_upp;
	vbl_task.vblCount = 1;
	if (SlotVInstall(&vbl_task, slot) == noErr) vbl_slot = slot;
	else fprintf(stderr, "screen: no VBL task on slot %d; frames are not synced\n", slot);
}

static void vbl_stop(void)
{
	if (vbl_slot >= 0) SlotVRemove(&vbl_task, vbl_slot);
	vbl_slot = -1;
}

/* Waits for the start of the next vertical blank.  Gives up on sync if the
 * task stops running (or never does). */
static void vbl_wait(void)
{
	unsigned long c = vbl_count;
	Uint32 start;
	if (vbl_slot < 0 || vbl_misses >= 8) return;
	start = SDL_GetTicks();
	while (vbl_count == c) {
		if (SDL_GetTicks() - start > VBL_TIMEOUT_MS) {
			if (++vbl_misses == 8)
				fprintf(stderr, "screen: no vertical blank signal (%lu seen); frames are not synced\n",
				        vbl_count);
			return;
		}
	}
	vbl_misses = 0;
	if (!vbl_reported && port_frames_shown == 60) {
		vbl_reported = 1;
		fprintf(stderr, "screen: synced to the vertical blank (%lu so far)\n", vbl_count);
	}
}

unsigned long port_frames_shown = 0;
unsigned long port_frame_hist[64];
static Uint32 last_present = 0;

static void record_present(void)
{
	Uint32 now = SDL_GetTicks();
	if (last_present) {
		Uint32 ms = now - last_present;
		port_frame_hist[ms < 63 ? ms : 63]++;
	}
	last_present = now;
}

static void read_device(void)
{
	PixMapHandle pm = (**device).gdPMap;
	Rect r = (**device).gdRect;
	fb = (unsigned char *)GetPixBaseAddr(pm);
	fb_pitch = (**pm).rowBytes & 0x3FFF;
	fb_depth = (**pm).pixelSize;
	fb_w = r.right - r.left;
	fb_h = r.bottom - r.top;
}

/* The menu bar is hidden by setting its height to 0 and adding its area to
 * the desktop region, so that a window can cover it. */
static void hide_menu_bar(void)
{
	Rect r = (**device).gdRect;
	old_menubar_height = LMGetMBarHeight();
	menubar_rgn = NewRgn();
	SetRectRgn(menubar_rgn, r.left, r.top, r.right, r.top + old_menubar_height);
	UnionRgn(GetGrayRgn(), menubar_rgn, GetGrayRgn());
	LMSetMBarHeight(0);
}

static void show_menu_bar(void)
{
	if (old_menubar_height < 0) return;
	DiffRgn(GetGrayRgn(), menubar_rgn, GetGrayRgn());
	DisposeRgn(menubar_rgn);
	LMSetMBarHeight(old_menubar_height);
	old_menubar_height = -1;
	DrawMenuBar();
}

static void clear_screen(void)
{
	int y;
	for (y = 0; y < fb_h; y++) memset(fb + y * fb_pitch, 0, (size_t)fb_w * fb_depth / 8);
}

SDL_Surface *SDL_SetVideoMode(int width, int height, int bpp, Uint32 flags)
{
	Rect r;
	int depth;

	(void)flags;
	if (video_active) return screen;
	mac_sys_start();
	if (bpp != 8) {
		fprintf(stderr, "Only 8-bit video modes are supported.\n");
		return NULL;
	}

	device = GetMainDevice();
	depth = (**(**device).gdPMap).pixelSize;
	if (depth != 8 && HasDepth(device, 8, 0, 0) && SetDepth(device, 8, 0, 0) == noErr)
		old_depth = depth;
	read_device();
	if (fb_w < width || fb_h < height || (fb_depth != 8 && fb_depth != 16 && fb_depth != 32)) {
		fprintf(stderr, "Meritous needs a %dx%d screen in 256 colours, thousands or millions; this one is %dx%d at %d bits.\n",
		        width, height, fb_w, fb_h, fb_depth);
		if (old_depth) SetDepth(device, old_depth, 0, 0);
		exit(1);
	}
	off_x = (fb_w - width) / 2;
	off_y = (fb_h - height) / 2;

	hide_menu_bar();
	r = (**device).gdRect;
	cover = NewCWindow(NULL, &r, "\p", true, plainDBox, (WindowPtr)-1, false, 0);
	if (cover != NULL) SetPort(cover);
	HideCursor();
	clear_screen();
	vbl_start();

	screen = port_create_surface(width, height);
	if (screen == NULL) exit(1);
	port_screen = screen;
	video_active = 1;
	fprintf(stderr, "screen: %dx%d at %d bits%s; the game is drawn at %d,%d\n",
	        fb_w, fb_h, fb_depth, old_depth ? " (switched)" : "", off_x, off_y);
	return screen;
}

void SDL_UpdateRect(SDL_Surface *s, Sint32 x, Sint32 y, Uint32 w, Uint32 h)
{
	int row, i;
	(void)x; (void)y; (void)w; (void)h;

	if (s != screen || !video_active) return;
	port_audio_pump();      /* fill the sound queue first: no pumps mid-copy */
	vbl_wait();
	for (row = 0; row < screen->h; row++) {
		const Uint8 *src = (const Uint8 *)screen->pixels + row * screen->pitch;
		unsigned char *dst = fb + (long)(off_y + row) * fb_pitch;
		if (fb_depth == 8) {
			memcpy(dst + off_x, src, screen->w);
		} else if (fb_depth == 16) {
			unsigned short *d = (unsigned short *)dst + off_x;
			for (i = 0; i < screen->w; i++) d[i] = lut16[src[i]];
		} else {
			unsigned long *d = (unsigned long *)dst + off_x;
			for (i = 0; i < screen->w; i++) d[i] = lut32[src[i]];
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
	if (first < 0 || n <= 0 || first + n > 256) return 0;

	if ((flags & SDL_LOGPAL) || s != screen)
		memcpy(s->format->palette->colors + first, colors, n * sizeof(SDL_Color));
	if (!(flags & SDL_PHYSPAL) || s != screen) return 1;

	memcpy(hw_palette + first, colors, n * sizeof(SDL_Color));
	for (i = first; i < first + n; i++) {
		const SDL_Color *c = &hw_palette[i];
		lut16[i] = (unsigned short)(((c->r >> 3) << 10) | ((c->g >> 3) << 5) | (c->b >> 3));
		lut32[i] = ((unsigned long)c->r << 16) | ((unsigned long)c->g << 8) | c->b;
	}
	if (video_active && fb_depth == 8) {
		ColorSpec spec[256];
		for (i = 0; i < n; i++) {
			spec[i].value = first + i;
			spec[i].rgb.red = colors[i].r * 257;
			spec[i].rgb.green = colors[i].g * 257;
			spec[i].rgb.blue = colors[i].b * 257;
		}
		SetGDevice(device);
		SetEntries(first, n - 1, spec);
	}
	/* At 16 or 32 bits the new colours appear with the next frame; the
	 * game always draws one after changing the palette. */
	return 1;
}

/* Test aid: the picture on screen against the last frame. */
long port_video_verify(void)
{
	long diff = 0;
	int row, i;

	if (!video_active) return -1;
	for (row = 0; row < screen->h; row++) {
		const Uint8 *src = (const Uint8 *)screen->pixels + row * screen->pitch;
		const unsigned char *dst = fb + (long)(off_y + row) * fb_pitch;
		for (i = 0; i < screen->w; i++) {
			if (fb_depth == 8) diff += dst[off_x + i] != src[i];
			else if (fb_depth == 16) diff += ((const unsigned short *)dst)[off_x + i] != lut16[src[i]];
			else diff += (((const unsigned long *)dst)[off_x + i] & 0xFFFFFF) != lut32[src[i]];
		}
	}
	return diff;
}

const char *port_video_info(void)
{
	static char buf[80];
	sprintf(buf, "%dx%d at %d bits, %s", fb_w, fb_h, fb_depth,
	        fb_depth == 8 ? "palette in the display's colour table" : "converted through a lookup table");
	return buf;
}

int port_save_displayed(const char *file)
{
	if (screen == NULL) return -1;
	return port_save_bmp(screen, hw_palette, file);
}

void mac_video_shutdown(void)
{
	if (!video_active) return;
	video_active = 0;
	vbl_stop();
	clear_screen();
	if (cover != NULL) DisposeWindow(cover);
	cover = NULL;
	if (old_depth) SetDepth(device, old_depth, 0, 0);
	else RestoreDeviceClut(device);
	show_menu_bar();
	ShowCursor();
}
