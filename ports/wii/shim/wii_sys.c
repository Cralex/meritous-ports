/*
 * wii_sys.c - Wii system layer for Meritous: start-up, files and saves,
 * controller input, the Home, Reset and Power buttons, and test hooks.
 *
 * The screen and sound are the GameCube port's (ports/gamecube/shim), as
 * are the built-in data and timing (gc_common.c).  The game's main() is
 * compiled as meritous_main() and runs in a thread with a 4 MB stack, as
 * when it kept a 1.2 MB array there (now on the heap).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <math.h>
#include <malloc.h>
#include <unistd.h>
#include <sys/stat.h>

#include <gccore.h>
#include <wiiuse/wpad.h>
#include <fat.h>
#include <zlib.h>

#include "SDL.h"
#include "SDL_mixer.h"
#include "port.h"
#include "gc.h"
#include "keynames.h"

#define GAME_STACK (4 * 1024 * 1024)
#define GAME_PRIO  50
#define SCRIPT     "TEST.TXT"

int meritous_main(int argc, char **argv);

int gc_test_mode = 0;

/* ------------------------------------------------------------------ */
/* Files.  The data comes from the program; anything else (the saved game)
 * from the save folder: the folder the game was started from (the
 * Homebrew Channel passes it), else apps/meritous or meritous on the SD
 * card or a USB drive. */

static char save_dir[256] = "";
static char *start_argv0 = NULL;      /* the game's path, if a loader gave one */

static int writable(const char *dir)
{
	char path[300];
	FILE *f;
	snprintf(path, sizeof(path), "%s/.meritous-test", dir);
	f = fopen(path, "wb");
	if (f == NULL) return 0;
	fclose(f);
	remove(path);
	return 1;
}

static void find_save_dir(const char *argv0)
{
	static const char *const dirs[] = {
		"sd:/apps/meritous", "usb:/apps/meritous", "sd:/meritous", "usb:/meritous"
	};
	int i;

	if (!fatInitDefault()) {
		fprintf(stderr, "No SD card or USB drive: games can't be saved.\n");
		return;
	}
	if (argv0 != NULL && (strncmp(argv0, "sd:/", 4) == 0 || strncmp(argv0, "usb:/", 5) == 0)) {
		char *slash;
		snprintf(save_dir, sizeof(save_dir), "%s", argv0);
		slash = strrchr(save_dir, '/');
		if (slash != NULL) *slash = 0;
		if (writable(save_dir)) return;
	}
	for (i = 0; i < 4; i++) {
		if (i >= 2) mkdir(dirs[i], 0777);
		if (writable(dirs[i])) {
			snprintf(save_dir, sizeof(save_dir), "%s", dirs[i]);
			return;
		}
	}
	save_dir[0] = 0;
	fprintf(stderr, "Nowhere to save: the SD card or USB drive can't be written to.\n");
}

static int is_data(const char *path)
{
	while (path[0] == '.' && path[1] == '/') path += 2;
	return strncmp(path, "dat/", 4) == 0 || strcmp(path, SCRIPT) == 0;
}

static int save_path(const char *path, char *buf, size_t size)
{
	if (save_dir[0] == 0) return 0;
	while (path[0] == '.' && path[1] == '/') path += 2;
	snprintf(buf, size, "%s/%s", save_dir, path);
	return 1;
}

