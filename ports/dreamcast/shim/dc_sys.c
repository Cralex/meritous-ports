/*
 * dc_sys.c - Dreamcast system layer for Meritous: start-up, timing,
 * controller and keyboard input, file paths and test hooks.
 *
 * The game's main() is compiled as meritous_main() and runs in a thread of
 * its own with a 4 MB stack (KallistiOS gives its first thread only 64 KB;
 * the game has local arrays of up to 80 KB, and once kept a 1.2 MB array,
 * now on the heap).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <kos.h>
#include <dc/maple.h>
#include <dc/maple/controller.h>
#include <dc/maple/keyboard.h>
#include <dc/video.h>
#include <dc/scif.h>
#include <zlib.h>
#include <malloc.h>
#include <unistd.h>

#include "SDL.h"
#include "SDL_mixer.h"
#include "port.h"
#include "dc.h"
#include "savedelta.h"

KOS_INIT_FLAGS(INIT_DEFAULT);

#define GAME_STACK (4 * 1024 * 1024)
#define DATA_DIR   "/cd"
#define SAVE_DIR   "/ram"

int meritous_main(int argc, char **argv);

static kthread_t *game_thd = NULL;

static void *game_thread(void *arg)
{
	static char *argv[] = { "meritous", NULL };
	(void)arg;
	return (void *)(intptr_t)meritous_main(1, argv);
}

int main(int argc, char **argv)
{
	kthread_attr_t attr;
	kthread_t *t;
	void *ret = NULL;
	(void)argc; (void)argv;

	/* Leaving the game (the A+B+X+Y+Start combination, or an error) goes to
	 * the Dreamcast's own menu.  KOS's default returns to a loader such as
	 * dcload, and from a disc there is none, so the machine crashes. */
	arch_set_exit_path(ARCH_EXIT_MENU);

	fs_chdir(DATA_DIR);
	SDL_GetTicks();

	memset(&attr, 0, sizeof(attr));
	attr.stack_size = GAME_STACK;
	attr.label = "meritous";
	t = thd_create_ex(&attr, game_thread, NULL);
	game_thd = t;
	if (t == NULL) {
		fprintf(stderr, "Could not start the game thread.\n");
		return 1;
	}
	thd_join(t, &ret);
	return (int)(intptr_t)ret;
}

const char *dc_cable_name(void)
{
	switch (vid_check_cable()) {
		case CT_VGA: return "VGA";
		case CT_RGB: return "RGB";
		case CT_COMPOSITE: return "composite";
		default: return "no cable";
	}
}

void SDL_Quit(void)
{
	Mix_CloseAudio();
	dc_video_shutdown();
}

/* ------------------------------------------------------------------ */
/* Files: data from the disc, anything else to the RAM disk.  See
 * dc_compat.h. */

static const char *map_path(const char *path, char *buf, size_t size)
{
	if (path[0] == '/' || strncmp(path, "dat/", 4) == 0) return path;
	snprintf(buf, size, "%s/%s", SAVE_DIR, path);
	return buf;
}

FILE *dc_fopen(const char *path, const char *mode)
{
	char buf[256];
	return fopen(map_path(path, buf, sizeof(buf)), mode);
}

gzFile dc_gzopen(const char *path, const char *mode)
{
	char buf[256];
	return gzopen(map_path(path, buf, sizeof(buf)), mode);
}

/* ------------------------------------------------------------------ */
/* Timing */

static uint64_t start_ms;
static int timer_started = 0;

Uint32 SDL_GetTicks(void)
{
	uint64_t now = timer_ms_gettime64();
	if (!timer_started) {
		start_ms = now;
		timer_started = 1;
	}
	return (Uint32)(now - start_ms);
}

/* thd_sleep() wakes on a scheduler tick, so short sleeps can last several
 * milliseconds too long, enough for the game to miss a vertical blank.
 * Sleep through most of a long wait, then yield until the deadline. */
#define SLEEP_SLACK_MS 12

void SDL_Delay(Uint32 ms)
{
	uint64_t until = timer_ms_gettime64() + ms;
	if (ms > SLEEP_SLACK_MS) thd_sleep(ms - SLEEP_SLACK_MS);
	do {
		thd_pass();
	} while (timer_ms_gettime64() < until);
}

/* ------------------------------------------------------------------ */
/* Input.  Controllers act as keys:
 *
 *   D-pad / analog stick   arrow keys
 *   A, right trigger       Space   (charge the PSI circuit, menu select)
 *   B                      Enter   (activate, read, confirm)
 *   X                      Tab     (map)
 *   Y                      H       (help)
 *   Start                  Esc     (quit prompt, close map or help)
 *   Left trigger           P       (pause)
 *
 * A Dreamcast keyboard works like a PC keyboard.  A+B+X+Y+Start together
 * quit to the Dreamcast menu. */

