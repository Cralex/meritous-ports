/*
 * gc_common.c - shared by the GameCube and Wii ports of Meritous: the
 * game's data built into the program, and timing.
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <gccore.h>
#include <ogc/lwp_watchdog.h>

#include "SDL.h"
#include "gc.h"

/* ------------------------------------------------------------------ */
/* The game's data, linked in by Makefile.gamecube or Makefile.wii (data_pak.s, made with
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
