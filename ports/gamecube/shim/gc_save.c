/*
 * gc_save.c - saved games on a memory card, for the GameCube port of
 * Meritous.
 *
 * The game's compact save format (src/savedelta.c) keeps a save small: a
 * few KB in a new game, up to about 56 KB in an extreme one, while a card
 * file is made of 8 KB blocks.  Card files can't change size once made, so
 * every save is written as a new file, under the other of two names, and
 * the old one is deleted only after the new one is complete.  An
 * interrupted save therefore leaves the previous one, and a save can grow
 * as the game goes on.  Loading takes the newer of the two if both are
 * there.
 *
 * Each file starts with the banner (a strip of the title logo) and icon
 * (the game's "mt") that the GameCube's memory card screen shows, and two
 * lines of description, then the save itself:
 *
 *     0      banner, 96x32 RGB5A3          6144 bytes
 *     6144   icon, 32x32 RGB5A3            2048
 *     8192   description, 2 x 32 chars       64
 *     8256   "MRTS", sequence, length, CRC-32 of the data   16
 *     8272   the save
 *
 * A save goes to the card that already holds one, else the first with
 * room; a save left on the other card is then removed.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <gccore.h>
#include <zlib.h>
#include <malloc.h>

#include "SDL.h"
#include "SDL_image.h"
#include "stb_image.h"
#include <math.h>
#include "port.h"
#include "gc.h"
#include "savedelta.h"

#define GAMECODE   "MRTS"
#define COMPANY    "MT"
#define BANNER_OFF 0
#define ICON_OFF   (BANNER_OFF + CARD_BANNER_W * CARD_BANNER_H * 2)
#define TEXT_OFF   (ICON_OFF + CARD_ICON_W * CARD_ICON_H * 2)
#define HEAD_OFF   (TEXT_OFF + 64)
#define DATA_OFF   (HEAD_OFF + 16)

static const char *const names[2] = { "Meritous save A", "Meritous save B" };

static u8 workarea[CARD_WORKAREA_SIZE] __attribute__((aligned(32)));
static int card_ready = 0;

/* Game functions used for messages */
void DrawRect(int x, int y, int w, int h, unsigned char c);
void draw_text(int x, int y, char *str, Uint8 tcol);
void VideoUpdate(void);

static void show_notice(const char *line1, const char *line2)
{
	DrawRect(140, 210, 360, 60, 80);
	DrawRect(142, 212, 356, 56, 20);
	draw_text(320 - (int)strlen(line1) * 4, 224, (char *)line1, 255);
	draw_text(320 - (int)strlen(line2) * 4, 244, (char *)line2, 200);
	VideoUpdate();
	SDL_Delay(3000);
}

