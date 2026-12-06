/*
 * n64_sys.c - the N64 backend for Meritous (a prototype): start-up, the
 * game's data, timing, the controllers and test hooks.  The screen is in
 * n64_video.c and the sound in n64_audio.c.
 *
 * The N64 has 4 MB of RAM, 8 MB with the Expansion Pak, which the game
 * needs.  The game's data stays on the cartridge (libdragon's DragonFS) and
 * is read when the game opens a file, so only what the game has loaded
 * takes memory.  There are no threads: the game runs as libdragon's main
 * program and the sound is mixed on it (port_audio_pump).  The prototype
 * can't save.
 *
 * libdragon's log (stderr) goes to the IS-Viewer, which emulators such as
 * ares print.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <malloc.h>
#include <unistd.h>

#include <libdragon.h>
#include <zlib.h>

#include "SDL.h"
#include "port.h"
#include "n64.h"
#include "keynames.h"

#define SCRIPT     "TEST.TXT"
#define STACK_SIZE (256 * 1024)        /* set in ports/n64/Dockerfile */
#define STACK_FILL 0x5A5A5A5Au

int meritous_main(int argc, char **argv);

int n64_test_mode = 0;

/* ------------------------------------------------------------------ */
/* Files: the game's data from the cartridge.  Nothing can be written. */

static int rom_path(const char *path, char *buf, size_t size)
{
	while (path[0] == '.' && path[1] == '/') path += 2;
	if (strncmp(path, "dat/", 4) != 0 && strcmp(path, SCRIPT) != 0) return 0;
	snprintf(buf, size, "rom:/%s", path);
	return 1;
}

/* fopen() for the game (n64_compat.h) */
FILE *n64_fopen(const char *path, const char *mode)
{
	char buf[96];
	if (strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+')) {
		errno = EROFS;
		return NULL;
	}
	if (!rom_path(path, buf, sizeof(buf))) {
		errno = ENOENT;           /* such as the saved game */
		return NULL;
	}
	return fopen(buf, mode);
}

/* For the title screen (MERITOUS_SAVE_WARNING). */
const char *port_save_warning(int *changed)
{
	*changed = 0;
	return "This N64 prototype can't save games yet.";
}

/* Game functions used for the notice */
void DrawRect(int x, int y, int w, int h, unsigned char c);
void draw_text(int x, int y, char *str, Uint8 tcol);
void VideoUpdate(void);

/* A save the game tries to write: a notice for three seconds instead. */
gzFile n64_gzopen(const char *path, const char *mode)
{
	(void)path;
	if (strchr(mode, 'w')) {
		SDL_Event e;
		int i;
		DrawRect(194, 210, 252, 60, 80);
		DrawRect(196, 212, 248, 56, 20);
		draw_text(320 - 25 * 4, 224, "This prototype can't save:", 255);
		draw_text(320 - 23 * 4, 244, "the game was not saved.", 200);
		VideoUpdate();
		for (i = 0; i < 60; i++) {
			SDL_Delay(50);
			while (SDL_PollEvent(&e)) { }
		}
		fprintf(stderr, "meritous: a save was asked for; the prototype can't save\n");
	}
	return NULL;
}

/* ------------------------------------------------------------------ */
/* Timing: the CPU's counter (46.875 MHz).  SDL_Delay waits keeping the
 * sound fed. */

static uint64_t start_ticks;

Uint32 SDL_GetTicks(void)
{
	return (Uint32)TICKS_TO_MS(get_ticks() - start_ticks);
}

uint64_t n64_ticks_video = 0, n64_ticks_mix = 0, n64_ticks_delay = 0;

void SDL_Delay(Uint32 ms)
{
	uint64_t t0 = get_ticks(), until = t0 + TICKS_FROM_MS((uint64_t)ms), now;
	/* Mixing a buffer takes several ms, so near the end of the wait only
	 * what fits is mixed (the rest at the next screen update), or the
	 * frame would be late. */
	while ((now = get_ticks()) < until)
		n64_audio_pump_within(until - now);
	n64_ticks_delay += get_ticks() - t0;
}