enum { V_UP, V_DOWN, V_LEFT, V_RIGHT, V_SPACE, V_ENTER, V_TAB, V_HELP, V_ESC, V_PAUSE, V_COUNT };

static const SDLKey vkey_sym[V_COUNT] = {
	SDLK_UP, SDLK_DOWN, SDLK_LEFT, SDLK_RIGHT, SDLK_SPACE,
	SDLK_RETURN, SDLK_TAB, SDLK_h, SDLK_ESCAPE, SDLK_p
};

static int vkey_down[V_COUNT];

/* Analog stick and triggers, with hysteresis so they do not chatter. */
static int axis_on(int value, int was_on, int dir)
{
	int v = value * dir;
	return was_on ? v > 32 : v > 64;
}

#define EXIT_COMBO (CONT_A | CONT_B | CONT_X | CONT_Y | CONT_START)

static void poll_controllers(void)
{
	int now[V_COUNT];
	int i, n;

	memset(now, 0, sizeof(now));
	for (n = 0; ; n++) {
		maple_device_t *dev = maple_enum_type(n, MAPLE_FUNC_CONTROLLER);
		cont_state_t *st;
		uint32_t b;
		if (dev == NULL) break;
		st = (cont_state_t *)maple_dev_status(dev);
		if (st == NULL) continue;
		b = st->buttons;
		if ((b & EXIT_COMBO) == EXIT_COMBO) exit(0);

		now[V_UP]    |= (b & CONT_DPAD_UP) || axis_on(st->joyy, vkey_down[V_UP], -1);
		now[V_DOWN]  |= (b & CONT_DPAD_DOWN) || axis_on(st->joyy, vkey_down[V_DOWN], 1);
		now[V_LEFT]  |= (b & CONT_DPAD_LEFT) || axis_on(st->joyx, vkey_down[V_LEFT], -1);
		now[V_RIGHT] |= (b & CONT_DPAD_RIGHT) || axis_on(st->joyx, vkey_down[V_RIGHT], 1);
		now[V_SPACE] |= (b & CONT_A) || axis_on(st->rtrig - 64, vkey_down[V_SPACE], 1);
		now[V_ENTER] |= (b & CONT_B) != 0;
		now[V_TAB]   |= (b & CONT_X) != 0;
		now[V_HELP]  |= (b & CONT_Y) != 0;
		now[V_ESC]   |= (b & CONT_START) != 0;
		now[V_PAUSE] |= axis_on(st->ltrig - 64, vkey_down[V_PAUSE], 1);
	}
	for (i = 0; i < V_COUNT; i++) {
		now[i] = now[i] != 0;
		if (now[i] != vkey_down[i]) {
			vkey_down[i] = now[i];
			port_push_key(vkey_sym[i], now[i]);
		}
	}
}

/* USB HID usage codes (as reported by the Dreamcast keyboard) -> SDL keys. */
static SDLKey hid_to_sdl(int k)
{
	if (k >= KBD_KEY_A && k <= KBD_KEY_A + 25) return (SDLKey)(SDLK_a + (k - KBD_KEY_A));
	if (k >= KBD_KEY_1 && k <= KBD_KEY_1 + 8) return (SDLKey)(SDLK_1 + (k - KBD_KEY_1));
	if (k >= KBD_KEY_F1 && k <= KBD_KEY_F1 + 11) return (SDLKey)(SDLK_F1 + (k - KBD_KEY_F1));
	switch (k) {
		case KBD_KEY_0:      return SDLK_0;
		case KBD_KEY_ENTER:  return SDLK_RETURN;
		case KBD_KEY_ESCAPE: return SDLK_ESCAPE;
		case KBD_KEY_BACKSPACE: return SDLK_BACKSPACE;
		case KBD_KEY_TAB:    return SDLK_TAB;
		case KBD_KEY_SPACE:  return SDLK_SPACE;
		case KBD_KEY_MINUS:  return SDLK_MINUS;
		case KBD_KEY_PLUS:   return SDLK_EQUALS;
		case KBD_KEY_COMMA:  return SDLK_COMMA;
		case KBD_KEY_PERIOD: return SDLK_PERIOD;
		case KBD_KEY_SLASH:  return SDLK_SLASH;
		case KBD_KEY_RIGHT:  return SDLK_RIGHT;
		case KBD_KEY_LEFT:   return SDLK_LEFT;
		case KBD_KEY_DOWN:   return SDLK_DOWN;
		case KBD_KEY_UP:     return SDLK_UP;
		case KBD_KEY_PAD_ENTER: return SDLK_RETURN;
		case KBD_KEY_PAD_8:  return SDLK_UP;
		case KBD_KEY_PAD_2:  return SDLK_DOWN;
		case KBD_KEY_PAD_4:  return SDLK_LEFT;
		case KBD_KEY_PAD_6:  return SDLK_RIGHT;
		default:             return SDLK_UNKNOWN;
	}
}

