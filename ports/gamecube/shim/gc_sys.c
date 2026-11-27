/*
 * gc_sys.c - GameCube system layer for Meritous: start-up, the game's data,
 * timing, controller input and test hooks.
 *
 * The game's main() is compiled as meritous_main() and runs in a thread
 * with a 4 MB stack: it keeps a 640x480 int array (1.2 MB) on the stack.
 * The sound has a thread of its own (gc_audio.c).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <malloc.h>
#include <unistd.h>

#include <gccore.h>
#include <ogc/lwp_watchdog.h>

#include "SDL.h"
#include "SDL_mixer.h"
#include "port.h"
#include "gc.h"
#include "savedelta.h"

#define GAME_STACK (4 * 1024 * 1024)
#define GAME_PRIO  50
#define SCRIPT     "TEST.TXT"

int meritous_main(int argc, char **argv);

int gc_test_mode = 0;

/* ------------------------------------------------------------------ */
/* The game's data, linked in by Makefile.gamecube (data_pak.s, made with
 * devkitPro's bin2s from the archive written by mkpak.py). */

extern const unsigned char data_pak[];

struct pak_entry {
	char name[64];
	unsigned int offset;
	unsigned int size;
};

const void *gc_data_find(const char *path, size_t *size)
{
	unsigned int n, i;
	const struct pak_entry *e;

	if (memcmp(data_pak, "MPAK", 4) != 0) return NULL;
	while (path[0] == '.' && path[1] == '/') path += 2;
	memcpy(&n, data_pak + 4, 4);
	e = (const struct pak_entry *)(data_pak + 8);
	for (i = 0; i < n; i++) {
		if (strcmp(e[i].name, path) == 0) {
			if (size) *size = e[i].size;
			return data_pak + e[i].offset;
		}
	}
	return NULL;
}

/* fopen() for the game (gc_compat.h): files are read from the archive.
 * There is nowhere to write files. */
FILE *gc_fopen(const char *path, const char *mode)
{
	size_t size;
	const void *data;

	if (strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+')) {
		errno = EROFS;
		return NULL;
	}
	data = gc_data_find(path, &size);
	if (data == NULL) {
		errno = ENOENT;
		return NULL;
	}
	return fmemopen((void *)data, size, "rb");
}

