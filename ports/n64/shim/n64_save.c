/*
 * n64_save.c - saved games in the cartridge's save memory, for the N64 port
 * of Meritous.
 *
 * The same program is built into two ROMs whose headers ask for different
 * save memory (see Makefile.n64): meritous.z64 for 128 KB of battery-backed
 * SRAM, which flash cartridges and emulators provide, and
 * meritous-flash.z64 for 128 KB of FlashRAM, the save memory of retail
 * cartridges such as Paper Mario's.  The program reads its own header to
 * know which it has.  Both sit on the cartridge bus's second domain, at
 * 0x08000000.
 *
 * The game's compact save format (src/savedelta.c) keeps a save to a few KB
 * in a new game and about 56 KB in an extreme one, so the save memory holds
 * two slots of 64 KB.  Each save goes in the slot that doesn't hold the
 * newest one, with its header written last, so a save interrupted by
 * switching off leaves the previous one; loading takes the newest slot
 * whose data matches its CRC.
 *
 *     0       "MRTS", sequence, length, CRC-32 of the data    16 bytes
 *     16      the save
 *
 * SRAM is read and written by DMA.  A cartridge with less SRAM repeats it
 * through the 128 KB, so at start-up four places are written and read back
 * to check that the whole 128 KB is there (sram_probe).
 *
 * Emulators that look a game up in a list of retail games (mupen64plus's
 * descendants, such as RetroArch's Mupen64Plus-Next and ParaLLEl-N64)
 * give a ROM whose header asks for SRAM the 32 KB retail games had.
 * With only 32 KB (meritous-compat.z64 asks for that), the slots are 16 KB
 * each; a save that doesn't fit one (late in a long game) takes the
 * whole 32 KB from slot 0's place, so while it's being written there's no
 * earlier save to fall back on.
 *
 * FlashRAM takes commands written to 0x08010000.  It is read by DMA in its
 * read mode, erased in sectors of 16 KB (bits go to 1) and written in pages
 * of 128 bytes (bits go to 0), each loaded into the chip's page buffer by DMA
 * first.  A save erases the slot's sectors that it needs, the first first
 * (which takes away the old header), writes its pages after the first, and
 * writes the first page, with the header, last.  At start-up the chip's
 * identifier is read (flash_probe).
 *
 * Without the save memory the ROM asks for, the game says it can't save.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#ifdef N64_LIBULTRA
#include "lu_dragon.h"       /* the libultra build (ports/n64/libultra) */
#else
#include <libdragon.h>
#endif
#include <zlib.h>

#include "SDL.h"
#include "port.h"
#include "n64.h"
#include "savedelta.h"

#define SAVE_ADDR  0x08000000u           /* SRAM, or FlashRAM's data and status */
#define FLASH_CMD  0x08010000u           /* FlashRAM's command register */
#define SLOT_SIZE  (64 * 1024)
#define SLOT32     (16 * 1024)          /* with 32 KB of SRAM */
#define HEAD_LEN   16
#define PROBE_LEN  16                   /* sram_probe */

#define FLASH_PAGE    128
#define FLASH_SECTOR  (16 * 1024)

#define PI_REG(off) (*(volatile uint32_t *)(0xA4600000u + (off)))

enum { MEM_NONE, MEM_SRAM, MEM_SRAM32, MEM_FLASH };
static int mem = -1;                    /* -1: not checked yet */
static int flash_halved;                /* the chip reads in 16-bit units */

/* Game functions used for messages */
void DrawRect(int x, int y, int w, int h, unsigned char c);
void draw_text(int x, int y, char *str, Uint8 tcol);
void VideoUpdate(void);

/* ------------------------------------------------------------------ */
/* DMA to and from the cartridge bus.  RAM buffers are 16-byte aligned
 * and lengths even; the cache is written back before a write and dropped
 * after a read. */

static void pi_read(uint32_t addr, void *buf, size_t len)
{
	data_cache_hit_writeback_invalidate(buf, len);
	dma_read_raw_async(buf, addr, len);
	dma_wait();
	data_cache_hit_invalidate(buf, len);
}

static void pi_write(uint32_t addr, const void *buf, size_t len)
{
	data_cache_hit_writeback(buf, len);
	dma_write_raw_async(buf, addr, len);
	dma_wait();
}

/* ------------------------------------------------------------------ */
/* SRAM */

