/*
 * dc_save.c - saved games on a VMU, for the Dreamcast port of Meritous.
 *
 * The game's compact save format (src/savedelta.c) keeps a save within a
 * VMU's 200 blocks.  It goes in a file called MERITOUS.SAV with the
 * standard header (title, description and the game's "mt" icon), so the
 * Dreamcast's memory card manager can show, copy and delete it.  A save
 * goes to the VMU that already holds one, or else the first with room.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <kos.h>
#include <dc/maple.h>
#include <dc/vmufs.h>
#include <dc/vmu_pkg.h>

#include "SDL.h"
#include "port.h"
#include "dc.h"
#include "savedelta.h"
#include "stb_image.h"

#define VMU_FILE "MERITOUS.SAV"
#define VMU_BLOCK 512

/* Game functions used for the "could not save" message */
void DrawRect(int x, int y, int w, int h, unsigned char c);
void draw_text(int x, int y, char *str, Uint8 tcol);
void VideoUpdate(void);

static int has_file(maple_device_t *dev, int *blocks)
{
	vmu_dir_t *dir = NULL;
	int n = 0, i, found = 0;

	if (vmufs_readdir(dev, &dir, &n) < 0 || dir == NULL) return 0;
	for (i = 0; i < n; i++) {
		if (dir[i].filetype != 0 && strncmp(dir[i].filename, VMU_FILE, 12) == 0) {
			found = 1;
			if (blocks) *blocks = dir[i].filesize;
			break;
		}
	}
	free(dir);
	return found;
}

static maple_device_t *find_save(void)
{
	int n;
	maple_device_t *dev;
	for (n = 0; (dev = maple_enum_type(n, MAPLE_FUNC_MEMCARD)) != NULL; n++) {
		if (has_file(dev, NULL)) return dev;
	}
	return NULL;
}

int port_save_exists(const char *name)
{
	(void)name;
	return find_save() != NULL;
}

void *port_save_load(const char *name, size_t *len)
{
	maple_device_t *dev = find_save();
	void *raw = NULL;
	int size = 0;
	vmu_pkg_t pkg;
	void *data = NULL;
	(void)name;

	if (dev == NULL) return NULL;
	if (vmufs_read(dev, VMU_FILE, &raw, &size) < 0 || raw == NULL) {
		fprintf(stderr, "Could not read the saved game from the VMU.\n");
		return NULL;
	}
	if (vmu_pkg_parse(raw, size, &pkg) == 0 && pkg.data_len > 0) {
		data = malloc(pkg.data_len);
		if (data != NULL) {
			memcpy(data, pkg.data, pkg.data_len);
			*len = pkg.data_len;
		}
	} else {
		fprintf(stderr, "The saved game on the VMU is damaged.\n");
	}
	free(raw);
	return data;
}

/* The game's 32x32 window icon, in 16 shades between its darkest and its
 * lightest colour. */
