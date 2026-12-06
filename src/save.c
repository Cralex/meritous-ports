//
//   save.c
//
//   Copyright 2007, 2008 Lancer-X/ASCEAI
//
//   This file is part of Meritous.
//
//   Meritous is free software: you can redistribute it and/or modify
//   it under the terms of the GNU General Public License as published by
//   the Free Software Foundation, either version 3 of the License, or
//   (at your option) any later version.
//
//   Meritous is distributed in the hope that it will be useful,
//   but WITHOUT ANY WARRANTY; without even the implied warranty of
//   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//   GNU General Public License for more details.
//
//   You should have received a copy of the GNU General Public License
//   along with Meritous.  If not, see <http://www.gnu.org/licenses/>.
//

#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <SDL.h>
#include <SDL_image.h>
#include <zlib.h>
#ifdef MERITOUS_PAUSE_MUSIC
#include <SDL_mixer.h>
#endif

#include "levelblit.h"
#include "mapgen.h"
#include "demon.h"
#include "tiles.h"
#include "savedelta.h"

gzFile Filefp;

#ifndef MERITOUS_COMPACT_SAVE
/* A save being loaded, read whole into memory (see ReadWholeSave). */
static unsigned char *load_buf = NULL;
static size_t load_len = 0, load_pos = 0;
#endif
int game_load = 0;

unsigned char lchar;
int fpos = 0;

void FWChar(unsigned char i)
{
	unsigned char c;
#ifdef MERITOUS_COMPACT_SAVE
	/* Compact saves work on the plain bytes (savedelta.c). */
	sd_putc(i);
	return;
#endif
	c = i;
	c ^= 0x55;
	c ^= fpos & 0xFF;
	lchar = c;
	fpos++;
	gzputc(Filefp, c);
}

unsigned char FRChar()
{
	unsigned char c;
#ifdef MERITOUS_COMPACT_SAVE
	return (unsigned char)sd_getc();
#else
	c = load_pos < load_len ? load_buf[load_pos++] : 0xFF;
	c ^= 0x55;
	c ^= fpos & 0xFF;

	lchar = c;
	fpos++;
	return c;
#endif
}

void FWInt(int val)
{
	int i, s;
	i = abs(val);
	s = (val >= 0) ? 0 : 1;

	FWChar((i & 0xFF) >> 0);
	FWChar((i & 0xFF00) >> 8);
	FWChar((i & 0xFF0000) >> 16);
	FWChar((i & 0xFF000000) >> 24);

	FWChar(s);
}

void FWFloat(float i)
{
	int num;
	int frac;

	num = (int)(floorf(i));
	FWInt(num);
	frac = (int)((i - (float)num)*2147483647.0);

	FWInt(frac);
}

int FRInt()
{
	int val;
	int i, s;

	i = FRChar();
	i |= FRChar() << 8;
	i |= FRChar() << 16;
	i |= FRChar() << 24;
	s = FRChar();
	val = i * (s?-1:1);

	return val;
}

float FRFloat()
{
	float i;
	int num;
	int frac;

	double f_frac;

	num = FRInt();
	frac = FRInt();

	f_frac = (double)frac / 2147483647.0;

	i = (float)num + (float)f_frac;
	return i;
}

void SaveGame(char *filename)
{
	lchar = 0x7c;
	fpos = 0;

#ifdef MERITOUS_COMPACT_SAVE
	sd_open_write();
#else
	Filefp = gzopen(filename, "wb9");
#endif
	FWChar(0x7C);
	WriteMapData();
	WriteCreatureData();
	WritePlayerData();

#ifdef MERITOUS_COMPACT_SAVE
	sd_close_write(filename);
#else
	gzclose(Filefp);
#endif
}

#ifndef MERITOUS_COMPACT_SAVE
/* Reads a gzip save whole into memory (about 2 MB), so that zlib checks
 * its length and CRC before the game uses any of it: 1 if it's whole.  It
 * is read from the card or disk only once. */
static int ReadWholeSave(char *filename)
{
	size_t cap = 2 << 20;
	int n = 0, err = Z_OK;
	gzFile f = gzopen(filename, "rb");

	if (f == NULL) return 0;
	load_buf = malloc(cap);
	load_len = load_pos = 0;
	while (load_buf != NULL && (n = gzread(f, load_buf + load_len, (unsigned)(cap - load_len))) > 0) {
		load_len += n;
		if (load_len == cap) {
			unsigned char *b = realloc(load_buf, cap += 1 << 20);
			if (b == NULL) free(load_buf);
			load_buf = b;
		}
	}
	gzerror(f, &err);
	gzclose(f);
	if (load_buf == NULL || n != 0 || err != Z_OK) {
		free(load_buf);
		load_buf = NULL;
		load_len = 0;
		return 0;
	}
	return 1;
}
#endif

void CloseFile();

/* Opens a saved game: 0 if it can be loaded, else -1 (with nothing
 * loaded, and a reason in the log).  The whole save is checked first, so
 * a damaged one is refused before the game builds anything from it. */
int LoadGame(char *filename)
{
	unsigned char parity;
	fpos = 0;
	lchar = 0x7c;

#ifdef MERITOUS_COMPACT_SAVE
	/* Regenerates the saved game's dungeon first (savedelta.c). */
	if (sd_open_read(filename) != 0) {
		fprintf(stderr, "Could not load %s\n", filename);
		return -1;
	}
#else
	if (!ReadWholeSave(filename)) {
		fprintf(stderr, "Could not load %s: it's missing or damaged\n", filename);
		return -1;
	}
#endif
	parity = FRChar();
	if (parity != 0x7C) {
		fprintf(stderr, "Parity byte in error (%x != 0x7C)\n", parity);
		CloseFile();
		return -1;
	}
	game_load = 1;
	return 0;
}

void CloseFile()
{
#ifdef MERITOUS_COMPACT_SAVE
	sd_close_read();
#else
	free(load_buf);
	load_buf = NULL;
	load_len = load_pos = 0;
#endif
}

void DoSaveGame()
{
#ifdef MERITOUS_PAUSE_MUSIC
	/* Mixing the music would take a quarter of a slow CPU's time. */
	Mix_PauseMusic();
#endif
	SavingScreen(0, 0.0);
	SaveGame("SaveFile.sav");
#ifdef MERITOUS_PAUSE_MUSIC
	Mix_ResumeMusic();
#endif
}

int IsSaveFile()
{
	FILE *fp;
#ifdef MERITOUS_COMPACT_SAVE
	return sd_exists("SaveFile.sav");
#endif
	if ((fp = fopen("SaveFile.sav", "rb")) != NULL) {
		fclose(fp);
		return 1;
	}
	return 0;
}