/* How much SRAM is there, in KB (128, 32 or 0).  For 128 KB, the last 16
 * bytes of each 32 KB are kept, given different contents, read back and
 * put back.  A cartridge without SRAM reads back what the bus last
 * carried, and one with 32 KB shows the last write at all four places;
 * failing that, the first 32 KB is checked alone the same way. */
static int sram_probe(void)
{
	static uint8_t keep[4][PROBE_LEN] __attribute__((aligned(16)));
	static uint8_t probe[PROBE_LEN] __attribute__((aligned(16)));
	static uint8_t back[PROBE_LEN] __attribute__((aligned(16)));
	int i, j, ok = 1;

	/* The SRAM's timing, as games set it. */
	PI_REG(0x24) = 0x05;            /* latency */
	PI_REG(0x28) = 0x0C;            /* pulse width */
	PI_REG(0x2C) = 0x0D;            /* page size */
	PI_REG(0x30) = 0x02;            /* release */

	for (i = 0; i < 4; i++) pi_read(SAVE_ADDR + (i + 1) * 32768 - PROBE_LEN, keep[i], PROBE_LEN);
	for (i = 0; i < 4; i++) {
		for (j = 0; j < PROBE_LEN; j++) probe[j] = (uint8_t)(0xA5 ^ (i * 37) ^ (j * 11));
		pi_write(SAVE_ADDR + (i + 1) * 32768 - PROBE_LEN, probe, PROBE_LEN);
	}
	for (i = 0; i < 4; i++) {
		pi_read(SAVE_ADDR + (i + 1) * 32768 - PROBE_LEN, back, PROBE_LEN);
		for (j = 0; j < PROBE_LEN; j++)
			if (back[j] != (uint8_t)(0xA5 ^ (i * 37) ^ (j * 11))) ok = 0;
	}
	for (i = 0; i < 4; i++) pi_write(SAVE_ADDR + (i + 1) * 32768 - PROBE_LEN, keep[i], PROBE_LEN);
	if (ok) {
		fprintf(stderr, "save: 128 KB of SRAM\n");
		return 128;
	}
	ok = 1;
	pi_read(SAVE_ADDR + 32768 - PROBE_LEN, keep[0], PROBE_LEN);
	for (j = 0; j < PROBE_LEN; j++) probe[j] = (uint8_t)(0x5A ^ (j * 13));
	pi_write(SAVE_ADDR + 32768 - PROBE_LEN, probe, PROBE_LEN);
	pi_read(SAVE_ADDR + 32768 - PROBE_LEN, back, PROBE_LEN);
	for (j = 0; j < PROBE_LEN; j++)
		if (back[j] != (uint8_t)(0x5A ^ (j * 13))) ok = 0;
	pi_write(SAVE_ADDR + 32768 - PROBE_LEN, keep[0], PROBE_LEN);
	fprintf(stderr, "save: %s\n", ok ? "32 KB of SRAM (slots of 16 KB)" : "no SRAM on the cartridge");
	return ok ? 32 : 0;
}

/* ------------------------------------------------------------------ */
/* FlashRAM */

static void flash_cmd(uint32_t cmd)
{
	io_write(FLASH_CMD, cmd);
}

/* Clears the status register, as libultra does after each operation:
 * Mupen64Plus and its descendants set bit 0 (write busy) when the
 * identifier is read, and keep it until it's cleared. */
static void flash_clear_status(void)
{
	flash_cmd(0xD2000000);
	io_write(SAVE_ADDR, 0);
}

/* Starts the erase or page write that cmd sets up, and waits for its busy
 * bit in the status (2 for an erase, 1 for a write) to clear.  The chip
 * starts on cmd itself, and goes to its status mode; the older emulators
 * start on the 0xD2 that libultra sends after it, which the chip ignores
 * while it's busy.  The status's first read after a command can give an
 * old value, so the second half of a 32-bit read is used. */
static int flash_run(uint32_t cmd, uint32_t busy, uint32_t limit_ms)
{
	uint64_t start;
	int ok = 0;
	flash_cmd(cmd);
	flash_cmd(0xD2000000);
	start = get_ticks_ms();
	while (io_read(SAVE_ADDR) & busy)
		if (get_ticks_ms() - start > limit_ms) { ok = -1; break; }
	flash_clear_status();
	return ok;
}

/* Whether the cartridge has FlashRAM: in its identifier mode the chip
 * gives 0x11118001, then its maker's and its own code.  The first Macronix
 * chips (1997 and 1998) take addresses in 16-bit units in read mode. */