static uint8_t kbd_down[KBD_MAX_KEYS];

static void poll_keyboard(void)
{
	maple_device_t *dev = maple_enum_type(0, MAPLE_FUNC_KEYBOARD);
	kbd_state_t *st;
	int k;

	if (dev == NULL) return;
	st = kbd_get_state(dev);
	if (st == NULL) return;
	for (k = 0; k < KBD_MAX_KEYS; k++) {
		int down = st->key_states[k].is_down != 0;
		if (down != kbd_down[k]) {
			kbd_down[k] = down;
			port_push_key(hid_to_sdl(k), down);
		}
	}
}

/* The game pauses while there's no controller or keyboard
 * (src/keynames.h). */
const char *port_controller_warning(void)
{
	if (maple_enum_type(0, MAPLE_FUNC_CONTROLLER) != NULL
	    || maple_enum_type(0, MAPLE_FUNC_KEYBOARD) != NULL) return NULL;
	return "No controller: connect one to continue.";
}

void port_input_poll(void)
{
	poll_controllers();
	poll_keyboard();
}

/* ------------------------------------------------------------------ */
/* Test hooks: a test disc carries TEST.TXT in its root. */

const char *port_test_script(void)
{
	static const char *name = DATA_DIR "/TEST.TXT";
	FILE *f = fopen(name, "r");
	if (f == NULL) return NULL;
	fclose(f);
	/* Test runs send screenshots through the serial port (the log), so
	 * run it as fast as it goes. */
	scif_set_parameters(1562500, 1);
	scif_init();
	return name;
}

/* A sampling profiler for the game thread: 'k' starts it, 'K' stops it and
 * writes the sampled program counters to the log ("prof <pc> <count>"),
 * for sh-elf-addr2line.  Timer channel 1 (free in KallistiOS) interrupts
 * 2000 times a second, and the handler records where the game thread was;
 * samples taken while another thread ran are counted as 0. */
#define PROF_MAX 32768
static uint32_t prof_pc[PROF_MAX];
static volatile int prof_n = 0, prof_on = 0;

static void prof_irq(irq_t code, irq_context_t *context, void *data)
{
	(void)code; (void)data;
	timer_clear(TMU1);
	if (prof_on && prof_n < PROF_MAX)
		prof_pc[prof_n++] = thd_get_current() == game_thd ? CONTEXT_PC(*context) : 0;
}

static int cmp_u32(const void *a, const void *b)
{
	uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
	return x < y ? -1 : x > y;
}

static void prof_command(char cmd)
{
	if (cmd == 'k' && !prof_on) {
		prof_n = 0;
		prof_on = 1;
		irq_set_handler(EXC_TMU1_TUNI1, prof_irq, NULL);
		timer_prime(TMU1, 2000, 1);
		timer_start(TMU1);
	} else if (cmd == 'K' && prof_on) {
		int i, run = 1;
		timer_stop(TMU1);
		timer_disable_ints(TMU1);
		prof_on = 0;
		qsort(prof_pc, prof_n, sizeof(uint32_t), cmp_u32);
		for (i = 1; i <= prof_n; i++) {
			if (i < prof_n && prof_pc[i] == prof_pc[i - 1]) { run++; continue; }
			fprintf(stderr, "prof %08lx %d\n", (unsigned long)prof_pc[i - 1], run);
			run = 1;
		}
		fprintf(stderr, "prof end %d samples\n", prof_n);
	}
}

void port_test_command(char cmd, int arg)
{
	static uint64_t since = 0;
	prof_command(cmd);
	if (cmd == 'z') sd_test_seed((unsigned int)arg);   /* next new game uses this seed */
	if (cmd == 'p') {
		/* Share of the time since the last 'p' spent converting frames,
		 * waiting for the display, and mixing sound. */
		uint64_t now = timer_us_gettime64();
		double span = (double)(now - since);
		if (since) fprintf(stderr, "time: convert %.1f%%, wait %.1f%%, mix %.1f%%, %lu frames\n",
		                   100.0 * dc_convert_us / span, 100.0 * dc_wait_us / span,
		                   100.0 * dc_mix_us / span, port_frames_shown);
		since = now;
		dc_convert_us = dc_wait_us = dc_mix_us = 0;
	}
	if (cmd == 'm') {
		/* The heap grows up towards the top of the 16 MB of RAM. */
		struct mallinfo mi = mallinfo();
		uintptr_t top = (uintptr_t)sbrk(0);
		fprintf(stderr, "memory: %d KB allocated, %d KB free in the heap, %lu KB never used\n",
		        mi.uordblks / 1024, mi.fordblks / 1024,
		        (unsigned long)((0x8d000000 - top) / 1024));
	}
}
