/*
 * nds_video.c - the screens for the DSi port of Meritous.
 *
 * The game draws 640x480 frames in 256 colours.  The DS has two 256x192
 * screens:
 *
 * - In play (the game calls port_play_frame() before showing the frame),
 *   the top screen shows the 512x384 middle of the frame - 16x12 tiles
 *   around the player, who stays in the middle - at half size, each 2x2
 *   block averaged into one 15-bit pixel.  The bottom screen shows the
 *   status display, its pieces copied from the frame at full size and
 *   rearranged to fit 256 pixels across (compose_status).
 * - The title, the help file, the map and the ending's text and credits
 *   are laid out for the two screens (port_title_frame, port_help_frame,
 *   map_top, port_ending_frame).  Other screens show the frame at 0.4 of
 *   its size on the top screen and its 256x192 middle at full size on the
 *   bottom one, where most menus and prompts are.
 *
 * Statistics are kept: frame intervals, the time each frame the game is
 * busy (not in SDL_Delay, which includes sound mixed by maxmod's thread
 * meanwhile), and the share of it spent showing frames.  They go to the
 * log on the test command 'p'.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <nds.h>
#include <zlib.h>

#include "SDL.h"
#include "SDL_image.h"
#include "port.h"
#include "nds_port.h"

#define DS_W 256
#define DS_H 192

static SDL_Surface *screen = NULL;
static SDL_Color hw_palette[256];
DTCM_DATA static u16 pal15[256];   /* the palette in the DS's 15-bit colour, for the top screen */
static int top_bg, bottom_bg;
static u8 bottom[DS_W * DS_H] __attribute__((aligned(32)));    /* the bottom screen, composed here */
static int play_frame = 0;

unsigned long port_frames_shown = 0;
unsigned long port_frame_hist[64];

void nds_video_init(void)
{
	videoSetMode(MODE_5_2D);
	videoSetModeSub(MODE_5_2D);
	vramSetBankA(VRAM_A_MAIN_BG);
	vramSetBankC(VRAM_C_SUB_BG);
	top_bg = bgInit(3, BgType_Bmp16, BgSize_B16_256x256, 0, 0);
	bottom_bg = bgInitSub(3, BgType_Bmp8, BgSize_B8_256x256, 0, 0);
}

SDL_Surface *SDL_SetVideoMode(int width, int height, int bpp, Uint32 flags)
{
	(void)flags;
	if (screen != NULL) return screen;
	if (bpp != 8 || width != 640 || height != 480) return NULL;
	screen = port_create_surface(width, height);
	port_screen = screen;
	return screen;
}

static int capturing = 0;          /* text drawn from now on in this frame may be taken (port_text) */

/* The help file (DisplayHelp in help.c): 40 rows of the current section,
 * taken as they're drawn and laid out over both screens (draw_help). */
#define HELP_ROWS 40
static int help_frame = 0, help_cursor = 0;
static struct { char s[40]; u8 col, centred; } help_row[HELP_ROWS];

/* The title screen: its text (the version, the menu and its cursor) is
 * taken as it's drawn and shown on the bottom screen at full size; the top
 * screen shows the whole title, shrunk, without the text. */
#define TITLE_TEXTS 16
static int title_frame = 0, n_title = 0;
static struct { int x, y; u8 col; char s[24]; } title_text[TITLE_TEXTS];

void port_title_frame(void)
{
	title_frame = 1;
	n_title = 0;
}

void port_help_frame(int cursor_row)
{
	int i;
	help_frame = 1;
	help_cursor = cursor_row;
	for (i = 0; i < HELP_ROWS; i++) help_row[i].s[0] = 0;
}

/* Called by the game (MERITOUS_PORT_HUD) as it starts drawing a frame of
 * play, with the status display in its usual place: the frame goes on the
 * screens as play, and text drawn over the play area from now on is taken
 * for the bottom screen. */
void port_play_frame(void)
{
	play_frame = 1;
	capturing = 1;
}

/* Called by the game (MERITOUS_PORT_HUD) around its drawing of the world:
 * only the 512x384 middle of the frame is shown, so the rest needn't be
 * drawn.  The blitter clips to the clip rectangle. */
void port_world_clip(int on)
{
	static const SDL_Rect view = { 64, 48, 512, 384 }, whole = { 0, 0, 640, 480 };
	if (screen != NULL) screen->clip_rect = on ? view : whole;
}

/* ------------------------------------------------------------------ */
/* Text in play: drawn over the play area (messages, "Paused", the quit
 * prompt, boss dialogue), it would be 4 pixels high on the top screen.
 * The game offers each piece of text to the port first (draw_text calls
 * port_text); in a frame of play, the port takes the text drawn over the play area, the pause timer, and, while a
 * checkpoint is being chosen, the instructions that replace the status
 * lines, and shows them on the bottom screen at full size (draw_panel).
 * The boss's name, drawn on its health bar, is kept for the bottom
 * screen's copy of the bar. */

#define MAX_TEXTS 32

struct text { int x, y; u8 col; char *str; };
static struct text texts[MAX_TEXTS];
static int n_texts = 0;
static char text_pool[4096];
static int pool_used = 0;
static char boss_name[40] = "";

extern int tele_select;

/* The ending's frames (port_ending_frame): -1 if this frame isn't one, 0
 * for the story's text, 1 for the credits, 2 for the opening fly-over, 3
 * for easy mode's last picture.
 * During the fly-over, the bottom screen is turned dark. */
static int ending_frame = -1;
static int bottom_dark = 0;

static void add_text(int x, int y, const char *str, unsigned char col)
{
	int len, i;
	/* Text drawn again in the same place (blinking, shadows) replaces it. */
	for (i = 0; i < n_texts; i++)
		if (texts[i].x == x && texts[i].y == y && strcmp(texts[i].str, str) == 0) {
			texts[i].col = col;
			return;
		}
	len = strlen(str) + 1;
	if (n_texts == MAX_TEXTS || pool_used + len > (int)sizeof(text_pool)) return;
	texts[n_texts].x = x;
	texts[n_texts].y = y;
	texts[n_texts].col = col;
	texts[n_texts].str = memcpy(text_pool + pool_used, str, len);
	pool_used += len;
	n_texts++;
}

