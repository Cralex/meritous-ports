/*
 * dos_test.c - scripted input for testing the DOS port unattended.
 *
 * Set MERITOUS_SCRIPT to a text file; each line is
 *     <ms> d <key>      key down   (<key> is an SDL 1.2 key code, e.g. 13)
 *     <ms> u <key>      key up
 *     <ms> s            save the screen as SHOTnn.BMP (displayed palette)
 *     <ms> v            compare video memory with the frame, report to the log
 *     <ms> f            report the number of frames shown so far to the log
 *     <ms> q            exit the game
 * where <ms> is the time since start-up.  Lines must be in time order.
 * Without the variable this file does nothing.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pc.h>

#include "SDL.h"
#include "dos_internal.h"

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
int dos_test_poll(SDL_Event *e)
{
	if (!script_checked) {
		const char *name = getenv("MERITOUS_SCRIPT");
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
			dos_save_displayed(name);
		} else if (cmd == 'v') {
			fprintf(stderr, "video verify (%s): %ld bytes differ\n", dos_video_info(), dos_video_verify());
		} else if (cmd == 'f') {
			int i;
			fprintf(stderr, "frames: %lu at %lu ms; intervals:", dos_frames_shown, (unsigned long)SDL_GetTicks());
			for (i = 0; i < 64; i++) {
				if (dos_frame_hist[i]) fprintf(stderr, " %dms*%lu", i, dos_frame_hist[i]);
				dos_frame_hist[i] = 0;
			}
			fprintf(stderr, "\n");
		} else if (cmd == 'r') {
			int i, reg[0x19];
			uclock_t t0, t1;
			for (i = 0; i < 0x19; i++) { outportb(0x3D4, i); reg[i] = inportb(0x3D5); }
			while (inportb(0x3DA) & 8) ;
			while (!(inportb(0x3DA) & 8)) ;
			t0 = uclock();
			for (i = 0; i < 100; i++) {
				while (inportb(0x3DA) & 8) ;
				while (!(inportb(0x3DA) & 8)) ;
			}
			t1 = uclock();
			fprintf(stderr, "refresh %.2f Hz, misc %02X, crtc:", 100.0 * UCLOCKS_PER_SEC / (t1 - t0), inportb(0x3CC));
			for (i = 0; i < 0x19; i++) fprintf(stderr, " %02X", reg[i]);
			fprintf(stderr, "\n");
		} else if (cmd == 'q') {
			exit(0);
		}
	}
	return 0;
}