static int flash_probe(void)
{
	/* The identifier is 8 bytes, read alone: Mupen64Plus and its
	 * descendants answer only a read of exactly that.  (The buffer is a
	 * whole cache line.) */
	static uint8_t id[16] __attribute__((aligned(16)));
	unsigned maker, device;

	/* The FlashRAM's timing, as libultra sets it. */
	PI_REG(0x24) = 0x05;
	PI_REG(0x28) = 0x0C;
	PI_REG(0x2C) = 0x0F;
	PI_REG(0x30) = 0x02;

	flash_cmd(0xE1000000);
	data_cache_hit_writeback_invalidate(id, sizeof(id));
	dma_read_raw_async(id, SAVE_ADDR, 8);
	dma_wait();
	data_cache_hit_invalidate(id, sizeof(id));
	flash_clear_status();
	flash_cmd(0xF0000000);
	if (memcmp(id, "\x11\x11\x80\x01", 4) != 0) {
		fprintf(stderr, "save: no FlashRAM on the cartridge (%02x%02x%02x%02x)\n", id[0], id[1], id[2], id[3]);
		return 0;
	}
	maker = id[4] << 8 | id[5];
	device = id[6] << 8 | id[7];
	flash_halved = maker == 0x00C2 && (device == 0x0000 || device == 0x0001 || device == 0x001E);
	fprintf(stderr, "save: 128 KB of FlashRAM (maker %04x, chip %04x%s)\n", maker, device,
	        flash_halved ? ", read in 16-bit units" : "");
	return 1;
}

/* Reads, in pieces that don't cross 32 KB, where the chip's address
 * counter wraps. */
static void flash_read(uint32_t off, uint8_t *buf, size_t len)
{
	flash_cmd(0xF0000000);
	while (len > 0) {
		size_t n = 32768 - (off & 32767);
		if (n > len) n = len;
		pi_read(SAVE_ADDR + (flash_halved ? off >> 1 : off), buf, n);
		off += n; buf += n; len -= n;
	}
}

static int flash_erase(int sector)
{
	flash_cmd(0x4B000000 | (sector * (FLASH_SECTOR / FLASH_PAGE)));
	return flash_run(0x78000000, 2, 4000);
}

static int flash_program(int page, const uint8_t *data)
{
	flash_cmd(0xB4000000);
	pi_write(SAVE_ADDR, data, FLASH_PAGE);
	return flash_run(0xA5000000 | page, 1, 200);
}

/* ------------------------------------------------------------------ */
/* Either */

/* Whether the save memory the ROM's header asks for is there.  The
 * header's byte 0x3F holds the save type in its top 4 bits: 3 is SRAM of
 * 32 KB, 5 FlashRAM and 6 SRAM of 128 KB.  Where 128 KB was asked for and
 * only 32 KB is there, the 32 KB is used. */
static int mem_check(void)
{
	int type, kb;
	if (mem >= 0) return mem != MEM_NONE;
	dma_wait();
	type = (io_read(0x1000003C) >> 4) & 15;
	if (type == 6 || type == 3) {
		kb = sram_probe();
		mem = kb == 128 && type == 6 ? MEM_SRAM : kb ? MEM_SRAM32 : MEM_NONE;
	} else if (type == 5) mem = flash_probe() ? MEM_FLASH : MEM_NONE;
	else {
		fprintf(stderr, "save: the ROM's header asks for no save memory this port uses (type %d)\n", type);
		mem = MEM_NONE;
	}
	return mem != MEM_NONE;
}

/* Where slot i starts, and the most data it can hold: with 32 KB of SRAM,
 * slot 0 can also take the whole 32 KB. */
static uint32_t slot_at(int i) { return i * (mem == MEM_SRAM32 ? SLOT32 : SLOT_SIZE); }
static uint32_t slot_max(int i)
{
	if (mem == MEM_SRAM32) return (i == 0 ? 2 * SLOT32 : SLOT32) - HEAD_LEN;
	return SLOT_SIZE - HEAD_LEN;
}

static void mem_read(uint32_t off, uint8_t *buf, size_t len)
{
	if (mem == MEM_FLASH) flash_read(off, buf, len);
	else pi_read(SAVE_ADDR + off, buf, len);
}