int port_text(int x, int y, const char *str, unsigned char col)
{
	if (title_frame) {
		if (n_title < TITLE_TEXTS) {
			title_text[n_title].x = x;
			title_text[n_title].y = y;
			title_text[n_title].col = col;
			snprintf(title_text[n_title].s, sizeof(title_text[n_title].s), "%s", str);
			n_title++;
		}
		return 1;
	}
	if (help_frame) {
		/* Rows at y 40 + 10 i: text from x 40, titles centred; the cursor's
		 * arrows (at the box's edges) are left out. */
		int row = (y - 40) / 10;
		if (strcmp(str, "->") == 0 || strcmp(str, "<-") == 0) return 1;
		if (row >= 0 && row < HELP_ROWS) {
			snprintf(help_row[row].s, sizeof(help_row[row].s), "%s", str);
			help_row[row].col = col;
			help_row[row].centred = x != 40;
		}
		return 1;
	}
	if (ending_frame >= 0) {
		add_text(x, y, str, col);
		return 1;
	}
	if (!capturing) return 0;
	if (x == 22 && y == 33) {                       /* the boss's name (DrawBossHP) */
		snprintf(boss_name, sizeof(boss_name), "%s", str);
		return 1;
	}
	if (!((y >= 29 && y < 466) || (y >= 466 && x >= 400) || (tele_select && y < 29 && x < 600))) return 0;
	add_text(x, y, str, col);
	return 1;
}

static void texts_clear(void)
{
	n_texts = 0;
	pool_used = 0;
	boss_name[0] = 0;
	capturing = 0;
}

/* A progress screen (loading, saving: ProgressBarScreen), which can come
 * in the middle of a frame of play: the top screen keeps what it showed
 * (play, or the title), and the bottom one shows the progress box at full
 * size, every frame.  Its text stays in the frame. */
static int progress_frame = 0;

void port_progress_frame(void);

/* A notice (nds_sys.c, show_notice) shows like a progress box. */
void nds_notice_frame(void)
{
	port_progress_frame();
}

void port_progress_frame(void)
{
	progress_frame = 1;
	play_frame = 0;
	capturing = 0;
	n_texts = 0;
	pool_used = 0;
}

/* A row of pixels, copied a word at a time even when the source and the
 * destination are misaligned (realigned with shifts).  ARM code in ITCM:
 * the map's tiles are drawn with it, about 6000 rows a frame. */
ITCM_CODE MK_CODE32 void nds_copy_row(void *dst, const void *src, int n)
{
	u8 *d = dst;
	const u8 *s = src;
	while (n > 0 && ((uintptr_t)d & 3)) { *d++ = *s++; n--; }
	if (n >= 4) {
		u32 *dw = (u32 *)d;
		int k = (uintptr_t)s & 3, words = n >> 2;
		if (k == 0) {
			const u32 *sw = (const u32 *)s;
			while (words--) *dw++ = *sw++;
		} else {
			const u32 *sw = (const u32 *)(s - k);
			int lo = 8 * k, hi = 32 - lo;
			u32 cur = *sw++;
			while (words--) {
				u32 next = *sw++;
				*dw++ = (cur >> lo) | (next << hi);
				cur = next;
			}
		}
		d += n & ~3;
		s += n & ~3;
		n &= 3;
	}
	while (n-- > 0) *d++ = *s++;
}

/* ------------------------------------------------------------------ */
/* The top screen */

/* A 512x384 area of the frame, from (x0, y0, a multiple of 4 across), at
 * half size, straight into the top screen's bitmap.  Each 2x2 block is
 * averaged by its colour indices rather than its colours: the game's
 * palettes in play are smooth ramps (SetTonedPalette), so the average
 * index is close to the average colour, and it's much cheaper: the four
 * pixels for two output pixels are summed in two 16-bit lanes at once,
 * then each sum looked up once.  ARM code in ITCM: it runs on every frame. */
ITCM_CODE MK_CODE32 static void half_size(int x0, int y0)
{
	const u16 *pal = pal15;
	const u8 *src = (const u8 *)screen->pixels + y0 * screen->pitch + x0;
	u32 *dst = (u32 *)bgGetGfxPtr(top_bg);
	int x, y, pitch = screen->pitch;
	for (y = 0; y < DS_H; y++, src += 2 * pitch) {
		const u32 *a = (const u32 *)src, *b = (const u32 *)(src + pitch);
		for (x = 0; x < DS_W / 2; x++) {
			u32 p = *a++, q = *b++;
			u32 s = (p & 0x00FF00FF) + ((p >> 8) & 0x00FF00FF) + (q & 0x00FF00FF) + ((q >> 8) & 0x00FF00FF);
			*dst++ = pal[(s >> 2) & 255] | (u32)pal[(s >> 18) & 255] << 16;
		}
	}
}

/* The whole 640x480 frame on the top screen, at 0.4 of its size: each
 * pixel is the average (by colour index, as in half_size) of the 2x2 block
 * at its place in the frame.  For screens that aren't play. */
ITCM_CODE MK_CODE32 static void whole_frame(void)
{
	/* Every 5 pixels of a row give 2: the first from pixels 0-1, the second
	 * from 2-3 (and every 5 rows give 2 the same way). */
	const u16 *pal = pal15;
	u32 *dst = (u32 *)bgGetGfxPtr(top_bg);
	int x, y, pitch = screen->pitch;
	for (y = 0; y < DS_H; y++) {
		const u8 *a = (const u8 *)screen->pixels + ((y >> 1) * 5 + (y & 1) * 2) * pitch, *b = a + pitch;
		for (x = 0; x < DS_W / 2; x++, a += 5, b += 5)
			*dst++ = pal[(a[0] + a[1] + b[0] + b[1]) >> 2] | (u32)pal[(a[2] + a[3] + b[2] + b[3]) >> 2] << 16;
	}
}