/* ------------------------------------------------------------------ */
/* Start-up */

/* The stack's lowest part, filled at start-up so that 'm' can tell how
 * deep it has gone. */
static uint32_t *stack_bottom;

static void fill_stack(void)
{
	uint32_t *p, *sp = (uint32_t *)__builtin_frame_address(0);
	stack_bottom = (uint32_t *)(KSEG0_START_ADDR + get_memory_size() - STACK_SIZE);
	for (p = stack_bottom; p < sp - 256; p++) *p = STACK_FILL;
}

static void report_exit(void)
{
	fprintf(stderr, "meritous: exit\n");
}

int main(void)
{
	static char *argv[] = { "meritous", NULL };

	start_ticks = get_ticks();
	debug_init_isviewer();
	fill_stack();
	if (!is_memory_expanded()) {
		/* The game needs about 6 MB: say so on the screen. */
		console_init();
		console_set_render_mode(RENDER_MANUAL);
		printf("\n\n  Meritous needs the Expansion Pak.\n\n"
		       "  Switch the N64 off, put the\n"
		       "  Expansion Pak in, and try again.\n");
		console_render();
		fprintf(stderr, "meritous: no Expansion Pak\n");
		for (;;) { }
	}
	if (dfs_init(DFS_DEFAULT_LOCATION) != DFS_ESUCCESS) {
		fprintf(stderr, "meritous: the game's data wasn't found on the cartridge\n");
		for (;;) { }
	}
	assert_memory_expanded();     /* tells libdragon the heap may pass 4 MB */
	joypad_init();
	{
		FILE *f = fopen("rom:/" SCRIPT, "r");
		n64_test_mode = f != NULL;
		if (f) fclose(f);
	}
	atexit(report_exit);
	n64_video_init();
	fprintf(stderr, "meritous: starting, %d KB of RAM\n", get_memory_size() / 1024);
	return meritous_main(1, argv);
}

void SDL_Quit(void)
{
}

/* ------------------------------------------------------------------ */
/* Input: the controllers act as keys, laid out as on the other consoles:
 *
 *   Control stick / D-pad  arrow keys
 *   A, Z                   Space   (charge the PSI circuit, menu select)
 *   B                      Enter   (activate, read, confirm)
 *   R                      Tab     (map)
 *   C-Up                   H       (help)
 *   Start                  Esc     (quit prompt, close map or help)
 *   L                      P       (pause)
 */

enum { V_UP, V_DOWN, V_LEFT, V_RIGHT, V_SPACE, V_ENTER, V_TAB, V_HELP, V_ESC, V_PAUSE, V_COUNT };

static const SDLKey vkey_sym[V_COUNT] = {
	SDLK_UP, SDLK_DOWN, SDLK_LEFT, SDLK_RIGHT, SDLK_SPACE,
	SDLK_RETURN, SDLK_TAB, SDLK_h, SDLK_ESCAPE, SDLK_p
};

static int vkey_down[V_COUNT];
static int pads_connected = 1;

/* The stick, with hysteresis so that it doesn't chatter.  Values run from
 * about -85 to 85. */
static int axis_on(int value, int was_on)
{
	return was_on ? value > 20 : value > 40;
}

void port_input_poll(void)
{
	int now[V_COUNT];
	int i, connected = 0;

	memset(now, 0, sizeof(now));
	joypad_poll();
	JOYPAD_PORT_FOREACH (port) {
		joypad_inputs_t in;
		if (!joypad_is_connected(port)) continue;
		connected++;
		in = joypad_get_inputs(port);
		now[V_UP]    |= in.btn.d_up    || axis_on(in.stick_y, vkey_down[V_UP]);
		now[V_DOWN]  |= in.btn.d_down  || axis_on(-in.stick_y, vkey_down[V_DOWN]);
		now[V_LEFT]  |= in.btn.d_left  || axis_on(-in.stick_x, vkey_down[V_LEFT]);
		now[V_RIGHT] |= in.btn.d_right || axis_on(in.stick_x, vkey_down[V_RIGHT]);
		now[V_SPACE] |= in.btn.a || in.btn.z;
		now[V_ENTER] |= in.btn.b;
		now[V_TAB]   |= in.btn.r;
		now[V_HELP]  |= in.btn.c_up;
		now[V_ESC]   |= in.btn.start;
		now[V_PAUSE] |= in.btn.l;
	}
	pads_connected = connected;
	for (i = 0; i < V_COUNT; i++) {
		now[i] = now[i] != 0;
		if (now[i] != vkey_down[i]) {
			vkey_down[i] = now[i];
			port_push_key(vkey_sym[i], now[i]);
		}
	}
}