static void get32(const u8 *p, u32 *v) { *v = (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void put32(u8 *p, u32 v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

/* Mounts a card: 1 if it can be used.  A card formatted for another
 * region's character set (CARD_ERROR_ENCODING) works for this. */
static int mount(int chn)
{
	s32 r;
	if (!card_ready) {
		CARD_Init(GAMECODE, COMPANY);
		card_ready = 1;
	}
	r = CARD_Mount(chn, workarea, NULL);
	if (gc_test_mode) fprintf(stderr, "card: slot %c mount %d\n", 'A' + chn, (int)r);
	if (r == CARD_ERROR_READY || r == CARD_ERROR_ENCODING) return 1;
	CARD_Unmount(chn);
	return 0;
}

/* A save on a mounted card: its sequence number and length, read from the
 * header, or 0 if there's none or it's damaged.  With data != NULL, also
 * reads and checks the save into a malloc'd buffer. */
static int read_save(int chn, const char *name, u32 *seq, u32 *len, void **data)
{
	card_file f;
	card_stat st;
	u8 *buf;
	u32 magic, crc;
	int ok = 0;

	s32 r = CARD_Open(chn, name, &f);
	if (r != CARD_ERROR_READY) return 0;
	if (CARD_GetStatus(chn, f.filenum, &st) != CARD_ERROR_READY || st.len < DATA_OFF
	    || (buf = memalign(32, st.len)) == NULL) {
		CARD_Close(&f);
		return 0;
	}
	if (CARD_Read(&f, buf, st.len, 0) == CARD_ERROR_READY) {
		get32(buf + HEAD_OFF, &magic);
		get32(buf + HEAD_OFF + 4, seq);
		get32(buf + HEAD_OFF + 8, len);
		get32(buf + HEAD_OFF + 12, &crc);
		if (magic == 0x4D525453 && *len <= st.len - DATA_OFF
		    && crc32(0, buf + DATA_OFF, *len) == crc) {
			ok = 1;
			if (data != NULL) {
				*data = malloc(*len ? *len : 1);
				if (*data == NULL) ok = 0;
				else memcpy(*data, buf + DATA_OFF, *len);
			}
		}
	}
	free(buf);
	CARD_Close(&f);
	return ok;
}

/* The newer of the two save files on a mounted card: its index in names[],
 * or -1. */
static int newest(int chn, u32 *seq_out)
{
	int i, best = -1;
	u32 seq, len, best_seq = 0;
	for (i = 0; i < 2; i++) {
		if (read_save(chn, names[i], &seq, &len, NULL) && (best < 0 || seq > best_seq)) {
			best = i;
			best_seq = seq;
		}
	}
	if (seq_out) *seq_out = best_seq;
	return best;
}

int port_save_exists(const char *name)
{
	int chn, found = 0;
	(void)name;
	for (chn = 0; chn < 2 && !found; chn++) {
		if (!mount(chn)) continue;
		found = newest(chn, NULL) >= 0;
		CARD_Unmount(chn);
	}
	return found;
}

void *port_save_load(const char *name, size_t *len)
{
	int chn, which;
	u32 seq, n;
	void *data = NULL;
	(void)name;

	for (chn = 0; chn < 2 && data == NULL; chn++) {
		if (!mount(chn)) continue;
		which = newest(chn, NULL);
		if (which >= 0 && read_save(chn, names[which], &seq, &n, &data)) *len = n;
		CARD_Unmount(chn);
	}
	if (data == NULL) fprintf(stderr, "Could not read the saved game from the memory card.\n");
	return data;
}

/* ------------------------------------------------------------------ */
/* The banner and icon, in RGB5A3: 16-bit pixels in 4x4 tiles, each pixel
 * either 1 RRRRR GGGGG BBBBB (opaque) or 0 AAA RRRR GGGG BBBB. */

static u16 rgb5a3(int r, int g, int b, int opaque)
{
	if (opaque) return 0x8000 | (r >> 3) << 10 | (g >> 3) << 5 | (b >> 3);
	return 0;
}

/* rgb: w x h pixels as R, G, B, A (0 or 255). */
static void tile_rgb5a3(u8 *out, const u8 *rgba, int w, int h)
{
	int tx, ty, x, y, n = 0;
	for (ty = 0; ty < h; ty += 4)
		for (tx = 0; tx < w; tx += 4)
			for (y = ty; y < ty + 4; y++)
				for (x = tx; x < tx + 4; x++, n += 2) {
					const u8 *p = rgba + (y * w + x) * 4;
					u16 v = rgb5a3(p[0], p[1], p[2], p[3] != 0);
					out[n] = v >> 8;
					out[n + 1] = v;
				}
}

/* The icon: dat/i/icon.png (decoded in colour; IMG_Load gives the game
 * greyscale) with its mask, dat/d/iconmask.dat. */
static void make_icon(u8 *out)
{
	u8 rgba[32 * 32 * 4];
	size_t png_size = 0, mask_size = 0;
	const u8 *png = gc_data_find("dat/i/icon.png", &png_size);
	const u8 *mask = gc_data_find("dat/d/iconmask.dat", &mask_size);
	int w = 0, h = 0, comp, x, y;
	u8 *rgb = png ? stbi_load_from_memory(png, (int)png_size, &w, &h, &comp, 3) : NULL;

	memset(rgba, 0, sizeof(rgba));
	if (rgb != NULL && w == 32 && h == 32) {
		for (y = 0; y < 32; y++)
			for (x = 0; x < 32; x++) {
				u8 *p = rgba + (y * 32 + x) * 4;
				memcpy(p, rgb + (y * 32 + x) * 3, 3);
				p[3] = (mask == NULL || mask_size < 128 || (mask[y * 4 + x / 8] >> (7 - x % 8)) & 1) ? 255 : 0;
			}
	}
	free(rgb);
	tile_rgb5a3(out, rgba, 32, 32);
}

/* The banner: the title logo (the top 216 lines of the greyscale
 * title.png), scaled down to 96x32 by averaging and coloured as on the
 * title screen (SetTitlePalette2 in levelblit.c, once it has settled). */
static void make_banner(u8 *out)
{
	u8 rgba[96 * 32 * 4];
	SDL_Surface *s = IMG_Load("dat/i/title.png");
	int x, y;

	memset(rgba, 0, sizeof(rgba));
	if (s != NULL && s->w >= 640 && s->h >= 216) {
		for (y = 0; y < 32; y++)
			for (x = 0; x < 96; x++) {
				int x0 = x * 640 / 96, x1 = (x + 1) * 640 / 96;
				int y0 = y * 216 / 32, y1 = (y + 1) * 216 / 32;
				int sx, sy, sum = 0, n = 0;
				float ip;
				u8 *p = rgba + (y * 96 + x) * 4;
				for (sy = y0; sy < y1; sy++)
					for (sx = x0; sx < x1; sx++, n++)
						sum += ((u8 *)s->pixels)[sy * s->pitch + sx];
				ip = (float)(sum / n) / 255.0f;
				p[0] = (u8)((cosf(ip * (float)M_PI / 2 + (float)M_PI) + 1) * 255);
				p[1] = (u8)((sinf(ip * (float)M_PI / 2) * 255 + sum / n) / 2);
				p[2] = (u8)(sinf(ip * (float)M_PI / 2) * 255);
				p[3] = 255;
			}
	}
	if (s != NULL) SDL_FreeSurface(s);
	tile_rgb5a3(out, rgba, 96, 32);
}

/* ------------------------------------------------------------------ */
/* Writing */

/* Writes one sector at a time: a single CARD_Write of several sectors
 * wrote only the first (tested in Dolphin). */
static s32 write_file(int chn, const char *name, u8 *buf, u32 size, u32 sector)
{
	card_file f;
	card_stat st;
	u32 off;
	s32 r = CARD_Create(chn, name, size, &f);
	if (r != CARD_ERROR_READY) return r;
	for (off = 0; off < size && r == CARD_ERROR_READY; off += sector)
		r = CARD_Write(&f, buf + off, sector, off);
	if (r == CARD_ERROR_READY && CARD_GetStatus(chn, f.filenum, &st) == CARD_ERROR_READY) {
		CARD_SetBannerFmt(&st, CARD_BANNER_RGB);
		CARD_SetIconAddr(&st, BANNER_OFF);
		CARD_SetIconFmt(&st, 0, CARD_ICON_RGB);
		/* (libogc's CARD_SetIconSpeed reads the wrong field) */
		st.icon_speed = (st.icon_speed & ~CARD_SPEED_MASK) | CARD_SPEED_SLOW;
		CARD_SetCommentAddr(&st, TEXT_OFF);
		r = CARD_SetStatus(chn, f.filenum, &st);
	}
	CARD_Close(&f);
	if (r != CARD_ERROR_READY) CARD_Delete(chn, name);
	return r;
}

/* For the title screen: whether either slot holds a memory card, and
 * whether that has changed since the last call.  CARD_ProbeEx asks the
 * slot without mounting the card, so it's quick.  For a moment after a
 * card goes in, it's busy (being identified, and can't be mounted yet):
 * the slot then counts as it was, and the change shows once it's ready. */
const char *port_save_warning(int *changed)
{
	static int last = -1;
	int chn, slots = 0;
	s32 r;
	if (!card_ready) {
		CARD_Init(GAMECODE, COMPANY);
		card_ready = 1;
	}
	for (chn = 0; chn < 2; chn++) {
		r = CARD_ProbeEx(chn, NULL, NULL);
		if (r == CARD_ERROR_READY || (r == CARD_ERROR_BUSY && last >= 0 && (last & 1 << chn)))
			slots |= 1 << chn;
	}
	*changed = last >= 0 && slots != last;
	last = slots;
	return slots ? NULL : "No memory card: the game can't be saved.";
}

int port_save_store(const char *name, const void *data, size_t len)
{
	u32 sector = 8192, size, seq = 0, old_seq;
	u16 free_blocks;
	u8 *buf;
	int chn, target = -1, target_has = 0, old = -1, ret = -1;
	int slot_ok[2] = { 0, 0 }, has[2] = { 0, 0 };
	char msg[64];
	(void)name;

	/* Find the card with the save, else the first with room for it. */
	for (chn = 0; chn < 2; chn++) {
		if (!mount(chn)) continue;
		slot_ok[chn] = 1;
		CARD_GetSectorSize(chn, &sector);
		size = (DATA_OFF + len + sector - 1) / sector * sector;
		has[chn] = newest(chn, &old_seq) >= 0;
		if (has[chn] && old_seq >= seq) seq = old_seq + 1;
		if (CARD_GetFreeBlocks(chn, &free_blocks) == CARD_ERROR_READY
		    && (u32)free_blocks * sector >= size
		    && (target < 0 || (has[chn] && !target_has))) {
			target = chn;
			target_has = has[chn];
		}
		CARD_Unmount(chn);
	}

	if (target < 0) {
		if (!slot_ok[0] && !slot_ok[1])
			show_notice("No memory card: the game was not saved.", "Put a card in slot A or B and save again.");
		else {
			snprintf(msg, sizeof(msg), "Saving needs %lu free blocks on a card.",
			         (unsigned long)((DATA_OFF + len + sector - 1) / sector));
			show_notice("Not enough room: the game was not saved.", msg);
		}
		return -1;
	}

	if (!mount(target)) {
		show_notice("The memory card could not be read:", "the game was not saved.");
		return -1;
	}
	CARD_GetSectorSize(target, &sector);
	size = (DATA_OFF + len + sector - 1) / sector * sector;
	buf = memalign(32, size);
	if (buf == NULL) {
		CARD_Unmount(target);
		show_notice("Out of memory:", "the game was not saved.");
		return -1;
	}
	memset(buf, 0, size);
	make_banner(buf + BANNER_OFF);
	make_icon(buf + ICON_OFF);
	strcpy((char *)buf + TEXT_OFF, "Meritous");
	strcpy((char *)buf + TEXT_OFF + 32, "Saved game");
	put32(buf + HEAD_OFF, 0x4D525453);       /* "MRTS" */
	put32(buf + HEAD_OFF + 4, seq);
	put32(buf + HEAD_OFF + 8, len);
	put32(buf + HEAD_OFF + 12, crc32(0, data, len));
	memcpy(buf + DATA_OFF, data, len);

	/* Write under the name the current save isn't using, then delete the
	 * old one. */
	old = newest(target, NULL);
	{
		const char *new_name = names[old == 0 ? 1 : 0];
		s32 r;
		CARD_Delete(target, new_name);         /* a damaged or older leftover */
		r = write_file(target, new_name, buf, size, sector);
		if (r == CARD_ERROR_READY) {
			if (old >= 0) CARD_Delete(target, names[old]);
			fprintf(stderr, "saved %lu bytes (%lu blocks) to the card in slot %c\n",
			        (unsigned long)len, (unsigned long)(size / sector), 'A' + target);
			ret = 0;
		} else if (r == CARD_ERROR_INSSPACE || r == CARD_ERROR_NOENT) {
			snprintf(msg, sizeof(msg), "Saving needs %lu free blocks on a card.",
			         (unsigned long)(size / sector));
			show_notice("Not enough room: the game was not saved.", msg);
		} else {
			snprintf(msg, sizeof(msg), "the game was not saved (error %d).", (int)r);
			show_notice("The memory card could not be written:", msg);
		}
	}
	free(buf);
	CARD_Unmount(target);

	/* A save on the other card would be found first by Continue. */
	if (ret == 0 && has[!target] && mount(!target)) {
		fprintf(stderr, "removing the older save from slot %c\n", 'A' + !target);
		CARD_Delete(!target, names[0]);
		CARD_Delete(!target, names[1]);
		CARD_Unmount(!target);
	}
	return ret;
}