FILE *wii_fopen(const char *path, const char *mode)
{
	char buf[300];
	if (is_data(path)) {
		size_t size;
		const void *data = gc_data_find(path, &size);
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

/* For the title screen: whether there's a save folder.  It's found at
 * start-up (the SD card and USB drive are mounted then). */
const char *port_save_warning(int *changed)
{
	*changed = 0;
	return save_dir[0] ? NULL : "No SD card or USB drive: no saving.";
}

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

/* A save being written: its temporary and final names. */
static gzFile writing = NULL;
static char writing_tmp[300], writing_final[300];

gzFile wii_gzopen(const char *path, const char *mode)
{
	char buf[300];
	gzFile f;

	if (!save_path(path, buf, sizeof(buf))) {
		if (strchr(mode, 'w')) show_notice("No SD card or USB drive:", "the game was not saved.");
		return NULL;
	}
	if (!strchr(mode, 'w')) return gzopen(buf, mode);
	snprintf(writing_final, sizeof(writing_final), "%s", buf);
	snprintf(writing_tmp, sizeof(writing_tmp), "%s.new", buf);
	f = gzopen(writing_tmp, mode);
	if (f == NULL) show_notice("Could not write to SD card or USB drive:", "the game was not saved.");
	writing = f;
	return f;
}

int wii_gzclose(gzFile f)
{
	int r = gzclose(f);
	if (f != NULL && f == writing) {
		writing = NULL;
		if (r == Z_OK) {
			remove(writing_final);
			if (rename(writing_tmp, writing_final) != 0) r = Z_ERRNO;
		}
		if (r != Z_OK) {
			remove(writing_tmp);
			show_notice("Could not write to SD card or USB drive:", "the game was not saved.");
		} else {
			fprintf(stderr, "saved to %s\n", writing_final);
		}
	}
	return r;
}

/* ------------------------------------------------------------------ */
/* Start-up and leaving */

static volatile int reset_pressed = 0, power_pressed = 0;

static void on_reset(u32 irq, void *ctx) { (void)irq; (void)ctx; reset_pressed = 1; }
static void on_power(void) { power_pressed = 1; }
static void on_remote_power(s32 chan) { (void)chan; power_pressed = 1; }

static void *game_thread(void *arg)
{
	static char *argv[] = { "meritous", NULL };
	(void)arg;
	return (void *)meritous_main(1, argv);
}

static void report_exit(void)
{
	if (gc_test_mode) fprintf(stderr, "meritous: exit\n");
}

int main(int argc, char **argv)
{
	lwp_t thread;
	void *ret = NULL;
	void *stack;

	if (gc_data_find(SCRIPT, NULL) != NULL) {
		gc_test_mode = 1;
		SYS_STDIO_Report(true);
		atexit(report_exit);
	}
	gc_video_init();
	PAD_Init();
	WPAD_Init();
	WPAD_SetDataFormat(WPAD_CHAN_ALL, WPAD_FMT_BTNS_ACC);
	SYS_SetResetCallback(on_reset);
	SYS_SetPowerCallback(on_power);
	WPAD_SetPowerButtonCallback(on_remote_power);

	start_argv0 = argc > 0 ? argv[0] : NULL;
	find_save_dir(start_argv0);
	if (save_dir[0]) fprintf(stderr, "saves go in %s\n", save_dir);
	SDL_GetTicks();

	stack = memalign(32, GAME_STACK);
	if (stack == NULL || LWP_CreateThread(&thread, game_thread, NULL, stack, GAME_STACK, GAME_PRIO) != 0) {
		fprintf(stderr, "Could not start the game thread.\n");
		return 1;
	}
	LWP_JoinThread(thread, &ret);
	return (int)ret;
}

void SDL_Quit(void)
{
	Mix_CloseAudio();
	gc_video_shutdown();
}

/* A loader such as the Homebrew Channel leaves a stub at 0x80001800 to
 * return to, marked "STUBHAXX", and passes the game's path on the SD card
 * or USB drive.  Dolphin, starting a .dol itself, sets the mark too but
 * passes no path, and returning to its stub left a black screen. */
static int loader_present(void)
{
	const volatile u32 *mark = (const volatile u32 *)0x80001804;
	return mark[0] == 0x53545542 && mark[1] == 0x48415858 && start_argv0 != NULL
	       && (strncmp(start_argv0, "sd:/", 4) == 0 || strncmp(start_argv0, "usb:/", 5) == 0);
}

/* Home or Reset: back to the Homebrew Channel (or whatever loader started
 * the game).  Started without one (as Dolphin starts a .dol), switch off
 * instead, which Dolphin takes as stopping.  Power: switch off. */
static void leave(int power_off)
{
	SDL_Quit();
	WPAD_Shutdown();
	if (power_off || !loader_present()) SYS_ResetSystem(SYS_POWEROFF, 0, 0);
	exit(0);
}

/* ------------------------------------------------------------------ */
/* Input.  Every controller acts as keys; see the table in
 * ports/wii/README.md.  The prompts name the buttons of the kind of
 * controller used last (port_key_text). */

enum { V_UP, V_DOWN, V_LEFT, V_RIGHT, V_SPACE, V_ENTER, V_TAB, V_HELP, V_ESC, V_PAUSE, V_COUNT };
enum { C_GAMECUBE, C_CLASSIC, C_REMOTE, C_NUNCHUK };

static const SDLKey vkey_sym[V_COUNT] = {
	SDLK_UP, SDLK_DOWN, SDLK_LEFT, SDLK_RIGHT, SDLK_SPACE,
	SDLK_RETURN, SDLK_TAB, SDLK_h, SDLK_ESCAPE, SDLK_p
};

static int vkey_down[V_COUNT];
static int last_ctrl = C_REMOTE;
static int remotes = 1;   /* Wii Remotes connected at the last poll; assumed until then */
/* PAD_ScanPads counts only the GameCube controllers with a new report, so
 * a poll made between two reports finds none: they're missing once none
 * has answered for a quarter of a second. */
static Uint32 pad_polled = 0, pad_answered = 0;   /* SDL_GetTicks() */

static int axis_on(float value, int was_on, float on_at, float off_at)
{
	return was_on ? value > off_at : value > on_at;
}

/* A Nunchuk or Classic Controller stick: its direction as arrow keys.  The
 * angle is in degrees clockwise from up, the magnitude 0 to 1. */
static void stick(const joystick_t *js, int *now)
{
	float x, y;
	if (!isfinite(js->ang) || !isfinite(js->mag) || js->mag < 0.2f) return;
	x = js->mag * sinf(js->ang * (float)M_PI / 180.0f);
	y = js->mag * cosf(js->ang * (float)M_PI / 180.0f);
	now[V_UP]    |= axis_on(y, vkey_down[V_UP], 0.45f, 0.3f);
	now[V_DOWN]  |= axis_on(-y, vkey_down[V_DOWN], 0.45f, 0.3f);
	now[V_LEFT]  |= axis_on(-x, vkey_down[V_LEFT], 0.45f, 0.3f);
	now[V_RIGHT] |= axis_on(x, vkey_down[V_RIGHT], 0.45f, 0.3f);
}

static void poll_gamecube(int *now)
{
	int chan;
	pad_polled = SDL_GetTicks();
	if (PAD_ScanPads()) pad_answered = pad_polled;
	for (chan = 0; chan < PAD_CHANMAX; chan++) {
		u16 b = PAD_ButtonsHeld(chan);
		int x = PAD_StickX(chan), y = PAD_StickY(chan);
		if (b) last_ctrl = C_GAMECUBE;
		now[V_UP]    |= (b & PAD_BUTTON_UP) || axis_on(y, vkey_down[V_UP], 40, 20);
		now[V_DOWN]  |= (b & PAD_BUTTON_DOWN) || axis_on(-y, vkey_down[V_DOWN], 40, 20);
		now[V_LEFT]  |= (b & PAD_BUTTON_LEFT) || axis_on(-x, vkey_down[V_LEFT], 40, 20);
		now[V_RIGHT] |= (b & PAD_BUTTON_RIGHT) || axis_on(x, vkey_down[V_RIGHT], 40, 20);
		now[V_SPACE] |= (b & (PAD_BUTTON_A | PAD_TRIGGER_R)) != 0;
		now[V_ENTER] |= (b & PAD_BUTTON_B) != 0;
		now[V_TAB]   |= (b & (PAD_BUTTON_X | PAD_TRIGGER_Z)) != 0;
		now[V_HELP]  |= (b & PAD_BUTTON_Y) != 0;
		now[V_ESC]   |= (b & PAD_BUTTON_START) != 0;
		now[V_PAUSE] |= (b & PAD_TRIGGER_L) != 0;
	}
}

static int poll_remotes(int *now)
{
	int chan, home = 0;
	WPAD_ScanPads();
	for (chan = 0; chan < WPAD_MAX_WIIMOTES; chan++) {
		u32 type, b;
		WPADData *d;
		s32 r = WPAD_Probe(chan, &type);
		if (r == WPAD_ERR_NONE || r == WPAD_ERR_NOT_READY) remotes++;
		if (r != WPAD_ERR_NONE) continue;
		d = WPAD_Data(chan);
		b = WPAD_ButtonsHeld(chan);
		if (b & (WPAD_BUTTON_HOME | WPAD_CLASSIC_BUTTON_HOME)) home = 1;

		if (type == WPAD_EXP_CLASSIC) {
			if (b & 0xFFFF0000u) last_ctrl = C_CLASSIC;
			now[V_UP]    |= (b & WPAD_CLASSIC_BUTTON_UP) != 0;
			now[V_DOWN]  |= (b & WPAD_CLASSIC_BUTTON_DOWN) != 0;
			now[V_LEFT]  |= (b & WPAD_CLASSIC_BUTTON_LEFT) != 0;
			now[V_RIGHT] |= (b & WPAD_CLASSIC_BUTTON_RIGHT) != 0;
			stick(&d->exp.classic.ljs, now);
			now[V_SPACE] |= (b & (WPAD_CLASSIC_BUTTON_A | WPAD_CLASSIC_BUTTON_FULL_R | WPAD_CLASSIC_BUTTON_ZR)) != 0;
			now[V_ENTER] |= (b & WPAD_CLASSIC_BUTTON_B) != 0;
			now[V_TAB]   |= (b & (WPAD_CLASSIC_BUTTON_X | WPAD_CLASSIC_BUTTON_MINUS)) != 0;
			now[V_HELP]  |= (b & WPAD_CLASSIC_BUTTON_Y) != 0;
			now[V_ESC]   |= (b & WPAD_CLASSIC_BUTTON_PLUS) != 0;
			now[V_PAUSE] |= (b & (WPAD_CLASSIC_BUTTON_FULL_L | WPAD_CLASSIC_BUTTON_ZL)) != 0;
		} else if (type == WPAD_EXP_NUNCHUK) {
			/* The remote pointed at the screen, the Nunchuk in the other hand. */
			if (b & ~(u32)WPAD_BUTTON_HOME) last_ctrl = C_NUNCHUK;
			now[V_UP]    |= (b & WPAD_BUTTON_UP) != 0;
			now[V_DOWN]  |= (b & WPAD_BUTTON_DOWN) != 0;
			now[V_LEFT]  |= (b & WPAD_BUTTON_LEFT) != 0;
			now[V_RIGHT] |= (b & WPAD_BUTTON_RIGHT) != 0;
			stick(&d->exp.nunchuk.js, now);
			now[V_SPACE] |= (b & (WPAD_BUTTON_B | WPAD_NUNCHUK_BUTTON_Z)) != 0;
			now[V_ENTER] |= (b & WPAD_BUTTON_A) != 0;
			now[V_TAB]   |= (b & WPAD_NUNCHUK_BUTTON_C) != 0;
			now[V_HELP]  |= (b & WPAD_BUTTON_MINUS) != 0;
			now[V_ESC]   |= (b & WPAD_BUTTON_PLUS) != 0;
			now[V_PAUSE] |= (b & WPAD_BUTTON_1) != 0;
		} else {
			/* The remote alone, held sideways with the D-pad on the left:
			 * its "up" points left. */
			if (b & ~(u32)WPAD_BUTTON_HOME) last_ctrl = C_REMOTE;
			now[V_UP]    |= (b & WPAD_BUTTON_RIGHT) != 0;
			now[V_DOWN]  |= (b & WPAD_BUTTON_LEFT) != 0;
			now[V_LEFT]  |= (b & WPAD_BUTTON_UP) != 0;
			now[V_RIGHT] |= (b & WPAD_BUTTON_DOWN) != 0;
			now[V_SPACE] |= (b & WPAD_BUTTON_2) != 0;
			now[V_ENTER] |= (b & WPAD_BUTTON_1) != 0;
			now[V_TAB]   |= (b & WPAD_BUTTON_A) != 0;
			now[V_HELP]  |= (b & WPAD_BUTTON_MINUS) != 0;
			now[V_ESC]   |= (b & WPAD_BUTTON_PLUS) != 0;
			now[V_PAUSE] |= (b & WPAD_BUTTON_B) != 0;
		}
	}
	return home;
}

void port_input_poll(void)
{
	int now[V_COUNT];
	int i, home;

	memset(now, 0, sizeof(now));
	remotes = 0;
	poll_gamecube(now);
	home = poll_remotes(now);
	if (power_pressed) leave(1);
	if (reset_pressed || home) leave(0);

	for (i = 0; i < V_COUNT; i++) {
		now[i] = now[i] != 0;
		if (now[i] != vkey_down[i]) {
			vkey_down[i] = now[i];
			port_push_key(vkey_sym[i], now[i]);
		}
	}
}

/* The game pauses while no controller is connected (src/keynames.h): a
 * Wii Remote turns itself off after a while, and a button wakes it. */
const char *port_controller_warning(void)
{
	if (SDL_GetTicks() - pad_polled > 100) port_input_poll();   /* not polled lately */
	if (remotes || SDL_GetTicks() - pad_answered < 250) return NULL;
	return "No controller: press a button on a Wii Remote.";
}

/* The game's prompts (src/keynames.h), for the controller used last. */
char *port_key_text(int which)
{
	static const char *const activate[] = { "B", "B", "1", "A" };
	static const char *const help[]     = { "Y", "Y", "-", "-" };
	static const char *const move[]     = { "stick", "stick", "D-pad", "stick" };
	static const char *const quit[]     = { "Start", "+", "+", "+" };
	static const char *const map[]      = { "X", "X", "A", "C" };
	static char buf[5][100];
	int c = last_ctrl;

	switch (which) {
	case PORT_KEY_ACTIVATE:
		return (char *)activate[c];
	case PORT_KEY_HELP:
		return (char *)help[c];
	case PORT_TXT_TELEPORT_1:
		snprintf(buf[which], sizeof(buf[which]), "Use the %s to locate a checkpoint. Press %s to",
		         move[c], activate[c]);
		break;
	case PORT_TXT_TELEPORT_2:
		snprintf(buf[which], sizeof(buf[which]), "teleport to this checkpoint. Press %s or %s once you are done.",
		         quit[c], map[c]);
		break;
	default:
		snprintf(buf[PORT_TXT_CONFIRM], sizeof(buf[0]), "Press %s to confirm.", activate[c]);
		which = PORT_TXT_CONFIRM;
		break;
	}
	return buf[which];
}

/* ------------------------------------------------------------------ */
/* Test hooks: a test build has TEST.TXT in its data. */

const char *port_test_script(void)
{
	return gc_test_mode ? SCRIPT : NULL;
}

/* 'm': memory.
 * 'a': sound buffers that ran dry, and the loudest sample since the last 'a'.
 * 'c': pretend controller <n> was used last (0 GameCube, 1 Classic,
 *      2 Remote, 3 Nunchuk), to check the prompts.
 * 'h': leave as the Home button does. */
void port_test_command(char cmd, int arg)
{
	if (cmd == 'm') {
		struct mallinfo mi = mallinfo();
		fprintf(stderr, "memory: %d KB allocated, %d KB free in the heap\n",
		        mi.uordblks / 1024, mi.fordblks / 1024);
	}
	if (cmd == 'a') {
		fprintf(stderr, "audio: %lu underruns, peak level %d\n", gc_audio_underruns, gc_audio_peak);
		gc_audio_peak = 0;
	}
	if (cmd == 'c' && arg >= 0 && arg <= 3) last_ctrl = arg;
	if (cmd == 'h') {
		fprintf(stderr, "leaving as the Home button does (%s)\n",
		        loader_present() ? "to the loader" : "no loader: switching off");
		leave(0);
	}
}