/* ------------------------------------------------------------------ */
/* The bottom screen: the status display, rearranged.  The game draws it
 * across the top and bottom of the frame (levelblit.c, DungeonPlay):
 *
 *   x 3-258, y 3-26     three lines: crystals, rooms explored, monsters cleared
 *   x 316-427           "Reflect shield", "Circuit charge", "Circuit refill"
 *   x 434-583           their meters (150 x 6), at y 3, 11, 19
 *   x 612-639, y 2-25   lives, the lives bar and the hearts
 *   x 3-90, y 469-476   "Psi Circuit"
 *   x 110-637, y 469-477  the PSI circuit bar, with its value at x 115
 *   x 608-639           the artifacts, 32 x 32, at y 47 + 35 i
 */

static void copy_block(int sx, int sy, int w, int h, int dx, int dy)
{
	int y;
	for (y = 0; y < h; y++)
		memcpy(bottom + (dy + y) * DS_W + dx, (const u8 *)screen->pixels + (sy + y) * screen->pitch + sx, w);
}

static void fill(int x, int y, int w, int h, u8 c)
{
	for (; h > 0; h--, y++) memset(bottom + y * DS_W + x, c, w);
}

/* The artifacts the player has, in their places in two rows, drawn as the
 * game draws them (DrawArtifacts): from dat/i/artifact.png, colour 0
 * transparent. */
extern int artifacts[];

static void draw_artifacts(void)
{
	static SDL_Surface *spr = NULL;
	int i, x, y;
	if (spr == NULL && (spr = IMG_Load("dat/i/artifact.png")) == NULL) return;
	for (i = 0; i < 12; i++) {
		int dx = 4 + (i % 6) * 42, dy = 120 + (i / 6) * 36;
		if (!artifacts[i]) continue;
		for (y = 0; y < 32; y++) {
			const u8 *s = (const u8 *)spr->pixels + y * spr->pitch + i * 32;
			u8 *d = bottom + (dy + y) * DS_W + dx;
			for (x = 0; x < 32; x++)
				if (s[x]) d[x] = s[x];
		}
	}
}

/* Text in the game's font (font_data), as the game draws it (draw_char):
 * 255 is the colour, lower values blend it with what's beneath. */
extern unsigned char font_data[128][8][8];
int font_glyph(int c);                  /* levelblit.c: the glyph for a character */

static void draw_string_h(u8 *buf, int h, int x, int y, const char *s, u8 col)
{
	int px, py;
	for (; *s; s++, x += 8) {
		const unsigned char (*g)[8] = font_data[font_glyph(*s)];
		if (x < 0 || x > DS_W - 8 || y < 0 || y > h - 8) continue;
		for (py = 0; py < 8; py++) {
			u8 *d = buf + (y + py) * DS_W + x;
			for (px = 0; px < 8; px++) {
				int a = g[px][py];
				if (a == 255) d[px] = col;
				else if (a > 0) d[px] = (col * a + d[px] * (256 - a)) / 256;
			}
		}
	}
}

static void draw_string_in(u8 *buf, int x, int y, const char *s, u8 col)
{
	draw_string_h(buf, DS_H, x, y, s, col);
}

static void draw_string(int x, int y, const char *s, u8 col)
{
	draw_string_in(bottom, x, y, s, col);
}

/* The PSI circuit bar, as the game draws it (DrawCircuit), w pixels long
 * at full charge rather than 520. */
extern int magic_circuit, circuit_size;

static void draw_circuit_bar(int x, int y, int w)
{
	static const u8 charging[5] = { 159, 183, 207, 231, 255 }, releasing[5] = { 72, 80, 96, 112, 128 };
	const u8 *c = magic_circuit > 0 ? charging : releasing;
	int len, i;
	if (magic_circuit == 0 || circuit_size <= 0) return;
	len = abs(magic_circuit) * (w - 8) / circuit_size;
	for (i = 0; i < 5; i++) fill(x + i, y + i, len + 8 - 2 * i, 9 - 2 * i, c[i]);
}

/* The boss's health bar (DrawBossHP: x 16-639, y 28-44), shrunk to fit,
 * with the boss's name at full size; it covers the second row of
 * artifacts during a boss fight. */
static void draw_boss_bar(void)
{
	int x, y;
	const int sx = 16, sy = 28, w = 624, h = 17, dx = 4, dy = 170, w2 = 248;
	for (y = 0; y < h; y++) {
		const u8 *s = (const u8 *)screen->pixels + (sy + y) * screen->pitch + sx;
		u8 *d = bottom + (dy + y) * DS_W + dx;
		for (x = 0; x < w2; x++) d[x] = s[x * w / w2];
	}
	draw_string(dx + 6, dy + 5, boss_name, 0);
}

/* The panel: the text taken from the play area, top to bottom, wrapped to
 * 31 columns.  Text the game centres stays centred; text drawn from the
 * left edge (boss dialogue, at x 8) stays left-aligned.  The panel sits
 * over the artifacts, and grows upwards over the status display for
 * longer text. */
#define PANEL_COLS 31
#define MAX_LINES 40

struct line { char s[PANEL_COLS + 1]; u8 col; u8 left; };

static int wrap_cols(const char *str, u8 col, int left, struct line *out, int n, int max, int cols)
{
	while (*str && n < max) {
		int len = strcspn(str, "\n"), take = len, skip;
		if (take > cols) {
			int i;
			take = cols;
			for (i = cols; i > 0 && str[i] != ' '; i--) { }
			if (i > 0) take = i;
		}
		skip = take;
		while (take > 0 && str[take - 1] == ' ') take--;
		while (*str == ' ' && take > 0) { str++; take--; skip--; }
		memcpy(out[n].s, str, take);
		out[n].s[take] = 0;
		out[n].col = col;
		out[n].left = left;
		n++;
		str += skip;
		while (*str == ' ') str++;
		if (*str == '\n') str++;
	}
	return n;
}

static int wrap(const char *str, u8 col, int left, struct line *out, int n, int max)
{
	return wrap_cols(str, col, left, out, n, max, PANEL_COLS);
}