static void make_icon(vmu_pkg_t *pkg, uint8_t *icon)
{
	int w, h, comp, i;
	unsigned char *rgb = stbi_load("dat/i/icon.png", &w, &h, &comp, 3);
	int lo = 255 * 3, hi = 0, lo_i = 0, hi_i = 0;

	memset(icon, 0, 512);
	if (rgb == NULL || w != 32 || h != 32) {
		for (i = 0; i < 16; i++) pkg->icon_pal[i] = 0xF000 | (i << 8) | (i << 4) | i;
		stbi_image_free(rgb);
		return;
	}
	for (i = 0; i < 32 * 32; i++) {
		int l = rgb[i * 3] + rgb[i * 3 + 1] + rgb[i * 3 + 2];
		if (l < lo) { lo = l; lo_i = i; }
		if (l > hi) { hi = l; hi_i = i; }
	}
	for (i = 0; i < 16; i++) {
		int r = rgb[lo_i * 3] + (rgb[hi_i * 3] - rgb[lo_i * 3]) * i / 15;
		int g = rgb[lo_i * 3 + 1] + (rgb[hi_i * 3 + 1] - rgb[lo_i * 3 + 1]) * i / 15;
		int b = rgb[lo_i * 3 + 2] + (rgb[hi_i * 3 + 2] - rgb[lo_i * 3 + 2]) * i / 15;
		pkg->icon_pal[i] = 0xF000 | ((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4);
	}
	for (i = 0; i < 32 * 32; i++) {
		int l = rgb[i * 3] + rgb[i * 3 + 1] + rgb[i * 3 + 2];
		int v = hi > lo ? (l - lo) * 15 / (hi - lo) : 0;
		/* two pixels per byte, the left one in the high nibble */
		icon[i / 2] |= (i & 1) ? v : v << 4;
	}
	stbi_image_free(rgb);
}

static void show_notice(const char *line1, const char *line2)
{
	DrawRect(140, 210, 360, 60, 80);
	DrawRect(142, 212, 356, 56, 20);
	draw_text(320 - (int)strlen(line1) * 4, 224, (char *)line1, 255);
	draw_text(320 - (int)strlen(line2) * 4, 244, (char *)line2, 200);
	VideoUpdate();
	SDL_Delay(3000);
}

/* For the title screen: whether a VMU is attached, and whether the VMUs
 * have changed (from the maple bus's list of devices, which KallistiOS
 * keeps up to date). */
const char *port_save_warning(int *changed)
{
	static long last = -1;
	long vmus = 0;
	maple_device_t *dev;
	int n;
	for (n = 0; (dev = maple_enum_type(n, MAPLE_FUNC_MEMCARD)) != NULL; n++)
		vmus |= 1L << (dev->port * 6 + dev->unit);
	*changed = last >= 0 && vmus != last;
	last = vmus;
	return vmus ? NULL : "No VMU: the game can't be saved.";
}

int port_save_store(const char *name, const void *data, size_t len)
{
	vmu_pkg_t pkg;
	uint8_t icon[512];
	uint8_t *file = NULL;
	int file_size = 0, n, ret = -1;
	maple_device_t *dev, *target = NULL;
	char msg[64];
	(void)name;

	memset(&pkg, 0, sizeof(pkg));
	strcpy(pkg.desc_short, "Meritous");
	strcpy(pkg.desc_long, "Meritous saved game");
	strcpy(pkg.app_id, "Meritous");
	pkg.icon_cnt = 1;
	pkg.icon_anim_speed = 0;
	pkg.eyecatch_type = VMUPKG_EC_NONE;
	pkg.data_len = len;
	pkg.data = data;
	make_icon(&pkg, icon);
	pkg.icon_data = icon;
	if (vmu_pkg_build(&pkg, &file, &file_size) < 0) return -1;

	/* The VMU with the old save (its blocks get reused), else the first
	 * one with room. */
	for (n = 0; (dev = maple_enum_type(n, MAPLE_FUNC_MEMCARD)) != NULL; n++) {
		int old = 0, room;
		int has = has_file(dev, &old);
		room = (vmufs_free_blocks(dev) + old) * VMU_BLOCK;
		if (room < file_size) continue;
		if (has) { target = dev; break; }
		if (target == NULL) target = dev;
	}

	if (target == NULL) {
		if (maple_enum_type(0, MAPLE_FUNC_MEMCARD) == NULL)
			show_notice("No VMU found: the game was not saved.", "Insert a VMU and save again.");
		else {
			snprintf(msg, sizeof(msg), "Saving needs %d free blocks on a VMU.",
			         (file_size + VMU_BLOCK - 1) / VMU_BLOCK);
			show_notice("Not enough room: the game was not saved.", msg);
		}
	} else if (vmufs_write(target, VMU_FILE, file, file_size, VMUFS_OVERWRITE) < 0) {
		show_notice("The VMU could not be written:", "the game was not saved.");
	} else {
		fprintf(stderr, "saved %d bytes (%d blocks) to the VMU\n", file_size,
		        (file_size + VMU_BLOCK - 1) / VMU_BLOCK);
		ret = 0;
		/* If the save outgrew the VMU that held it and went to another,
		 * remove the old one: Continue loads the first save it finds. */
		for (n = 0; (dev = maple_enum_type(n, MAPLE_FUNC_MEMCARD)) != NULL; n++) {
			if (dev != target && has_file(dev, NULL)) {
				fprintf(stderr, "removing the older save from VMU %c%d\n",
				        'A' + dev->port, dev->unit);
				vmufs_delete(dev, VMU_FILE);
			}
		}
	}
	free(file);
	return ret;
}
