/*
 * nds_sys.c - the DSi backend for Meritous (in DSi mode: 133 MHz, 16 MB):
 * start-up, the game's data, timing, buttons and test hooks.  The screens
 * are in nds_video.c.  Work in progress.
 *
 * The game draws 640x480 frames, which nds_video.c fits onto the two DS
 * screens.  The data is built into the program (data_pak, as on the
 * GameCube), and fopen() reads it from memory.  Sound is mixed every
 * frame, so its cost counts, but not played yet.  Saving goes nowhere yet.
 *
 * The game's main() is compiled as meritous_main() and runs in a thread
 * with a 4 MB stack: it keeps a 640x480 int array (1.2 MB) on the stack.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <malloc.h>
#include <nds.h>
#include <errno.h>

#include "SDL.h"
#include "port.h"
#include "nds_port.h"

#define GAME_STACK (4 * 1024 * 1024)
#define SCRIPT     "TEST.TXT"

int meritous_main(int argc, char **argv);

int nds_test_mode = 0;

/* ------------------------------------------------------------------ */
/* Files: the game's data, linked in by Makefile.nds (the archive written by
 * ports/gamecube/mkpak.py; its numbers are big-endian). */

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

/* fopen() for the game (nds_compat.h): files are read from the archive.
 * There is nowhere to write files. */
FILE *nds_fopen(const char *path, const char *mode)
{
	size_t size;
	const void *data;

	if (strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+')) {
		errno = EROFS;
		return NULL;
	}
	data = data_find(path, &size);
	if (data == NULL) {
		errno = ENOENT;
		return NULL;
	}
	return fmemopen((void *)data, size, "rb");
}

/* ------------------------------------------------------------------ */
/* Timing: calico's tick counter (2^24 / 64 Hz). */

static u64 start_ticks;

u64 nds_usec(void)
{
	return (tickGetCount() - start_ticks) * 1000000ULL / TICK_FREQ;
}

Uint32 SDL_GetTicks(void)
{
	return (Uint32)(nds_usec() / 1000);
}

/* Time spent waiting, for the statistics (see nds_stats). */
u64 nds_sleep_us = 0;

void SDL_Delay(Uint32 ms)
{
	u64 t0 = nds_usec();
	if (ms > 0) threadSleep(ms * 1000);
	nds_sleep_us += nds_usec() - t0;
}

/* ------------------------------------------------------------------ */
/* Start-up */

static void *game_thread_stack;
static Thread game_thread;

static int game_main(void *arg)
{
	static char *argv[] = { "meritous", NULL };
	(void)arg;
	return meritous_main(1, argv);
}

static void report_exit(void)
{
	fprintf(stderr, "meritous: exit\n");
}

int main(int argc, char **argv)
{

	start_ticks = tickGetCount();
	consoleDebugInit(DebugDevice_NOCASH);      /* stderr: the emulator's log */
	setCpuClock(true);                         /* 133 MHz on a DSi */
	fprintf(stderr, "meritous: starting, %s mode, %s\n", isDSiMode() ? "DSi" : "DS",
	        (REG_SCFG_CLK & 1) ? "CPU at 133 MHz" : "CPU at 67 MHz");

	(void)argc; (void)argv;
	nds_test_mode = data_find(SCRIPT, NULL) != NULL;
	atexit(report_exit);
	nds_video_init();

	game_thread_stack = memalign(8, GAME_STACK);
	if (game_thread_stack == NULL) {
		fprintf(stderr, "meritous: no memory for the game's stack\n");
		for (;;) swiWaitForVBlank();
	}
	threadPrepare(&game_thread, game_main, NULL, (u8 *)game_thread_stack + GAME_STACK, MAIN_THREAD_PRIO + 1);
	threadAttachLocalStorage(&game_thread, NULL);
	threadStart(&game_thread);
	fprintf(stderr, "meritous: game thread started\n");
	exit(threadJoin(&game_thread));
}

void SDL_Quit(void)
{
}

/* ------------------------------------------------------------------ */
/* Sound: mixed but not played yet.  nds_video.c calls nds_mix_frame() for
 * each frame, which mixes a frame's worth, so its cost counts. */

void nds_mix_frame(void)
{
	static Sint16 buf[NDS_MIX_RATE / 30 * 2 + 64];
	port_mix(buf, NDS_MIX_RATE / 30);
}

int port_audio_start(int *rate, int *stereo16)
{
	*rate = NDS_MIX_RATE;
	*stereo16 = 1;
	return 1;
}
void port_audio_stop(void) { }
void port_audio_pump(void) { }
void port_audio_lock(void) { }
void port_audio_unlock(void) { }

/* ------------------------------------------------------------------ */
/* Input: the buttons act as keys, laid out as on the GameCube:
 *
 *   D-pad            arrow keys
 *   A, R             Space   (charge the PSI circuit, menu select)
 *   B                Enter   (activate, read, confirm)
 *   X, Select        Tab     (map)
 *   Y                H       (help)
 *   Start            Esc     (quit prompt, close map or help)
 *   L                P       (pause)
 */

enum { V_UP, V_DOWN, V_LEFT, V_RIGHT, V_SPACE, V_ENTER, V_TAB, V_HELP, V_ESC, V_PAUSE, V_COUNT };

static const SDLKey vkey_sym[V_COUNT] = {
	SDLK_UP, SDLK_DOWN, SDLK_LEFT, SDLK_RIGHT, SDLK_SPACE,
	SDLK_RETURN, SDLK_TAB, SDLK_h, SDLK_ESCAPE, SDLK_p
};
static const u32 vkey_mask[V_COUNT] = {
	KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_A | KEY_R,
	KEY_B, KEY_X | KEY_SELECT, KEY_Y, KEY_START, KEY_L
};
static int vkey_down[V_COUNT];

void port_input_poll(void)
{
	u32 held;
	int i;
	scanKeys();
	held = keysHeld();
	for (i = 0; i < V_COUNT; i++) {
		int now = (held & vkey_mask[i]) != 0;
		if (now != vkey_down[i]) {
			vkey_down[i] = now;
			port_push_key(vkey_sym[i], now);
		}
	}
}

/* ------------------------------------------------------------------ */
/* Test hooks: a test build has TEST.TXT in its file system. */

const char *port_test_script(void)
{
	return nds_test_mode ? SCRIPT : NULL;
}

/* The heap's bounds, set by calico's start-up code. */
extern char *fake_heap_start, *fake_heap_end;

/* 'm': memory.  'p': where the time went since the last 'p'. */
void port_test_command(char cmd, int arg)
{
	(void)arg;
	if (cmd == 'm') {
		struct mallinfo mi = mallinfo();
		char *brk = sbrk(0);
		fprintf(stderr, "memory: %d KB allocated; %d KB free in the heap and %d KB never claimed (heap %p-%p, %d KB)\n",
		        mi.uordblks / 1024, mi.fordblks / 1024, (int)(fake_heap_end - brk) / 1024,
		        fake_heap_start, fake_heap_end, (int)(fake_heap_end - fake_heap_start) / 1024);
	}
	if (cmd == 'p') nds_stats_log();
}