/* On the top screen, an ellipsis in the middle of where each piece of
 * text taken for the panel would have been: in the game's box, now empty,
 * to show there's something to read on the bottom screen.  Lines drawn
 * within 16 pixels of each other count as one piece. */
static void draw_ellipses(void)
{
	u16 *top_px = (u16 *)bgGetGfxPtr(top_bg);
	int i = 0;
	while (i < n_texts) {
		int x0 = texts[i].x, x1 = x0 + 8 * (int)strcspn(texts[i].str, "\n"), y0 = texts[i].y, y1 = y0 + 8, j = i + 1;
		int cx, cy, k, px, py;
		while (j < n_texts && abs(texts[j].y - y1) <= 16) {
			int w = 8 * (int)strcspn(texts[j].str, "\n");
			if (texts[j].x < x0) x0 = texts[j].x;
			if (texts[j].x + w > x1) x1 = texts[j].x + w;
			if (texts[j].y + 8 > y1) y1 = texts[j].y + 8;
			j++;
		}
		/* The middle, in top-screen pixels (the top screen shows the frame
		 * from (64, 48) at half size). */
		cx = ((x0 + x1) / 2 - 64) / 2;
		cy = ((y0 + y1) / 2 - 48) / 2;
		if (cx >= 12 && cx < DS_W - 12 && cy >= 4 && cy < DS_H - 4)
			for (k = 0; k < 3; k++) {
				const unsigned char (*g)[8] = font_data['.'];
				for (py = 0; py < 8; py++)
					for (px = 0; px < 8; px++)
						if (g[px][py] >= 128)
							top_px[(cy - 4 + py) * DS_W + cx - 12 + 8 * k + px] = 0xFFFF;
			}
		i = j;
	}
}

/* The text taken in a frame of play (port_text), wrapped to the panel's
 * width.  Up to 18 rows fit the bottom screen at 10 pixels apart (23 at 8).
 * Longer text (the bosses' longest speeches, 9 lines of 78 columns, come to
 * 27 rows) starts on the top screen, in a box across its lower part, and
 * goes on at the top of the bottom screen: the game waits for a key while
 * it's up, so the view it covers doesn't matter.  panel_split is the number
 * of rows on the top screen, 0 if none. */
#define SPLIT_ROWS ((DS_H - 8) / 10)
extern int map_enabled;
static u8 top8[DS_W * DS_H] __attribute__((aligned(32)));    /* the top screen, composed in 8 bits */
static struct line panel_lines[MAX_LINES];
static int panel_n = 0, panel_split = 0;

/* The bosses' speeches (BossDialog) are prose wrapped at 78 columns, a line
 * at a time, each indented by two spaces.  Wrapped again at 31 columns line
 * by line, every line would end short; so the indented lines of a paragraph
 * are joined first (into buf), and wrapped as one. */
static const char *join_paragraphs(const char *str, char *buf, size_t size)
{
	size_t n = 0;
	int prev_prose = 0;
	while (*str && n + 1 < size) {
		size_t len = strcspn(str, "\n");
		int prose = len > 2 && str[0] == ' ' && str[1] == ' ' && str[strspn(str, " ")] != '\n' && str[strspn(str, " ")] != 0;
		if (n > 0) buf[n++] = prev_prose && prose ? ' ' : '\n';
		if (prev_prose && prose) { str += 2; len -= 2; }
		if (n + len >= size) len = size - n - 1;
		memcpy(buf + n, str, len);
		n += len;
		str += len;
		if (*str == '\n') str++;
		prev_prose = prose;
	}
	buf[n] = 0;
	return buf;
}

static void layout_panel(void)
{
	static char joined[1024];
	int order[MAX_TEXTS], i, j, n = 0;
	for (i = 0; i < n_texts; i++) order[i] = i;
	for (i = 1; i < n_texts; i++)                      /* by position, top to bottom */
		for (j = i; j > 0 && texts[order[j]].y < texts[order[j - 1]].y; j--) {
			int t = order[j]; order[j] = order[j - 1]; order[j - 1] = t;
		}
	for (i = 0; i < n_texts; i++) {
		const struct text *t = &texts[order[i]];
		/* A blank line between separate pieces of text (lines of one
		 * message are drawn 10 or 12 pixels apart). */
		if (i > 0 && t->y - texts[order[i - 1]].y > 16 && n < MAX_LINES) {
			panel_lines[n].s[0] = 0;
			n++;
		}
		n = wrap(join_paragraphs(t->str, joined, sizeof(joined)), t->col, t->x <= 8, panel_lines, n, MAX_LINES);
	}
	panel_n = n;
	panel_split = 0;
	if (n * 10 + 8 > DS_H && !map_enabled) {
		panel_split = n - SPLIT_ROWS;
		if (panel_split > SPLIT_ROWS) {                /* more than both screens hold */
			panel_split = SPLIT_ROWS;
			panel_n = 2 * SPLIT_ROWS;
		}
	}
}

static void panel_line(u8 *buf, int y, const struct line *l)
{
	int len = strlen(l->s), x = l->left ? 8 : (DS_W - len * 8) / 2;
	draw_string_in(buf, x, y, l->s, l->col);
}

static void fill_in(u8 *buf, int x, int y, int w, int h, u8 c)
{
	for (; h > 0; h--, y++) memset(buf + y * DS_W + x, c, w);
}

/* The panel's first rows, when it's split, in a box across the lower part
 * of the top screen, open at the bottom: it goes on on the bottom screen. */
static void draw_panel_top(void)
{
	u16 *dst = (u16 *)bgGetGfxPtr(top_bg);
	int i, h = panel_split * 10 + 6, y0 = DS_H - h;
	fill_in(top8, 0, y0, DS_W, h, 0);
	fill_in(top8, 2, y0 + 2, DS_W - 4, h - 2, 40);
	fill_in(top8, 4, y0 + 4, DS_W - 8, h - 4, 80);
	for (i = 0; i < panel_split; i++) panel_line(top8, y0 + 5 + i * 10, &panel_lines[i]);
	for (i = y0 * DS_W; i < DS_W * DS_H; i++) dst[i] = pal15[top8[i]];
}

