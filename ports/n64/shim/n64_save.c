/*
 * n64_save.c - saved games in the cartridge's SRAM, for the N64 port of
 * Meritous.
 *
 * The ROM asks for 128 KB of battery-backed SRAM (its header says so; see
 * Makefile.n64), which flash cartridges and emulators provide.  The game's
 * compact save format (src/savedelta.c) keeps a save to a few KB in a new
 * game and about 56 KB in an extreme one, so the SRAM holds two slots of
 * 64 KB.  Each save goes in the slot that doesn't hold the newest one, its
 * data first and its header last, so a save interrupted by switching off
 * leaves the previous one; loading takes the newest slot whose data
 * matches its CRC.
 *
 *     0       "MRTS", sequence, length, CRC-32 of the data    16 bytes
 *     16      the save
 *
 * SRAM is on the cartridge bus's second domain, at 0x08000000, read and
 * written by DMA.  A cartridge with less SRAM repeats it through the 128
 * KB, so at start-up three places are written and read back to check that
 * the whole 128 KB is there (sram_check); without it the game says it
 * can't save.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#include <libdragon.h>
#include <zlib.h>

#include "SDL.h"
#include "port.h"
#include "n64.h"
#include "savedelta.h"

#define SRAM_ADDR  0x08000000u
#define SRAM_SIZE  (128 * 1024)
#define SLOT_SIZE  (64 * 1024)
#define HEAD_LEN   16
#define PROBE_LEN  16                   /* sram_check */
#define DATA_MAX   (SLOT_SIZE - HEAD_LEN)

#define PI_REG(off) (*(volatile uint32_t *)(0xA4600000u + (off)))

static int sram_state = -1;             /* -1: not checked; 0: absent; 1: there */

/* Game functions used for messages */
void DrawRect(int x, int y, int w, int h, unsigned char c);
void draw_text(int x, int y, char *str, Uint8 tcol);
void VideoUpdate(void);

/* ------------------------------------------------------------------ */
/* SRAM by DMA.  RAM buffers are 16-byte aligned and lengths even; the
 * cache is written back before a write and dropped after a read. */

static void sram_read(uint32_t off, void *buf, size_t len)
{
	data_cache_hit_writeback_invalidate(buf, len);
	dma_read_raw_async(buf, SRAM_ADDR + off, len);
	dma_wait();
	data_cache_hit_invalidate(buf, len);
}

static void sram_write(uint32_t off, const void *buf, size_t len)
{
	data_cache_hit_writeback(buf, len);
	dma_write_raw_async(buf, SRAM_ADDR + off, len);
	dma_wait();
}

/* Whether the whole 128 KB of SRAM is there: the last 16 bytes of each
 * 32 KB are kept, given different contents, read back and put back.  A
 * cartridge without SRAM reads back what the bus last carried, and one
 * with 32 KB shows the last write at all four places. */
static int sram_check(void)
{
	static uint8_t keep[4][PROBE_LEN] __attribute__((aligned(16)));
	static uint8_t probe[PROBE_LEN] __attribute__((aligned(16)));
	static uint8_t back[PROBE_LEN] __attribute__((aligned(16)));
	int i, j, ok = 1;

	if (sram_state >= 0) return sram_state;
	dma_wait();
	/* The SRAM's timing, as games set it. */
	PI_REG(0x24) = 0x05;            /* latency */
	PI_REG(0x28) = 0x0C;            /* pulse width */
	PI_REG(0x2C) = 0x0D;            /* page size */
	PI_REG(0x30) = 0x02;            /* release */

	for (i = 0; i < 4; i++) sram_read((i + 1) * 32768 - PROBE_LEN, keep[i], PROBE_LEN);
	for (i = 0; i < 4; i++) {
		for (j = 0; j < PROBE_LEN; j++) probe[j] = (uint8_t)(0xA5 ^ (i * 37) ^ (j * 11));
		sram_write((i + 1) * 32768 - PROBE_LEN, probe, PROBE_LEN);
	}
	for (i = 0; i < 4; i++) {
		sram_read((i + 1) * 32768 - PROBE_LEN, back, PROBE_LEN);
		for (j = 0; j < PROBE_LEN; j++)
			if (back[j] != (uint8_t)(0xA5 ^ (i * 37) ^ (j * 11))) ok = 0;
	}
	for (i = 0; i < 4; i++) sram_write((i + 1) * 32768 - PROBE_LEN, keep[i], PROBE_LEN);
	sram_state = ok;
	fprintf(stderr, "save: %s\n", ok ? "128 KB of SRAM" : "no 128 KB SRAM on the cartridge");
	return ok;
}

/* ------------------------------------------------------------------ */
/* Slots */

struct slot { uint32_t seq, len, crc; int valid; };

static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static void put32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

/* Reads slot i's header and, if it looks right, its data, which is
 * returned (malloc'd) if it matches the CRC. */
