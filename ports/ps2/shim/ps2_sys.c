/*
 * ps2_sys.c - PS2 system layer for Meritous: start-up, the game's data,
 * files and saves, timing, controller input and test hooks.
 *
 * The game's main() is compiled as meritous_main() and called from main()
 * once the I/O processor's drivers are running.  The build gives the main
 * thread a 4 MB stack (_stack_size in Makefile.ps2), as when the game kept
 * a 1.2 MB array there (now on the heap).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <malloc.h>
#include <unistd.h>
#include <sys/stat.h>

#include <kernel.h>
#include <sifrpc.h>
#include <iopcontrol.h>
#include <sbv_patches.h>
#include <sio.h>
#include <timer.h>
#include <libpad.h>
#include <libmc.h>
#include <ps2_fileXio_driver.h>
#include <ps2_memcard_driver.h>
#include <ps2_joystick_driver.h>
#include <zlib.h>

#include "SDL.h"
#include "SDL_mixer.h"
#include "port.h"
#include "ps2.h"
#include "keynames.h"
#include "stb_image.h"

#define SCRIPT   "TEST.TXT"
#define SAVE_DIR "mc0:/MERITOUS"

int meritous_main(int argc, char **argv);

int ps2_test_mode = 0;

/* ------------------------------------------------------------------ */
/* The game's data, linked in by Makefile.ps2 (data_pak.S includes the
 * archive written by ports/gamecube/mkpak.py; its numbers are big-endian). */

extern const unsigned char data_pak[];