static void draw_panel(void)
{
	int i, n = panel_n, step, h, top;
	if (n == 0) return;
	if (panel_split) {                                 /* the rest, under the top screen's part */
		fill(0, 0, DS_W, DS_H, 0);
		fill(2, 0, DS_W - 4, DS_H - 2, 40);
		fill(4, 0, DS_W - 8, DS_H - 4, 80);
		for (i = panel_split; i < n; i++) panel_line(bottom, 1 + (i - panel_split) * 10, &panel_lines[i]);
		return;
	}
	step = n * 10 + 8 <= DS_H ? 10 : 8;
	h = n * step + 8 - (step - 8);
	top = DS_H - h - 2 < 116 ? DS_H - h - 2 : 116;
	if (top < 0) top = 0;
	fill(0, top, DS_W, DS_H - top, 0);
	fill(2, top + 2, DS_W - 4, DS_H - top - 4, 40);
	fill(4, top + 4, DS_W - 8, DS_H - top - 8, 80);
	for (i = 0; i < n; i++) panel_line(bottom, top + (DS_H - top - h) / 2 + 4 + i * step, &panel_lines[i]);
}

/* ------------------------------------------------------------------ */
/* The map (DisplayAutomap in gamemap.c), opened in play.  The game draws:
 *
 *   x 2-433, y 31-462      the main map: 54x54 cells of 8x8, the cursor's
 *                          cell in the middle (at 218, 247)
 *   x 437-636, y 32-231    the whole dungeon (200x200)
 *   x 437-636, y 235-463   a minimap, a pixel a cell (200x229), with a frame
 *                          around the part the main map shows
 *
 * On the DS: the top screen shows the main map at full size, 32x24 cells
 * around the cursor; the bottom screen shows the minimap at full size
 * around the cursor, and the whole dungeon beside it, shrunk. */
extern int map_enabled, c_scroll_x, c_scroll_y;

static void map_top(void)
{
	const u8 *src = (const u8 *)screen->pixels + (247 + 4 - DS_H / 2) * screen->pitch + (218 + 4 - DS_W / 2);
	u16 *dst = (u16 *)bgGetGfxPtr(top_bg);
	int x, y;
	for (y = 0; y < DS_H; y++, src += screen->pitch)
		for (x = 0; x < DS_W; x++) *dst++ = pal15[src[x]];
}

static void map_bottom(void)
{
	/* Where the minimap's frame is (as DisplayAutomap works it out). */
	int mx = c_scroll_x / 32 - 100, my = c_scroll_y / 32 - 229 / 2, cx, cy, x, y;
	const int mw = 168;
	if (mx < 0) mx = 0;
	if (my < 0) my = 0;
	if (mx >= 512 - 200) mx = 512 - 200 - 1;
	if (my >= 512 - 229) my = 512 - 229 - 1;
	cx = c_scroll_x / 32 - mx + 437;                   /* the frame's middle */
	cy = c_scroll_y / 32 - my + 235;
	cx -= mw / 2;
	cy -= DS_H / 2;
	if (cx < 437) cx = 437;
	if (cx > 437 + 200 - mw) cx = 437 + 200 - mw;
	if (cy < 235) cy = 235;
	if (cy > 235 + 229 - DS_H) cy = 235 + 229 - DS_H;

	memset(bottom, 64, sizeof(bottom));
	copy_block(cx, cy, mw, DS_H, 0, 0);
	fill(mw, 0, 2, DS_H, 0);
	/* The whole dungeon, shrunk to 80x80 (nearest). */
	for (y = 0; y < 80; y++) {
		const u8 *s = (const u8 *)screen->pixels + (32 + y * 200 / 80) * screen->pitch + 437;
		u8 *d = bottom + (6 + y) * DS_W + mw + 6;
		for (x = 0; x < 80; x++) d[x] = s[x * 200 / 80];
	}
}

/* The help file over both screens, as one page: rows 0-20 on the top
 * screen and 21-39 on the bottom, 9 pixels apart, in the help box's
 * colours; the cursor's row is marked by a bar rather than arrows. */

static void draw_help(void)
{
	u16 *dst = (u16 *)bgGetGfxPtr(top_bg);
	int i;
	memset(top8, 60, sizeof(top8));
	memset(bottom, 60, sizeof(bottom));
	for (i = 0; i < HELP_ROWS; i++) {
		u8 *buf = i < 21 ? top8 : bottom;
		int y = 2 + (i < 21 ? i : i - 21) * 9, len = strlen(help_row[i].s);
		int x = help_row[i].centred ? (DS_W - len * 8) / 2 : 4;
		if (i == help_cursor) {
			int r;
			for (r = y - 1; r < y + 9 && r < DS_H; r++) memset(buf + r * DS_W, 20, DS_W);
		}
		draw_string_in(buf, x, y, help_row[i].s, help_row[i].col);
	}
	for (i = 0; i < DS_W * DS_H; i++) dst[i] = pal15[top8[i]];
}

/* ------------------------------------------------------------------ */
/* The ending (ending.c).  The game calls port_ending_frame() as it starts
 * a frame with text, and the text is taken (port_text) and laid out at
 * full size:
 *
 * - The story's text (DrawPText, DrawSText, DrawSTextV): 10 to 15 lines of
 *   up to 63 characters, over a background of bands of colour or a border
 *   of tiles.  Both screens are one 256x384 page: the frame, without its
 *   text, is scaled to fill it, and the text goes over it, each
 *   paragraph's lines joined and wrapped to 31 columns.  Each word keeps
 *   the colour of the line it came from, since the lines fade in one by
 *   one.  A line that starts with spaces ("[[ BEST ENDING ]]") is centred
 *   on a row of its own.
 * - The credits (DrawCredits): the top screen shows the frame, shrunk, as
 *   on other screens; the bottom one shows the credits on screen, each as
 *   what (up to its first double space) and, in a row below, who, moving
 *   up the screen as they do in the frame.  Without credits on screen (as
 *   they start, and the last picture, "The End"), it's black: the middle
 *   of "The End" at full size would show only part of the words.
 * - The opening fly-over (DrawScrolly, DrawCircuitFlash): the top screen
 *   shows the frame, shrunk, and the bottom one is turned dark, as there's
 *   nothing in it to see in detail. */