/* ------------------------------------------------------------------ */
/* Start-up */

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
	static unsigned char stack[GAME_STACK] __attribute__((aligned(32)));
	lwp_t thread;
	void *ret = NULL;
	(void)argc; (void)argv;

	/* A test build carries its script in the data; its log goes to
	 * Dolphin's OSReport output. */
	if (gc_data_find(SCRIPT, NULL) != NULL) {
		gc_test_mode = 1;
		SYS_STDIO_Report(true);
		atexit(report_exit);
	}
	gc_video_init();
	PAD_Init();
	SDL_GetTicks();

	if (LWP_CreateThread(&thread, game_thread, NULL, stack, GAME_STACK, GAME_PRIO) != 0) {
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

/* ------------------------------------------------------------------ */
/* Timing */

Uint32 SDL_GetTicks(void)
{
	static u64 start = 0;
	u64 now = gettime();
	if (start == 0) start = now;
	return (Uint32)ticks_to_millisecs(now - start);
}

void SDL_Delay(Uint32 ms)
{
	if (ms > 0) usleep(ms * 1000);
}

/* ------------------------------------------------------------------ */
/* Input.  Controllers act as keys, laid out as on the Dreamcast so that the
 * prompts (src/keynames.h) name the same buttons:
 *
 *   Control stick / D-pad  arrow keys
 *   A, R                   Space   (charge the PSI circuit, menu select)
 *   B                      Enter   (activate, read, confirm)
 *   X, Z                   Tab     (map)
 *   Y                      H       (help)
 *   Start                  Esc     (quit prompt, close map or help)
 *   L                      P       (pause)
 */

enum { V_UP, V_DOWN, V_LEFT, V_RIGHT, V_SPACE, V_ENTER, V_TAB, V_HELP, V_ESC, V_PAUSE, V_COUNT };

static const SDLKey vkey_sym[V_COUNT] = {
	SDLK_UP, SDLK_DOWN, SDLK_LEFT, SDLK_RIGHT, SDLK_SPACE,
	SDLK_RETURN, SDLK_TAB, SDLK_h, SDLK_ESCAPE, SDLK_p
};

static int vkey_down[V_COUNT];

/* The stick and the analogue triggers, with hysteresis so that they do not
 * chatter.  Stick values run from about -100 to 100, triggers 0 to 255. */
static int axis_on(int value, int was_on, int on_at, int off_at)
{
	return was_on ? value > off_at : value > on_at;
}

void port_input_poll(void)
{
	int now[V_COUNT];
	int i, chan;

	memset(now, 0, sizeof(now));
	PAD_ScanPads();
	for (chan = 0; chan < PAD_CHANMAX; chan++) {
		u16 b = PAD_ButtonsHeld(chan);
		int x = PAD_StickX(chan), y = PAD_StickY(chan);
		now[V_UP]    |= (b & PAD_BUTTON_UP) || axis_on(y, vkey_down[V_UP], 40, 20);
		now[V_DOWN]  |= (b & PAD_BUTTON_DOWN) || axis_on(-y, vkey_down[V_DOWN], 40, 20);
		now[V_LEFT]  |= (b & PAD_BUTTON_LEFT) || axis_on(-x, vkey_down[V_LEFT], 40, 20);
		now[V_RIGHT] |= (b & PAD_BUTTON_RIGHT) || axis_on(x, vkey_down[V_RIGHT], 40, 20);
		now[V_SPACE] |= (b & (PAD_BUTTON_A | PAD_TRIGGER_R))
		                || axis_on(PAD_TriggerR(chan), vkey_down[V_SPACE], 100, 60);
		now[V_ENTER] |= (b & PAD_BUTTON_B) != 0;
		now[V_TAB]   |= (b & (PAD_BUTTON_X | PAD_TRIGGER_Z)) != 0;
		now[V_HELP]  |= (b & PAD_BUTTON_Y) != 0;
		now[V_ESC]   |= (b & PAD_BUTTON_START) != 0;
		now[V_PAUSE] |= (b & PAD_TRIGGER_L)
		                || axis_on(PAD_TriggerL(chan), vkey_down[V_PAUSE], 100, 60);
	}
	for (i = 0; i < V_COUNT; i++) {
		now[i] = now[i] != 0;
		if (now[i] != vkey_down[i]) {
			vkey_down[i] = now[i];
			port_push_key(vkey_sym[i], now[i]);
		}
	}
}

/* ------------------------------------------------------------------ */
/* Test hooks: a test build has TEST.TXT in its data. */

const char *port_test_script(void)
{
	return gc_test_mode ? SCRIPT : NULL;
}

/* 'z': the next new game uses this seed.
 * 'm': memory.
 * 'a': sound buffers that ran dry, and the loudest sample since the last 'a'. */
void port_test_command(char cmd, int arg)
{
	if (cmd == 'z') sd_test_seed((unsigned int)arg);
	if (cmd == 'm') {
		struct mallinfo mi = mallinfo();
		fprintf(stderr, "memory: %d KB allocated, %d KB free in the heap, %lu KB unclaimed\n",
		        mi.uordblks / 1024, mi.fordblks / 1024,
		        (unsigned long)((char *)SYS_GetArena1Hi() - (char *)SYS_GetArena1Lo()) / 1024);
	}
	if (cmd == 'a') {
		fprintf(stderr, "audio: %lu underruns, peak level %d\n", gc_audio_underruns, gc_audio_peak);
		gc_audio_peak = 0;
	}
}