/* Writes a slot: img holds the header and the data, len bytes in all,
 * with room to round it up to a FlashRAM page. */
static int mem_write_slot(int i, const uint8_t *img, size_t len)
{
	if (mem == MEM_FLASH) {
		int s, p, pages = (len + FLASH_PAGE - 1) / FLASH_PAGE;
		int sectors = (len + FLASH_SECTOR - 1) / FLASH_SECTOR;
		int first = i * (SLOT_SIZE / FLASH_PAGE);
		for (s = 0; s < sectors; s++)
			if (flash_erase(i * (SLOT_SIZE / FLASH_SECTOR) + s) < 0) {
				fprintf(stderr, "save: erasing timed out\n");
				return -1;
			}
		for (p = 1; p <= pages; p++)
			if (flash_program(first + p % pages, img + (p % pages) * FLASH_PAGE) < 0) {
				fprintf(stderr, "save: writing timed out\n");
				return -1;
			}
		flash_cmd(0xF0000000);
		return 0;
	}
	len = (len + 15) & ~15u;
	pi_write(SAVE_ADDR + slot_at(i) + HEAD_LEN, img + HEAD_LEN, len - HEAD_LEN);
	pi_write(SAVE_ADDR + slot_at(i), img, HEAD_LEN);
	return 0;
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
	mem_read(slot_at(i), head, HEAD_LEN);
	if (memcmp(head, "MRTS", 4) != 0) return NULL;
	s->seq = get32(head + 4);
	s->len = get32(head + 8);
	s->crc = get32(head + 12);
	if (s->len == 0 || s->len > slot_max(i)) return NULL;
	data = memalign(16, (s->len + 15) & ~15u);
	if (data == NULL) return NULL;
	mem_read(slot_at(i) + HEAD_LEN, data, (s->len + 15) & ~15u);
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
	return mem_check() ? NULL : "No save memory on this cartridge: the game can't be saved.";
}

int port_save_exists(const char *name)
{
	struct slot s[2];
	(void)name;
	if (!mem_check()) return 0;
	return newest(s, NULL) >= 0;
}

void *port_save_load(const char *name, size_t *len)
{
	struct slot s[2];
	uint8_t *data = NULL;
	int i;
	(void)name;
	if (!mem_check()) return NULL;
	i = newest(s, &data);
	if (i < 0) return NULL;
	fprintf(stderr, "save: loading slot %d (%lu bytes, number %lu)\n", i,
	        (unsigned long)s[i].len, (unsigned long)s[i].seq);
	*len = s[i].len;
	return data;
}

int port_save_store(const char *name, const void *data, size_t len)
{
	struct slot s[2];
	uint8_t *img;
	size_t room;
	uint32_t seq;
	int cur, to;
	char msg[64];
	(void)name;

	if (!mem_check()) {
		show_notice("No save memory on this cartridge:", "the game was not saved.");
		return -1;
	}
	if (len > slot_max(0)) {
		snprintf(msg, sizeof(msg), "(%lu KB; there's room for %lu KB.)", (unsigned long)(len + 1023) / 1024,
		         (unsigned long)(slot_max(0) + HEAD_LEN) / 1024);
		show_notice("The save is too big: the game was not saved.", msg);
		return -1;
	}
	room = (HEAD_LEN + len + FLASH_PAGE - 1) & ~(size_t)(FLASH_PAGE - 1);
	img = memalign(16, room);
	if (img == NULL) {
		show_notice("Out of memory:", "the game was not saved.");
		return -1;
	}
	memset(img, 0, room);
	memcpy(img + HEAD_LEN, data, len);

	cur = newest(s, NULL);
	to = cur == 0 ? 1 : 0;
	if (len > slot_max(to)) to = 0;     /* with 32 KB of SRAM, a save over 16 KB */
	seq = cur >= 0 ? s[cur].seq + 1 : 1;
	memcpy(img, "MRTS", 4);
	put32(img + 4, seq);
	put32(img + 8, (uint32_t)len);
	put32(img + 12, (uint32_t)crc32(0L, img + HEAD_LEN, len));
	if (mem_write_slot(to, img, HEAD_LEN + len) < 0) {
		free(img);
		show_notice("The save memory could not be written:", "the game was not saved.");
		return -1;
	}
	free(img);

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
	fprintf(stderr, "save: %lu bytes in slot %d (number %lu)\n", (unsigned long)len, to, (unsigned long)seq);
	return 0;
}