void port_ending_frame(int credits)
{
	ending_frame = credits;
	capturing = 0;
	n_texts = 0;
	pool_used = 0;
}

#define PAGE_H (2 * DS_H)
static u8 page8[DS_W * PAGE_H] __attribute__((aligned(32)));

struct seg { s16 col, row; u8 colour, len; const char *s; };
#define MAX_SEGS 400

static int by_y(const void *a, const void *b)
{
	return ((const struct text *)a)->y - ((const struct text *)b)->y;
}

static void ending_page(void)
{
	static struct seg segs[MAX_SEGS];
	static u16 fx[DS_W];
	u16 *top_px = (u16 *)bgGetGfxPtr(top_bg);
	int i, n = 0, row = 0, col = 0, rows, y0;
	char word[PANEL_COLS + 1];

	/* The background: the frame scaled to the page, a pixel from the
	 * middle of each 2.5 x 1.25 block. */
	if (fx[DS_W - 1] == 0)
		for (i = 0; i < DS_W; i++) fx[i] = i * 5 / 2 + 1;
	for (i = 0; i < PAGE_H; i++) {
		const u8 *src = (const u8 *)screen->pixels + (i * 5 / 4) * screen->pitch;
		u8 *dst = page8 + i * DS_W;
		int x;
		for (x = 0; x < DS_W; x++) dst[x] = src[fx[x]];
	}

	/* The text, as words placed in rows and columns. */
	qsort(texts, n_texts, sizeof(texts[0]), by_y);
	for (i = 0; i < n_texts && n < MAX_SEGS; i++) {
		const char *p = texts[i].str;
		if (p[strspn(p, " ")] == 0) {                  /* a blank line ends the paragraph */
			if (col > 0) { row++; col = 0; }
			row++;
			continue;
		}
		if (p[0] == ' ') {                             /* centred on a row of its own */
			int len;
			if (col > 0) { row++; col = 0; }
			p += strspn(p, " ");
			len = strlen(p);
			while (len > 0 && p[len - 1] == ' ') len--;
			if (len > PANEL_COLS) len = PANEL_COLS;
			segs[n++] = (struct seg){ (PANEL_COLS - len) / 2, row, texts[i].col, len, p };
			row++;
			continue;
		}
		while (*p && n < MAX_SEGS) {
			int w;
			p += strspn(p, " ");
			w = strcspn(p, " ");
			if (w == 0) break;
			if (w > PANEL_COLS) w = PANEL_COLS;
			if (col > 0 && col + 1 + w > PANEL_COLS) { row++; col = 0; }
			if (col > 0) col++;
			segs[n++] = (struct seg){ col, row, texts[i].col, w, p };
			col += w;
			p += w;
		}
	}
	rows = row + (col > 0);
	while (rows > 0) {                                 /* trailing blank rows */
		for (i = 0; i < n && segs[i].row != rows - 1; i++) { }
		if (i < n) break;
		rows--;
	}
	y0 = (PAGE_H - rows * 10) / 2;
	if (y0 < 2) y0 = 2;
	for (i = 0; i < n; i++) {
		memcpy(word, segs[i].s, segs[i].len);
		word[segs[i].len] = 0;
		draw_string_h(page8, PAGE_H, (DS_W - PANEL_COLS * 8) / 2 + segs[i].col * 8, y0 + segs[i].row * 10,
		              word, segs[i].colour);
	}

	for (i = 0; i < DS_W * DS_H; i++) top_px[i] = pal15[page8[i]];
	memcpy(bottom, page8 + DS_W * DS_H, DS_W * DS_H);
}

static void credits_bottom(void)
{
	static struct line lines[MAX_LINES];
	int i, j;
	memset(bottom, 0, sizeof(bottom));             /* the credits' background (DrawCredits) */
	for (i = 0; i < n_texts; i++) {
		const char *p = texts[i].str, *gap = strstr(p, "  ");
		char what[PANEL_COLS + 1];
		int y = texts[i].y * DS_H / 480 - 6, n;
		u8 c = texts[i].col;
		if (gap != NULL) {
			int len = gap - p < PANEL_COLS ? gap - p : PANEL_COLS;
			memcpy(what, p, len);
			what[len] = 0;
			draw_string(4, y, what, c);
			p = gap + strspn(gap, " ");
			y += 10;
		}
		n = wrap_cols(p, c, 1, lines, 0, MAX_LINES, PANEL_COLS - 2);
		for (j = 0; j < n; j++) draw_string(20, y + j * 10, lines[j].s, c);
	}
}

/* Easy mode's last picture (dat/i/wussend.png, drawn over play by
 * BC_BossDying): "lol u won the game but ur still a wuss", a sad face, and
 * under them a chat log between the game's author and a tester, about 9
 * pixels high, which the top screen (the whole picture, shrunk) can't show
 * legibly.  The bottom screen shows the log as text, as it reads in the
 * picture, without the times' "PM" so that it fits; the 3DS port (nop90's)
 * redrew the picture instead. */
static const char *const wuss_chat[] = {
	"[11:47:01] <Lancer-X> that bit was awesome",
	"[11:49:11] <Lancer-X> Okay, one final addition I need to make for Wuss mode",
	"[11:49:15] <Lancer-X> A change to the ending =p",
	"[11:49:24] <Skylark> hahaha",
	"[11:49:46] <Skylark> \"Ok crybaby id you wanna get the real ending try NOT BEING A PUSSY\"",
	"[11:50:25] <Skylark> that word for word should do the trick",
	"[11:52:24] <Lancer-X> actually i've already drawn it up sry",
	"[11:52:28] <Skylark> lol I just imagined playing it on wuss mode, finishing it and seeing that whole line",
	"[11:52:34] <Skylark> but I guess not ;_;",
};

