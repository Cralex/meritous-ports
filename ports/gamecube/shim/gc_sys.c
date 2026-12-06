/*
 * gc_sys.c - GameCube system layer for Meritous: start-up, files,
 * controller input and test hooks.  (The built-in data and timing, shared
 * with the Wii, are in gc_common.c.)
 *
 * The game's main() is compiled as meritous_main() and runs in a thread
 * with a 4 MB stack, as when it kept a 1.2 MB array there (now on the
 * heap); it still has local arrays of up to 80 KB.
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
/* Files */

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
/* PAD_ScanPads counts only the controllers with a new report, so a poll
 * made between two reports finds none: a controller is missing once none
 * has answered for a quarter of a second. */
static Uint32 pad_polled = 0, pad_answered = 0;   /* SDL_GetTicks() */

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
	pad_polled = SDL_GetTicks();
	if (PAD_ScanPads()) pad_answered = pad_polled;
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

/* The game pauses while no controller is plugged in (src/keynames.h). */
const char *port_controller_warning(void)
{
	if (SDL_GetTicks() - pad_polled > 100) port_input_poll();   /* not polled lately */
	return SDL_GetTicks() - pad_answered < 250 ? NULL : "No controller: connect one to continue.";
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