static unsigned int be32(const unsigned char *p)
{
	return (unsigned int)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static const void *data_find(const char *path, size_t *size)
{
	unsigned int n, i;
	const unsigned char *e;

	if (memcmp(data_pak, "MPAK", 4) != 0) return NULL;
	while (path[0] == '.' && path[1] == '/') path += 2;
	n = be32(data_pak + 4);
	for (i = 0, e = data_pak + 8; i < n; i++, e += 72) {
		if (strcmp((const char *)e, path) == 0) {
			if (size) *size = be32(e + 68);
			return data_pak + be32(e + 64);
		}
	}
	return NULL;
}

/* ------------------------------------------------------------------ */
/* Files: the data from the program, anything else (the saved game) from
 * the game's folder on the memory card in slot 1. */

/* Game functions used for messages */
void DrawRect(int x, int y, int w, int h, unsigned char c);
void draw_text(int x, int y, char *str, Uint8 tcol);
void VideoUpdate(void);

static void show_notice(const char *line1, const char *line2)
{
	DrawRect(140, 210, 360, 60, 80);
	DrawRect(142, 212, 356, 56, 20);
	draw_text(320 - (int)strlen(line1) * 4, 224, (char *)line1, 255);
	draw_text(320 - (int)strlen(line2) * 4, 244, (char *)line2, 200);
	VideoUpdate();
	SDL_Delay(3000);
}

static int have_card = 0;

enum { CARD_NONE, CARD_UNFORMATTED, CARD_OK };

/* The memory card in slot 1.  The first query after a card goes in
 * reports the change, so ask twice; *swapped (if not NULL) says whether it
 * did. */
static int card_status(int *swapped)
{
	static int mc_ready = 0;
	int type = 0, free_space = 0, format = 0, result = -1, i;
	if (swapped) *swapped = 0;
	if (!mc_ready) {
		if (mcInit(MC_TYPE_XMC) < 0) return CARD_NONE;
		mc_ready = 1;
	}
	for (i = 0; i < 2; i++) {
		mcGetInfo(0, 0, &type, &free_space, &format);
		mcSync(0, NULL, &result);
		/* -1 or -2: a different card (formatted or not) since the last query */
		if (i == 0 && swapped && (result == -1 || result == -2)) *swapped = 1;
	}
	if (result < -1 || type != MC_TYPE_PS2) return CARD_NONE;
	return format ? CARD_OK : CARD_UNFORMATTED;
}

/* Checks the card and makes the save folder; 1 if saving can work. */
static int card_ready(int quiet)
{
	int status = card_status(NULL);
	have_card = 0;
	if (status == CARD_OK) {
		/* stat() reports a folder that isn't there on a memory card, so
		 * make it every time; it fails harmlessly if it exists. */
		mkdir(SAVE_DIR, 0777);
		have_card = 1;
		return 1;
	}
	if (!quiet) fprintf(stderr, "memory card in slot 1: status %d\n", status);
	if (!quiet && status == CARD_NONE)
		show_notice("No memory card in slot 1:", "the game was not saved.");
	else if (!quiet)
		show_notice("Unformatted card: the game was not saved.", "Format it in the browser and save again.");
	return 0;
}

/* For the title screen: whether slot 1 holds a formatted card, and
 * whether the card has changed.  A card put in after start-up gets the
 * save folder here, so Continue can find a save on it. */
const char *port_save_warning(int *changed)
{
	static int last = -1;
	int swapped, status = card_status(&swapped);
	*changed = swapped || (last >= 0 && status != last);
	last = status;
	if (status == CARD_OK && (!have_card || *changed)) {
		mkdir(SAVE_DIR, 0777);
		have_card = 1;
	} else if (status != CARD_OK) {
		have_card = 0;
	}
	switch (status) {
	case CARD_OK:          return NULL;
	case CARD_UNFORMATTED: return "Card in slot 1 isn't formatted: no saving.";
	default:               return "No memory card in slot 1: no saving.";
	}
}

static int is_data(const char *path)
{
	while (path[0] == '.' && path[1] == '/') path += 2;
	return strncmp(path, "dat/", 4) == 0 || strcmp(path, SCRIPT) == 0;
}

static int save_path(const char *path, char *buf, size_t size)
{
	if (!have_card) return 0;
	while (path[0] == '.' && path[1] == '/') path += 2;
	snprintf(buf, size, "%s/%s", SAVE_DIR, path);
	return 1;
}

FILE *ps2_fopen(const char *path, const char *mode)
{
	char buf[300];
	if (is_data(path)) {
		size_t size;
		const void *data = data_find(path, &size);
		if (data == NULL || strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+')) {
			errno = data == NULL ? ENOENT : EROFS;
			return NULL;
		}
		return fmemopen((void *)data, size, "rb");
	}
	if (!save_path(path, buf, sizeof(buf))) {
		errno = ENOENT;
		return NULL;
	}
	return fopen(buf, mode);
}

/* fileXio can't rename files on a memory card (rename() fails), so ask
 * the card's own driver.  Paths are "mc0:/<folder>/<name>". */
static int card_rename(const char *from, const char *to)
{
	const char *base = strrchr(to, '/');
	int result = -1;
	if (strncmp(from, "mc0:", 4) != 0 || base == NULL) return -1;
	mcRename(0, 0, from + 4, base + 1);
	mcSync(0, NULL, &result);
	return result < 0 ? -1 : 0;
}

/* ------------------------------------------------------------------ */
/* The save folder's entry in the PS2's browser: icon.sys (the title,
 * background and lighting) and a 3D icon, here a flat card showing the
 * game's icon.  Without them the browser lists the folder as corrupted
 * data.  The icon format: header, vertices, animation, a 128x128 texture
 * (as read by mymcplus, whose renderer follows the BIOS's: Y and Z are
 * negated, and the camera looks at (0, 2.5, 0) from 5 units away). */

#define ICON_FILE "meritous.ico"
#define ICON_TEX  128

static u8 *put16(u8 *p, int v) { p[0] = v; p[1] = v >> 8; return p + 2; }
static u8 *put32(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; return p + 4; }
static u8 *putf(u8 *p, float f) { u32 v; memcpy(&v, &f, 4); return put32(p, v); }

/* The icon file, malloc'd; its size in *size. */
static u8 *make_icon(size_t *size)
{
	/* The card's corners (stored coordinates, 4096 = 1): 3.4 units square,
	 * centred on the camera's target, its top edge at the texture's top. */
	static const int cx[4] = { -1, 1, 1, -1 }, cy[4] = { -1, -1, 1, 1 };   /* TL TR BR BL */
	static const int front[6] = { 0, 1, 2, 0, 2, 3 }, back[6] = { 0, 2, 1, 0, 3, 2 };
	const int half = 4096 * 17 / 10, mid = -4096 * 5 / 2;
	size_t png_size = 0, mask_size = 0;
	const u8 *png = data_find("dat/i/icon.png", &png_size);
	const u8 *mask = data_find("dat/d/iconmask.dat", &mask_size);
	int w = 0, h = 0, comp, i, x, y;
	u8 *rgb, *buf, *p;

	*size = 20 + 12 * 24 + 20 + 16 + 8 + ICON_TEX * ICON_TEX * 2;
	buf = calloc(1, *size);
	if (buf == NULL) return NULL;
	p = put32(buf, 0x010000);                 /* file id */
	p = put32(p, 1);                          /* animation shapes */
	p = put32(p, 0x07);                       /* an uncompressed texture */
	p = putf(p, 1.0f);
	p = put32(p, 12);                         /* vertices: two triangles a side */
	for (i = 0; i < 12; i++) {
		int c = i < 6 ? front[i] : back[i - 6];
		p = put16(p, cx[c] * half);
		p = put16(p, mid + cy[c] * half);
		p = put16(p, 0);
		p = put16(p, 0);
		p = put16(p, 0);                      /* normal: towards the camera, or away */
		p = put16(p, 0);
		p = put16(p, i < 6 ? -4096 : 4096);
		p = put16(p, 0);
		p = put16(p, cx[c] > 0 ? 4096 : 0);   /* texture coordinates */
		p = put16(p, cy[c] > 0 ? 4096 : 0);
		*p++ = 255; *p++ = 255; *p++ = 255; *p++ = 255;   /* vertex colour */
	}
	p = put32(p, 1);                          /* animation: one frame of one shape */
	p = put32(p, 1);
	p = putf(p, 1.0f);
	p = put32(p, 0);
	p = put32(p, 1);
	p = put32(p, 0);                          /* the frame: shape 0 */
	p = put32(p, 2);                          /* one key (the count is one more) */
	p = put32(p, 0);
	p = put32(p, 0);
	p = putf(p, 0.0f);                        /* the key: time 0, full weight */
	p = putf(p, 1.0f);

	/* The texture: dat/i/icon.png (32x32) four times over, black where
	 * its mask (dat/d/iconmask.dat) leaves it out.  Pixels are 15-bit,
	 * red in the low bits. */
	rgb = png ? stbi_load_from_memory(png, (int)png_size, &w, &h, &comp, 3) : NULL;
	if (rgb != NULL && w == 32 && h == 32) {
		for (y = 0; y < ICON_TEX; y++)
			for (x = 0; x < ICON_TEX; x++) {
				int sx = x / 4, sy = y / 4;
				const u8 *c = rgb + (sy * 32 + sx) * 3;
				int shown = mask == NULL || mask_size < 128 || (mask[sy * 4 + sx / 8] >> (7 - sx % 8)) & 1;
				put16(p + (y * ICON_TEX + x) * 2,
				      shown ? (c[2] >> 3) << 10 | (c[1] >> 3) << 5 | c[0] >> 3 : 0);
			}
	}
	free(rgb);
	return buf;
}

static int write_file(const char *path, const void *data, size_t size)
{
	FILE *f = fopen(path, "wb");
	int ok;
	if (f == NULL) return 0;
	ok = fwrite(data, 1, size, f) == size;
	if (fclose(f) != 0) ok = 0;
	return ok;
}

/* Converts ASCII letters, digits and spaces to Shift-JIS (full width),
 * as the browser shows the title; returns the bytes written. */
static int to_sjis(u8 *out, const char *s)
{
	int n = 0;
	for (; *s; s++) {
		int c = (unsigned char)*s, code = 0x8140;            /* space */
		if (c >= 'A' && c <= 'Z') code = 0x8260 + c - 'A';
		else if (c >= 'a' && c <= 'z') code = 0x8281 + c - 'a';
		else if (c >= '0' && c <= '9') code = 0x824F + c - '0';
		out[n++] = code >> 8;
		out[n++] = code & 0xFF;
	}
	return n;
}

/* Writes the icon and icon.sys into the save folder if they're missing. */
static void write_icon(void)
{
	static const iconIVECTOR bg[4] = {
		{ 20, 60, 90, 0 },    /* top left: the title screen's blue */
		{ 0, 20, 40, 0 },     /* top right */
		{ 0, 20, 40, 0 },     /* bottom left */
		{ 20, 60, 90, 0 },    /* bottom right */
	};
	/* ps2sdk's memory card sample's lighting */
	static const iconFVECTOR light_dir[3] = {
		{ 0.5, 0.5, 0.5, 0.0 }, { 0.0, -0.4, -0.1, 0.0 }, { -0.5, -0.5, 0.5, 0.0 }
	};
	static const iconFVECTOR light_col[3] = {
		{ 0.3, 0.3, 0.3, 0.0 }, { 0.4, 0.4, 0.4, 0.0 }, { 0.5, 0.5, 0.5, 0.0 }
	};
	static const iconFVECTOR ambient = { 0.5, 0.5, 0.5, 0.0 };
	mcIcon sys;
	FILE *f;
	u8 *icon;
	size_t size;
	int n;

	f = fopen(SAVE_DIR "/icon.sys", "rb");
	if (f != NULL) {
		fclose(f);
		return;
	}
	icon = make_icon(&size);
	if (icon == NULL || !write_file(SAVE_DIR "/" ICON_FILE, icon, size)) {
		fprintf(stderr, "could not write the save's icon\n");
		free(icon);
		return;
	}
	free(icon);

	memset(&sys, 0, sizeof(sys));
	memcpy(sys.head, "PS2D", 4);
	sys.type = MCICON_TYPE_SAVED_DATA;
	n = to_sjis((u8 *)sys.title, "Meritous");
	sys.nlOffset = n;                         /* where the second line starts, in bytes */
	to_sjis((u8 *)sys.title + n, "Saved game");
	sys.trans = 0x60;
	memcpy(sys.bgCol, bg, sizeof(bg));
	memcpy(sys.lightDir, light_dir, sizeof(light_dir));
	memcpy(sys.lightCol, light_col, sizeof(light_col));
	memcpy(sys.lightAmbient, ambient, sizeof(ambient));
	strcpy((char *)sys.view, ICON_FILE);
	strcpy((char *)sys.copy, ICON_FILE);
	strcpy((char *)sys.del, ICON_FILE);
	if (!write_file(SAVE_DIR "/icon.sys", &sys, sizeof(sys)))
		fprintf(stderr, "could not write icon.sys\n");
	else
		fprintf(stderr, "wrote the save's icon\n");
}

/* A save being written: its temporary and final names. */
static gzFile writing = NULL;
static char writing_tmp[300], writing_final[300];

gzFile ps2_gzopen(const char *path, const char *mode)
{
	char buf[300];
	gzFile f;

	if (!strchr(mode, 'w')) return save_path(path, buf, sizeof(buf)) ? gzopen(buf, mode) : NULL;
	/* The card may have been put in or taken out since start-up. */
	if (!card_ready(0)) return NULL;
	write_icon();
	save_path(path, buf, sizeof(buf));
	snprintf(writing_final, sizeof(writing_final), "%s", buf);
	snprintf(writing_tmp, sizeof(writing_tmp), "%s/SAVE.NEW", SAVE_DIR);
	f = gzopen(writing_tmp, mode);
	if (f == NULL) {
		fprintf(stderr, "could not open %s for writing (errno %d)\n", writing_tmp, errno);
		show_notice("Could not write to the card in slot 1:", "the game was not saved.");
	}
	writing = f;
	return f;
}

int ps2_gzclose(gzFile f)
{
	int r = gzclose(f);
	if (f != NULL && f == writing) {
		writing = NULL;
		if (r == Z_OK) {
			remove(writing_final);
			if (rename(writing_tmp, writing_final) != 0 && card_rename(writing_tmp, writing_final) != 0)
				r = Z_ERRNO;
		}
		if (r != Z_OK) {
			fprintf(stderr, "could not finish %s (zlib %d, errno %d)\n", writing_final, r, errno);
			remove(writing_tmp);
			show_notice("Could not write to the card in slot 1:", "the game was not saved.");
		} else {
			fprintf(stderr, "saved to %s\n", writing_final);
		}
	}
	return r;
}

/* ------------------------------------------------------------------ */
/* Start-up */

static void pads_init(void);

static void report_exit(void)
{
	if (ps2_test_mode) fprintf(stderr, "meritous: exit\n");
}

/* In a test run, stderr (the game's log) goes to the EE's serial port,
 * which PCSX2 logs. */
static int sio_stream_write(void *cookie, const char *buf, int n)
{
	(void)cookie;
	sio_write((void *)buf, n);
	return n;
}

int main(int argc, char **argv)
{
	static char *game_argv[] = { "meritous", NULL };
	(void)argc; (void)argv;

	if (data_find(SCRIPT, NULL) != NULL) {
		FILE *f = funopen(NULL, NULL, sio_stream_write, NULL, NULL);
		ps2_test_mode = 1;
		if (f != NULL) {
			setvbuf(f, NULL, _IOLBF, 256);
			stderr = f;
		}
		atexit(report_exit);
		fprintf(stderr, "meritous: starting\n");
	}
	/* A clean I/O processor, which can load the drivers built into the
	 * program (sbv patches). */
	SifInitRpc(0);
	while (!SifIopReset("", 0)) { }
	while (!SifIopSync()) { }
	SifInitRpc(0);
	sbv_patch_enable_lmb();
	sbv_patch_disable_prefix_check();
	if (ps2_test_mode) fprintf(stderr, "meritous: I/O processor reset\n");

	/* Only the drivers the game needs: file I/O and the memory cards (which
	 * start the serial driver the controllers share).  The all-in-one
	 * init_ps2_filesystem_driver() also waits for USB and other devices. */
	init_fileXio_driver();
	init_memcard_driver(true);
	if (ps2_test_mode) fprintf(stderr, "meritous: memory card drivers started\n");
	pads_init();
	if (ps2_test_mode) fprintf(stderr, "meritous: controller drivers started\n");
	SDL_GetTicks();

	/* A test run's memory card (PCSX2 makes a blank one) is formatted;
	 * a player's never is. */
	if (ps2_test_mode && card_status(NULL) == CARD_UNFORMATTED) {
		int result;
		fprintf(stderr, "formatting the test memory card\n");
		mcFormat(0, 0);
		mcSync(0, NULL, &result);
	}
	/* The save folder, if a formatted card is in slot 1. */
	card_ready(1);
	fprintf(stderr, have_card ? "saves go in " SAVE_DIR "\n" : "no usable memory card in slot 1\n");

	return meritous_main(1, game_argv);
}

void SDL_Quit(void)
{
	Mix_CloseAudio();
	ps2_video_shutdown();
}

/* ------------------------------------------------------------------ */
/* Timing: the EE's timer counts the bus clock. */

Uint32 SDL_GetTicks(void)
{
	static u64 start = 0;
	u64 now = GetTimerSystemTime();
	if (start == 0) start = now;
	return (Uint32)((now - start) / (kBUSCLK / 1000));
}

void SDL_Delay(Uint32 ms)
{
	if (ms > 0) usleep(ms * 1000);
}

/* ------------------------------------------------------------------ */
/* Input.  DualShock controllers in either port act as keys, laid out as on
 * the Dreamcast:
 *
 *   Left stick / D-pad   arrow keys
 *   Cross, R1, R2        Space   (charge the PSI circuit, menu select)
 *   Circle               Enter   (activate, read, confirm)
 *   Square, Select       Tab     (map)
 *   Triangle             H       (help)
 *   Start                Esc     (quit prompt, close map or help)
 *   L1, L2               P       (pause)
 */

enum { V_UP, V_DOWN, V_LEFT, V_RIGHT, V_SPACE, V_ENTER, V_TAB, V_HELP, V_ESC, V_PAUSE, V_COUNT };

static const SDLKey vkey_sym[V_COUNT] = {
	SDLK_UP, SDLK_DOWN, SDLK_LEFT, SDLK_RIGHT, SDLK_SPACE,
	SDLK_RETURN, SDLK_TAB, SDLK_h, SDLK_ESCAPE, SDLK_p
};

static int vkey_down[V_COUNT];
static char pad_area[2][256] __attribute__((aligned(64)));
static int pad_open[2];
static int pad_analog[2];
static int pads_connected = 1;   /* at the last poll; assumed until then */

static void pads_init(void)
{
	int port;
	init_joystick_driver(false);
	for (port = 0; port < 2; port++) pad_open[port] = padPortOpen(port, 0, pad_area[port]) != 0;
}

static int axis_on(int value, int was_on, int on_at, int off_at)
{
	return was_on ? value > off_at : value > on_at;
}

void port_input_poll(void)
{
	int now[V_COUNT];
	int i, port;

	memset(now, 0, sizeof(now));
	pads_connected = 0;
	for (port = 0; port < 2; port++) {
		struct padButtonStatus st;
		int state;
		u16 b;
		if (!pad_open[port]) continue;
		state = padGetState(port, 0);
		if (state == PAD_STATE_STABLE || state == PAD_STATE_FINDCTP1 || state == PAD_STATE_EXECCMD)
			pads_connected++;
		if (state != PAD_STATE_STABLE && state != PAD_STATE_FINDCTP1) {
			pad_analog[port] = 0;
			continue;
		}
		/* Turn on a DualShock's sticks once. */
		if (!pad_analog[port] && state == PAD_STATE_STABLE) {
			padSetMainMode(port, 0, PAD_MMODE_DUALSHOCK, PAD_MMODE_LOCK);
			pad_analog[port] = 1;
			continue;
		}
		if (padRead(port, 0, &st) == 0) continue;
		b = 0xFFFF ^ st.btns;
		now[V_UP]    |= (b & PAD_UP) || axis_on(128 - st.ljoy_v, vkey_down[V_UP], 64, 40);
		now[V_DOWN]  |= (b & PAD_DOWN) || axis_on(st.ljoy_v - 128, vkey_down[V_DOWN], 64, 40);
		now[V_LEFT]  |= (b & PAD_LEFT) || axis_on(128 - st.ljoy_h, vkey_down[V_LEFT], 64, 40);
		now[V_RIGHT] |= (b & PAD_RIGHT) || axis_on(st.ljoy_h - 128, vkey_down[V_RIGHT], 64, 40);
		now[V_SPACE] |= (b & (PAD_CROSS | PAD_R1 | PAD_R2)) != 0;
		now[V_ENTER] |= (b & PAD_CIRCLE) != 0;
		now[V_TAB]   |= (b & (PAD_SQUARE | PAD_SELECT)) != 0;
		now[V_HELP]  |= (b & PAD_TRIANGLE) != 0;
		now[V_ESC]   |= (b & PAD_START) != 0;
		now[V_PAUSE] |= (b & (PAD_L1 | PAD_L2)) != 0;
	}
	for (i = 0; i < V_COUNT; i++) {
		now[i] = now[i] != 0;
		if (now[i] != vkey_down[i]) {
			vkey_down[i] = now[i];
			port_push_key(vkey_sym[i], now[i]);
		}
	}
}

/* The game pauses while no controller is plugged in (src/keynames.h). */
const char *port_controller_warning(void)
{
	return pads_connected ? NULL : "No controller: connect one to continue.";
}

/* The game's prompts (src/keynames.h). */
char *port_key_text(int which)
{
	switch (which) {
	case PORT_KEY_ACTIVATE:   return "Circle";
	case PORT_KEY_HELP:       return "Triangle";
	case PORT_TXT_TELEPORT_1: return "Use the D-pad to locate a checkpoint. Press Circle to";
	case PORT_TXT_TELEPORT_2: return "teleport to this checkpoint. Press Start or Square once you are done.";
	default:                  return "Press Circle to confirm.";
	}
}

/* ------------------------------------------------------------------ */
/* Test hooks: a test build has TEST.TXT in its data. */

const char *port_test_script(void)
{
	return ps2_test_mode ? SCRIPT : NULL;
}

/* 'm': memory.  'a': sound buffers that ran dry, and the loudest sample
 * since the last 'a'. */
void port_test_command(char cmd, int arg)
{
	(void)arg;
	if (cmd == 'm') {
		struct mallinfo mi = mallinfo();
		fprintf(stderr, "memory: %d KB allocated, %d KB free in the heap\n",
		        mi.uordblks / 1024, mi.fordblks / 1024);
	}
	if (cmd == 'a') {
		fprintf(stderr, "audio: %lu underruns, peak level %d\n", ps2_audio_underruns, ps2_audio_peak);
		ps2_audio_peak = 0;
	}
}