static void wuss_bottom(void)
{
	static struct line lines[MAX_LINES];
	int i, n = 0, y0;
	for (i = 0; i < (int)(sizeof(wuss_chat) / sizeof(wuss_chat[0])); i++)
		n = wrap(wuss_chat[i], 255, 1, lines, n, MAX_LINES);
	fill(0, 0, DS_W, DS_H, 0);
	fill(2, 2, DS_W - 4, DS_H - 4, 40);
	fill(4, 4, DS_W - 8, DS_H - 8, 80);
	y0 = (DS_H - n * 8) / 2;
	for (i = 0; i < n; i++) draw_string(4, y0 + i * 8, lines[i].s, lines[i].col);
}

/* The title's bottom screen: the part of the title around the menu, at
 * full size, with the menu (and its cursor, drawn as the game draws it)
 * back in place over it, and the version in the corner. */
static void title_bottom(void)
{
	const int wx = (640 - DS_W) / 2, wy = 230;
	int i;
	copy_block(wx, wy, DS_W, DS_H, 0, 0);
	for (i = 0; i < n_title; i++) {
		if (title_text[i].x == 17 && title_text[i].y == 156)          /* the version */
			draw_string(4, DS_H - 12, title_text[i].s, title_text[i].col);
		else
			draw_string(title_text[i].x - wx, title_text[i].y - wy, title_text[i].s, title_text[i].col);
	}
}

static void compose_status(void)
{
	int i;
	/* The background: the frame's status bar colours (0, 32, 64). */
	memset(bottom, 64, sizeof(bottom));
	fill(0, 0, DS_W, 1, 0); fill(0, DS_H - 1, DS_W, 1, 0);

	copy_block(3, 2, 256 - 3, 25, 2, 4);                 /* crystals, explored, cleared */
	for (i = 0; i < 3; i++) {                             /* the upgrades and their meters */
		copy_block(316, 3 + 8 * i, 112, 7, 4, 36 + 17 * i);
		copy_block(434, 3 + 8 * i, 150, 6, 4, 44 + 17 * i);
	}
	copy_block(612, 2, 28, 24, 220, 38);                  /* lives and hearts */
	if (tele_select) fill(2, 4, DS_W - 4, 25, 64);        /* the status lines give way to the teleport instructions (in the panel) */
	copy_block(3, 469, 88, 8, 4, 92);                     /* "Psi Circuit" */
	{                                                     /* its value */
		char buf[16];
		int tenths = (abs(magic_circuit) + 5) / 10;        /* as "%.1f" of magic_circuit / 100 */
		snprintf(buf, sizeof(buf), "%d.%d", tenths / 10, tenths % 10);
		draw_string(100, 92, buf, 200);
	}
	draw_circuit_bar(4, 102, 248);
	draw_artifacts();
	if (boss_name[0]) draw_boss_bar();
	if (n_texts) draw_panel();
}

/* ------------------------------------------------------------------ */
/* Statistics */

static u64 last_present = 0, stat_start = 0, stat_sleep = 0;
static u64 half_us = 0, present_us = 0, mix_us = 0, worst_busy = 0, frame_start_sleep = 0, frame_start = 0;
static unsigned long stat_frames = 0, slow_frames = 0;

static void stats_reset(u64 now)
{
	stat_start = now;
	stat_sleep = nds_sleep_us;
	half_us = present_us = mix_us = worst_busy = 0;
	stat_frames = slow_frames = 0;
}

void nds_stats_log(void)
{
	u64 now = nds_usec(), span = now - stat_start, busy = span - (nds_sleep_us - stat_sleep);
	unsigned long n = stat_frames ? stat_frames : 1;
	fprintf(stderr, "perf: %lu frames in %lu ms: busy %lu ms a frame (worst %lu), showing %lu.%lu (top %lu.%lu), mixing %lu.%lu; %lu over 33 ms\n",
	        stat_frames, (unsigned long)(span / 1000), (unsigned long)(busy / n / 1000),
	        (unsigned long)(worst_busy / 1000),
	        (unsigned long)(present_us / n / 1000), (unsigned long)(present_us / n / 100 % 10),
	        (unsigned long)(half_us / n / 1000), (unsigned long)(half_us / n / 100 % 10),
	        (unsigned long)(mix_us / n / 1000), (unsigned long)(mix_us / n / 100 % 10), slow_frames);
	stats_reset(now);
}

/* ------------------------------------------------------------------ */

void SDL_UpdateRect(SDL_Surface *s, Sint32 x, Sint32 y, Uint32 w, Uint32 h)
{
	u64 t0, t1, t2, busy;
	(void)x; (void)y; (void)w; (void)h;
	if (s != screen) return;

	t0 = nds_usec();
	if (play_frame && n_texts) layout_panel();
	if (help_frame) draw_help();
	else if (ending_frame == 0) ending_page();
	else if (ending_frame == 3) whole_frame();
	else if (progress_frame) { }
	else if (play_frame && map_enabled) map_top();
	else if (play_frame) {
		half_size(64, 48);
		if (n_texts) draw_ellipses();
		if (n_texts && panel_split) draw_panel_top();
	} else whole_frame();
	half_us += nds_usec() - t0;
	/* The bottom screen changes slowly: it's updated every other frame
	 * (the help file's both screens are drawn together, every frame). */
	/* The bottom screen is turned dark during the fly-over (by the display's
	 * brightness, since colour 0 isn't black in its palette), and isn't
	 * drawn; after it, it's drawn before it's turned up again. */
	if (ending_frame == 2) {
		if (!bottom_dark) setBrightness(2, -16);
		bottom_dark = 1;
	} else if (help_frame || progress_frame || ending_frame >= 0 || bottom_dark || (port_frames_shown & 1)) {
		if (help_frame || ending_frame == 0) { }
		else if (ending_frame == 3) wuss_bottom();
		else if (ending_frame == 1 && n_texts) credits_bottom();
		else if (ending_frame == 1) memset(bottom, 0, sizeof(bottom));
		else if (progress_frame) copy_block((640 - DS_W) / 2, (480 - DS_H) / 2, DS_W, DS_H, 0, 0);
		else if (title_frame) title_bottom();
		else if (play_frame && map_enabled) {
			map_bottom();
			if (n_texts) draw_panel();
		} else if (play_frame) compose_status();
		else copy_block((640 - DS_W) / 2, (480 - DS_H) / 2, DS_W, DS_H, 0, 0);
		DC_FlushRange(bottom, sizeof(bottom));
		dmaCopy(bottom, bgGetGfxPtr(bottom_bg), sizeof(bottom));
		if (bottom_dark) setBrightness(2, 0);
		bottom_dark = 0;
	}
	play_frame = 0;
	help_frame = 0;
	ending_frame = -1;
	title_frame = 0;
	progress_frame = 0;
	texts_clear();
	t1 = nds_usec();
	t2 = t1;

	/* This frame's busy time: since the last frame went up, less the time
	 * spent waiting. */
	if (frame_start) {
		busy = (t2 - frame_start) - (nds_sleep_us - frame_start_sleep);
		if (busy > worst_busy) worst_busy = busy;
		if (busy > 33000) slow_frames++;
	}
	frame_start = t2;
	frame_start_sleep = nds_sleep_us;
	present_us += t1 - t0;
	mix_us += t2 - t1;
	stat_frames++;

	if (last_present) {
		u64 ms = (t2 - last_present) / 1000;
		port_frame_hist[ms < 63 ? ms : 63]++;
	}
	last_present = t2;
	port_frames_shown++;
	if (!stat_start) stats_reset(t2);
}