/* The game pauses while no controller is plugged in (src/keynames.h);
 * not in a test, whose input comes from its script. */
const char *port_controller_warning(void)
{
	if (n64_test_mode) return NULL;
	return pads_connected ? NULL : "No controller: connect one to continue.";
}

/* The game's prompts (src/keynames.h). */
char *port_key_text(int which)
{
	switch (which) {
	case PORT_KEY_ACTIVATE:   return "B";
	case PORT_KEY_HELP:       return "C-Up";
	case PORT_TXT_TELEPORT_1: return "Use the D-pad to locate a checkpoint. Press B to";
	case PORT_TXT_TELEPORT_2: return "teleport to this checkpoint. Press Start or R once you are done.";
	default:                  return "Press B to confirm.";
	}
}

/* ------------------------------------------------------------------ */
/* Test hooks: a test build has TEST.TXT in its file system. */

const char *port_test_script(void)
{
	return n64_test_mode ? SCRIPT : NULL;
}

extern char __text_start[], end[];
extern int total_enemies, killed_enemies, total_gems;

/* 'm': memory, and the monsters and gems.  'a': sound buffers that ran
 * dry, and the loudest sample since the last 'a'.  'p': where the time
 * went since the last 'p'. */
void port_test_command(char cmd, int arg)
{
	(void)arg;
	if (cmd == 'm') {
		struct mallinfo mi = mallinfo();
		heap_stats_t hs;
		uint32_t *p = stack_bottom;
		int program = (int)(end - __text_start);
		while (*p == STACK_FILL) p++;
		sys_get_heap_stats(&hs);
		fprintf(stderr, "memory: program %d KB; heap %d KB in use, %d KB claimed (most so far), "
		        "%d KB never claimed; stack %d KB deepest of %d KB; RAM %d KB\n",
		        program / 1024, mi.uordblks / 1024, mi.arena / 1024,
		        (hs.total - mi.arena) / 1024,
		        (int)((uint32_t *)(stack_bottom + STACK_SIZE / 4) - p) * 4 / 1024, STACK_SIZE / 1024,
		        get_memory_size() / 1024);
		fprintf(stderr, "monsters: %d (%d killed); gems lying: %d\n", total_enemies, killed_enemies, total_gems);
	}
	if (cmd == 'r') n64_hw_verify(arg);
	if (cmd == 'p') {
		static uint64_t since = 0;
		uint64_t now = get_ticks(), all = now - since;
		/* Sound is mixed within the waits and the game's own time too,
		 * so the mixing overlaps the other figures. */
		fprintf(stderr, "time: %lu ms: screen updates %lu ms, waiting %lu ms, the game %lu ms; "
		        "sound mixing (within those) %lu ms\n",
		        (unsigned long)TICKS_TO_MS(all), (unsigned long)TICKS_TO_MS(n64_ticks_video),
		        (unsigned long)TICKS_TO_MS(n64_ticks_delay),
		        (unsigned long)TICKS_TO_MS(all - n64_ticks_video - n64_ticks_delay),
		        (unsigned long)TICKS_TO_MS(n64_ticks_mix));
		since = now;
		n64_ticks_video = n64_ticks_mix = n64_ticks_delay = 0;
	}
	if (cmd == 'a') {
		fprintf(stderr, "audio: %lu underruns, peak level %d\n", n64_audio_underruns, n64_audio_peak);
		n64_audio_peak = 0;
	}
}