static uint8_t *read_slot(int i, struct slot *s)
{
	static uint8_t head[HEAD_LEN] __attribute__((aligned(16)));
	uint8_t *data;

	s->valid = 0;
	sram_read(i * SLOT_SIZE, head, HEAD_LEN);
	if (memcmp(head, "MRTS", 4) != 0) return NULL;
	s->seq = get32(head + 4);
	s->len = get32(head + 8);
	s->crc = get32(head + 12);
	if (s->len == 0 || s->len > DATA_MAX) return NULL;
	data = memalign(16, (s->len + 15) & ~15u);
	if (data == NULL) return NULL;
	sram_read(i * SLOT_SIZE + HEAD_LEN, data, (s->len + 15) & ~15u);
	if (crc32(0L, data, s->len) != s->crc) {
		fprintf(stderr, "save: slot %d is damaged\n", i);
		free(data);
		return NULL;
	}
	s->valid = 1;
	return data;
}

/* The newest valid slot (-1 if none), and its data if data isn't NULL. */
static int newest(struct slot s[2], uint8_t **data)
{
	uint8_t *d[2];
	int i, best = -1;
	for (i = 0; i < 2; i++) d[i] = read_slot(i, &s[i]);
	for (i = 0; i < 2; i++)
		if (s[i].valid && (best < 0 || (int32_t)(s[i].seq - s[best].seq) > 0)) best = i;
	for (i = 0; i < 2; i++) {
		if (data != NULL && i == best) *data = d[i];
		else free(d[i]);
	}
	return best;
}

/* ------------------------------------------------------------------ */
/* For the game */

static void show_notice(const char *line1, const char *line2)
{
	SDL_Event e;
	int i, w1 = (int)strlen(line1), w2 = (int)strlen(line2), w = (w1 > w2 ? w1 : w2) * 8 + 24;
	DrawRect(320 - w / 2 - 2, 208, w + 4, 64, 80);
	DrawRect(320 - w / 2, 210, w, 60, 20);
	draw_text(320 - w1 * 4, 224, (char *)line1, 255);
	draw_text(320 - w2 * 4, 244, (char *)line2, 200);
	VideoUpdate();
	for (i = 0; i < 60; i++) {
		SDL_Delay(50);
		while (SDL_PollEvent(&e)) { }
	}
}

/* For the title screen (MERITOUS_SAVE_WARNING). */
const char *port_save_warning(int *changed)
{
	*changed = 0;
	return sram_check() ? NULL : "No save memory on this cartridge: the game can't be saved.";
}

int port_save_exists(const char *name)
{
	struct slot s[2];
	(void)name;
	if (!sram_check()) return 0;
	return newest(s, NULL) >= 0;
}

void *port_save_load(const char *name, size_t *len)
{
	struct slot s[2];
	uint8_t *data = NULL;
	int i;
	(void)name;
	if (!sram_check()) return NULL;
	i = newest(s, &data);
	if (i < 0) return NULL;
	fprintf(stderr, "save: loading slot %d (%lu bytes, number %lu)\n", i,
	        (unsigned long)s[i].len, (unsigned long)s[i].seq);
	*len = s[i].len;
	return data;
}

int port_save_store(const char *name, const void *data, size_t len)
{
	static uint8_t head[HEAD_LEN] __attribute__((aligned(16)));
	struct slot s[2];
	uint8_t *buf;
	int cur, to;
	char msg[64];
	(void)name;

	if (!sram_check()) {
		show_notice("No save memory on this cartridge:", "the game was not saved.");
		return -1;
	}
	if (len > DATA_MAX) {
		snprintf(msg, sizeof(msg), "(%lu KB; there's room for %d KB.)", (unsigned long)(len + 1023) / 1024, DATA_MAX / 1024);
		show_notice("The save is too big: the game was not saved.", msg);
		return -1;
	}
	buf = memalign(16, (len + 15) & ~15u);
	if (buf == NULL) {
		show_notice("Out of memory:", "the game was not saved.");
		return -1;
	}
	memset(buf, 0, (len + 15) & ~15u);
	memcpy(buf, data, len);

	cur = newest(s, NULL);
	to = cur == 0 ? 1 : 0;
	sram_write(to * SLOT_SIZE + HEAD_LEN, buf, (len + 15) & ~15u);
	memcpy(head, "MRTS", 4);
	put32(head + 4, cur >= 0 ? s[cur].seq + 1 : 1);
	put32(head + 8, (uint32_t)len);
	put32(head + 12, (uint32_t)crc32(0L, buf, len));
	sram_write(to * SLOT_SIZE, head, HEAD_LEN);
	free(buf);

	/* Read it back, as a check. */
	{
		struct slot t;
		uint8_t *back = read_slot(to, &t);
		free(back);
		if (back == NULL) {
			show_notice("The save memory could not be written:", "the game was not saved.");
			return -1;
		}
	}
	fprintf(stderr, "save: %lu bytes in slot %d (number %lu)\n", (unsigned long)len, to,
	        (unsigned long)(cur >= 0 ? s[cur].seq + 1 : 1));
	return 0;
}
