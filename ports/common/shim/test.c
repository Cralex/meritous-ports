/*
 * test.c - scripted input for testing the ports unattended.
 *
 * The backend names the script (port_test_script: on DOS the file in the
 * MERITOUS_SCRIPT variable).  Each line is
 *     <ms> d <key>      key down   (<key> is an SDL 1.2 key code, e.g. 13)
 *     <ms> u <key>      key up
 *     <ms> s            save the screen as SHOTnn.BMP (displayed palette)
 *     <ms> v            compare video memory with the frame, report to the log
 *     <ms> f            report the frames shown so far and their intervals
 *     <ms> e <shield>   in play, go to the ending, as when the last boss is
 *                       beaten (a shield of 30 gives the best ending)
 *     <ms> q            exit the game
 * where <ms> is the time since start-up.  Lines must be in time order.
 * Other commands go to the backend (port_test_command).  Without a script
 * this file does nothing.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "SDL.h"
#include "port.h"

static FILE *script = NULL;
static int script_checked = 0;
static int have_line = 0;
static unsigned long next_ms;
static char next_cmd;
static int next_key;
static int shot_count = 0;

static void read_line(void)
{
	char line[128];
	have_line = 0;
	while (script && fgets(line, sizeof(line), script)) {
		next_key = 0;
		if (sscanf(line, "%lu %c %d", &next_ms, &next_cmd, &next_key) >= 2) {
			have_line = 1;
			return;
		}
	}
}

/* Returns 1 and fills *e when a scripted key event is due. */
int port_test_poll(SDL_Event *e)
{
	if (!script_checked) {
		const char *name = port_test_script();
		script_checked = 1;
		if (name) script = fopen(name, "r");
		read_line();
	}
	while (have_line && SDL_GetTicks() >= next_ms) {
		char cmd = next_cmd;
		int key = next_key;
		read_line();
		if (cmd == 'd' || cmd == 'u') {
			memset(e, 0, sizeof(*e));
			e->type = cmd == 'd' ? SDL_KEYDOWN : SDL_KEYUP;
			e->key.type = e->type;
			e->key.state = cmd == 'd';
			e->key.keysym.sym = (SDLKey)key;
			return 1;
		} else if (cmd == 's') {
			char name[16];
			sprintf(name, "SHOT%02d.BMP", shot_count++);
			port_save_displayed(name);
		} else if (cmd == 'v') {
			fprintf(stderr, "video verify (%s): %ld bytes differ\n", port_video_info(), port_video_verify());
		} else if (cmd == 'f') {
			int i;
			fprintf(stderr, "frames: %lu at %lu ms; intervals:", port_frames_shown, (unsigned long)SDL_GetTicks());
			for (i = 0; i < 64; i++) {
				if (port_frame_hist[i]) fprintf(stderr, " %dms*%lu", i, port_frame_hist[i]);
				port_frame_hist[i] = 0;
			}
			fprintf(stderr, "\n");
		} else if (cmd == 'e') {
			extern int show_ending, player_shield;
			player_shield = key;
			show_ending = 1;
		} else if (cmd == 'q') {
			exit(0);
		} else {
			port_test_command(cmd, key);
		}
	}
	return 0;
}