int SDL_SetPalette(SDL_Surface *s, int flags, SDL_Color *colors, int first, int n)
{
	int i;
	if (s == NULL || colors == NULL) return 0;
	if (first < 0 || n <= 0 || first + n > 256) return 0;
	if ((flags & SDL_LOGPAL) || s != screen)
		memcpy(s->format->palette->colors + first, colors, n * sizeof(SDL_Color));
	if (!(flags & SDL_PHYSPAL) || s != screen) return 1;
	memcpy(hw_palette + first, colors, n * sizeof(SDL_Color));
	for (i = first; i < first + n; i++) {
		const SDL_Color *c = &colors[i - first];
		pal15[i] = 0x8000 | RGB15(c->r >> 3, c->g >> 3, c->b >> 3);
		BG_PALETTE_SUB[i] = RGB15(c->r >> 3, c->g >> 3, c->b >> 3);
	}
	return 1;
}

/* ------------------------------------------------------------------ */
/* Test hooks */

long port_video_verify(void)
{
	return screen ? 0 : -1;
}

const char *port_video_info(void)
{
	return "top: the middle of the frame at half size; bottom: the status display";
}

static void put16(u8 *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
static void put32(u8 *p, unsigned long v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

/* A 24-bit BMP, compressed and written to the log as hex lines
 * ("shot <name> <hex>"), which ports/dreamcast/shots.py turns back into
 * files.  pixel(x, y) gives each pixel as 0xRRGGBB. */
static int log_bmp(const char *file, int w, int h, u32 (*pixel)(int x, int y))
{
	int row_size = (w * 3 + 3) & ~3, x, y;
	unsigned long size = 54 + (unsigned long)row_size * h;
	uLongf zsize = compressBound(size);
	u8 *bmp = calloc(1, size), *z = malloc(zsize), *p;

	if (bmp == NULL || z == NULL) { free(bmp); free(z); return -1; }
	bmp[0] = 'B'; bmp[1] = 'M';
	put32(bmp + 2, size);
	put32(bmp + 10, 54);
	put32(bmp + 14, 40);
	put32(bmp + 18, w);
	put32(bmp + 22, h);
	put16(bmp + 26, 1);
	put16(bmp + 28, 24);
	put32(bmp + 34, size - 54);
	for (y = 0; y < h; y++) {
		p = bmp + 54 + (unsigned long)(h - 1 - y) * row_size;
		for (x = 0; x < w; x++, p += 3) {
			u32 c = pixel(x, y);
			p[0] = c; p[1] = c >> 8; p[2] = c >> 16;
		}
	}
	if (compress2(z, &zsize, bmp, size, 6) == Z_OK) {
		unsigned long off;
		for (off = 0; off < zsize; off += 48) {
			char line[200], *o = line;
			unsigned long j, n = zsize - off < 48 ? zsize - off : 48;
			o += sprintf(o, "shot %s ", file);
			for (j = 0; j < n; j++) o += sprintf(o, "%02x", z[off + j]);
			fprintf(stderr, "%s\n", line);
		}
	}
	free(bmp);
	free(z);
	return 0;
}

static u32 frame_pixel(int x, int y)
{
	const SDL_Color *c = &hw_palette[((const u8 *)screen->pixels)[y * screen->pitch + x]];
	return (u32)c->r << 16 | c->g << 8 | c->b;
}

static u32 top_pixel(int x, int y)
{
	u16 c = ((const u16 *)bgGetGfxPtr(top_bg))[y * DS_W + x];
	return (u32)(c & 31) << 19 | (u32)((c >> 5) & 31) << 11 | (u32)((c >> 10) & 31) << 3;
}

static u32 bottom_pixel(int x, int y)
{
	const SDL_Color *c;
	if (bottom_dark) return 0;                  /* turned dark (the ending's fly-over) */
	c = &hw_palette[bottom[y * DS_W + x]];
	return (u32)c->r << 16 | c->g << 8 | c->b;
}

/* 's': the game's whole frame.  The DS screens are saved with it, as
 * TOPnn.BMP and BOTnn.BMP. */
int port_save_displayed(const char *file)
{
	char name[32];
	const char *num = file + strcspn(file, "0123456789");
	if (screen == NULL) return -1;
	log_bmp(file, screen->w, screen->h, frame_pixel);
	snprintf(name, sizeof(name), "TOP%.2s.BMP", num);
	log_bmp(name, DS_W, DS_H, top_pixel);
	snprintf(name, sizeof(name), "BOT%.2s.BMP", num);
	log_bmp(name, DS_W, DS_H, bottom_pixel);
	return 0;
}
