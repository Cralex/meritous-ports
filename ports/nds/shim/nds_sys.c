/*
 * nds_sys.c - the DSi backend for Meritous (in DSi mode: 133 MHz, 16 MB):
 * start-up, the game's data, timing, buttons and test hooks.  The screens
 * are in nds_video.c.
 *
 * The game draws 640x480 frames, which nds_video.c fits onto the two DS
 * screens.  The data is built into the program (data_pak, as on the
 * GameCube), and fopen() reads it from memory.  Saves go in the folder
 * meritous on the SD card (or a flashcart's card), as normal gzip saves.
 * The music is read from the folder meritous/music on the card, or from
 * an archive built into the DSi-only part of the program (Makefile.nds,
 * MUSIC=rom).
 * Sound is mixed by the shared mixer and streamed through maxmod.
 *
 * The game's main() is compiled as meritous_main() and runs in a thread
 * with a 4 MB stack: it keeps a 640x480 int array (1.2 MB) on the stack.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <malloc.h>
#include <nds.h>
#include <errno.h>
#include <sys/stat.h>
#include <fat.h>
#include <sys/iosupport.h>
#include <maxmod9.h>
#include <zlib.h>

#include "SDL.h"
#include "port.h"
#include "nds_port.h"

#define GAME_STACK (4 * 1024 * 1024)
#define SCRIPT     "TEST.TXT"

int meritous_main(int argc, char **argv);

int nds_test_mode = 0;

/* ------------------------------------------------------------------ */
/* Files: the game's data, linked in by Makefile.nds (the archive written by
 * ports/gamecube/mkpak.py; its numbers are big-endian). */

extern const unsigned char data_pak[];
extern const unsigned char music_pak[] __attribute__((weak));   /* MUSIC=rom */

static unsigned int be32(const unsigned char *p)
{
	return (unsigned int)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static const void *pak_find(const unsigned char *pak, const char *path, size_t *size)
{
	unsigned int n, i;
	const unsigned char *e;

	if (pak == NULL || memcmp(pak, "MPAK", 4) != 0) return NULL;
	while (path[0] == '.' && path[1] == '/') path += 2;
	n = be32(pak + 4);
	for (i = 0, e = pak + 8; i < n; i++, e += 72) {
		if (strcmp((const char *)e, path) == 0) {
			if (size) *size = be32(e + 68);
			return pak + be32(e + 64);
		}
	}
	return NULL;
}

/* A file of the game's data.  The music's archive is in the DSi-only part
 * of the program, which is loaded only in DSi mode. */
static const void *data_find(const char *path, size_t *size)
{
	const void *p = pak_find(data_pak, path, size);
	if (p == NULL && isDSiMode()) p = pak_find(music_pak, path, size);
	return p;
}

/* The save folder: meritous on the DSi's SD card, else on the card of a
 * flashcart (libfat's sd: and fat:).  A folder of its own, since a DS's
 * games usually share one.  Empty if there's nowhere to save. */
static char save_dir[32] = "";
static int fat_ok = 0;                  /* libfat found a card */

/* Whether the device a path starts with (sd: or fat:) is mounted.  newlib's
 * mkdir() doesn't check, and reads before its table of devices when it
 * isn't: with only a flashcart's fat:, mkdir("sd:/...") crashed. */
static int mounted(const char *path)
{
	return FindDevice(path) >= 0;
}

static int writable(const char *dir)
{
	char path[64];
	FILE *f;
	snprintf(path, sizeof(path), "%s/.meritous-test", dir);
	f = fopen(path, "wb");
	if (f == NULL) return 0;
	fclose(f);
	remove(path);
	return 1;
}

static void find_save_dir(void)
{
	static const char *const dirs[] = { "sd:/meritous", "fat:/meritous" };
	int i;
	if (!fatInitDefault()) {
		fprintf(stderr, "meritous: no SD card: games can't be saved\n");
		return;
	}
	fat_ok = 1;
	for (i = 0; i < 2; i++) {
		if (!mounted(dirs[i])) continue;
		mkdir(dirs[i], 0777);
		if (writable(dirs[i])) {
			snprintf(save_dir, sizeof(save_dir), "%s", dirs[i]);
			fprintf(stderr, "meritous: saves go in %s\n", save_dir);
			return;
		}
	}
	fprintf(stderr, "meritous: the SD card can't be written to: games can't be saved\n");
}

static int is_data(const char *path)
{
	while (path[0] == '.' && path[1] == '/') path += 2;
	return strncmp(path, "dat/", 4) == 0 || strcmp(path, SCRIPT) == 0;
}

static int save_path(const char *path, char *buf, size_t size)
{
	if (save_dir[0] == 0) return 0;
	while (path[0] == '.' && path[1] == '/') path += 2;
	snprintf(buf, size, "%s/%s", save_dir, path);
	return 1;
}

/* A music file (dat/m/NAME) in the folder meritous/music on the card,
 * which a player can fill with the music the game's licence doesn't let us
 * share (dat/m/README.md).  FAT ignores the names' case. */
static FILE *music_open(const char *path)
{
	static const char *const dirs[] = { "sd:/meritous/music", "fat:/meritous/music" };
	char buf[96];
	FILE *f;
	int i;
	while (path[0] == '.' && path[1] == '/') path += 2;
	if (!fat_ok || strncmp(path, "dat/m/", 6) != 0) return NULL;
	for (i = 0; i < 2; i++) {
		if (!mounted(dirs[i])) continue;
		snprintf(buf, sizeof(buf), "%s/%s", dirs[i], path + 6);
		f = fopen(buf, "rb");
		if (f != NULL) {
			fprintf(stderr, "meritous: music from %s\n", buf);
			return f;
		}
	}
	return NULL;
}

/* fopen() for the game (nds_compat.h): the data from the archive (music
 * from the card first), anything else (the saved game) from the save
 * folder. */
FILE *nds_fopen(const char *path, const char *mode)
{
	char buf[96];
	if (is_data(path)) {
		if (strchr(mode, 'r') && !strchr(mode, '+')) {
			FILE *f = music_open(path);
			if (f != NULL) return f;
		}
		size_t size;
		const void *data = data_find(path, &size);
		if (data != NULL && strstr(path, "dat/m/") != NULL)
			fprintf(stderr, "meritous: music from the ROM: %s\n", path);
		if (data == NULL || strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+')) {
			errno = data == NULL ? ENOENT : EROFS;
			return NULL;
		}
		return fmemopen((void *)data, size, "rb");
	}
	if (!save_path(path, buf, sizeof(buf))) {
		errno = ENOENT;
		return NULL;
	}
	return fopen(buf, mode);
}

/* For the title screen (MERITOUS_SAVE_WARNING): whether there's a save
 * folder.  It's found at start-up. */
const char *port_save_warning(int *changed)
{
	*changed = 0;
	return save_dir[0] ? NULL : "No SD card: no saving.";
}

/* A notice over the frame for three seconds (the progress box's place, so
 * the bottom screen shows it whole: lines of up to 31 characters). */
void DrawRect(int x, int y, int w, int h, unsigned char c);
void draw_text(int x, int y, char *str, Uint8 tcol);
void VideoUpdate(void);

static void show_notice(const char *line1, const char *line2)
{
	nds_notice_frame();
	DrawRect(194, 210, 252, 60, 80);
	DrawRect(196, 212, 248, 56, 20);
	draw_text(320 - (int)strlen(line1) * 4, 224, (char *)line1, 255);
	draw_text(320 - (int)strlen(line2) * 4, 244, (char *)line2, 200);
	VideoUpdate();
	/* Three seconds, taking events meanwhile (a test script's are handled
	 * then; buttons pressed are dropped). */
	{
		SDL_Event e;
		int i;
		for (i = 0; i < 60; i++) {
			SDL_Delay(50);
			while (SDL_PollEvent(&e)) { }
		}
	}
}

/* A save is written under a temporary name and renamed when it's complete,
 * so an interrupted save leaves the previous one (as on the Wii). */
static gzFile writing = NULL;
static char writing_tmp[96], writing_final[96];

gzFile nds_gzopen(const char *path, const char *mode)
{
	char buf[96];
	gzFile f;

	if (!save_path(path, buf, sizeof(buf))) {
		if (strchr(mode, 'w')) show_notice("No SD card was found:", "the game was not saved.");
		return NULL;
	}
	if (!strchr(mode, 'w')) return gzopen(buf, mode);
	snprintf(writing_final, sizeof(writing_final), "%s", buf);
	snprintf(writing_tmp, sizeof(writing_tmp), "%s.new", buf);
	f = gzopen(writing_tmp, mode);
	if (f == NULL) show_notice("The SD card can't be written:", "the game was not saved.");
	writing = f;
	return f;
}

int nds_gzclose(gzFile f)
{
	int r = gzclose(f);
	if (f != NULL && f == writing) {
		writing = NULL;
		if (r == Z_OK) {
			remove(writing_final);
			if (rename(writing_tmp, writing_final) != 0) r = Z_ERRNO;
		}
		if (r != Z_OK) {
			remove(writing_tmp);
			show_notice("The SD card can't be written:", "the game was not saved.");
		} else {
			fprintf(stderr, "saved to %s\n", writing_final);
		}
	}
	return r;
}

/* ------------------------------------------------------------------ */
/* Timing: calico's tick counter (2^24 / 64 Hz). */

static u64 start_ticks;

u64 nds_usec(void)
{
	return (tickGetCount() - start_ticks) * 1000000ULL / TICK_FREQ;
}

Uint32 SDL_GetTicks(void)
{
	return (Uint32)(nds_usec() / 1000);
}

/* Time spent waiting, for the statistics (see nds_stats). */
u64 nds_sleep_us = 0;

void SDL_Delay(Uint32 ms)
{
	u64 t0 = nds_usec();
	if (ms > 0) threadSleep(ms * 1000);
	nds_sleep_us += nds_usec() - t0;
}

/* ------------------------------------------------------------------ */
/* Start-up */

static void *game_thread_stack;
static Thread game_thread;

static int game_main(void *arg)
{
	static char *argv[] = { "meritous", NULL };
	(void)arg;
	return meritous_main(1, argv);
}

static void report_exit(void)
{
	fprintf(stderr, "meritous: exit\n");
}

int main(int argc, char **argv)
{

	start_ticks = tickGetCount();
	consoleDebugInit(DebugDevice_NOCASH);      /* stderr: the emulator's log */
	setCpuClock(true);                         /* 133 MHz on a DSi */
	fprintf(stderr, "meritous: starting, %s mode, %s\n", isDSiMode() ? "DSi" : "DS",
	        (REG_SCFG_CLK & 1) ? "CPU at 133 MHz" : "CPU at 67 MHz");

	(void)argc; (void)argv;
	/* A DS, or a DSi or 3DS running the game in DS mode (as some flashcarts
	 * do), has 4 MB of memory and a 67 MHz CPU: the game needs DSi mode. */
	if (!isDSiMode()) {
		fprintf(stderr, "meritous: DS mode: the game needs DSi mode\n");
		consoleDemoInit();             /* stdout and stderr go to the screen */
		printf("\n\n  Meritous needs a DSi or 3DS,\n  started in DSi mode.\n\n"
		       "  On a DS, or started in DS mode,\n  there isn't enough memory.\n\n"
		       "  Start it from the DSi's menu,\n  TWiLight Menu++ or Unlaunch.\n");
		for (;;) swiWaitForVBlank();
	}
	nds_test_mode = data_find(SCRIPT, NULL) != NULL;
	atexit(report_exit);
	/* Closing the lid pauses the game rather than putting the console to
	 * sleep (lid_pause): in melonDS, opening the lid again within about
	 * half a second of closing it could leave calico's sleep never waking. */
	pmSetSleepAllowed(false);
	nds_video_init();
	find_save_dir();

	game_thread_stack = memalign(8, GAME_STACK);
	if (game_thread_stack == NULL) {
		fprintf(stderr, "meritous: no memory for the game's stack\n");
		for (;;) swiWaitForVBlank();
	}
	threadPrepare(&game_thread, game_main, NULL, (u8 *)game_thread_stack + GAME_STACK, MAIN_THREAD_PRIO + 1);
	threadAttachLocalStorage(&game_thread, NULL);
	threadStart(&game_thread);
	fprintf(stderr, "meritous: game thread started\n");
	exit(threadJoin(&game_thread));
}

void SDL_Quit(void)
{
}

/* ------------------------------------------------------------------ */
/* Sound: the shared mixer's output (16-bit stereo, 22050 Hz), streamed
 * through maxmod, whose ARM7 side plays it.  maxmod calls fill_stream from
 * a thread of its own, above the game's priority, whenever its buffer
 * needs more; a mutex keeps it and the game apart. */

static Mutex audio_mutex;
static int audio_running = 0;

static volatile int lid_closed = 0;      /* silence while the game is paused for the lid */

static mm_word fill_stream(mm_word length, mm_addr dest, mm_stream_formats format)
{
	static int started = 0;
	(void)format;
	if (!started) {
		started = 1;
		fprintf(stderr, "meritous: sound streaming (%lu samples at a time)\n", (unsigned long)length);
	}
	if (lid_closed) {
		memset(dest, 0, length * 4);            /* 16-bit stereo */
		return length;
	}
	mutexLock(&audio_mutex);
	port_mix(dest, length);
	mutexUnlock(&audio_mutex);
	return length;
}

int port_audio_start(int *rate, int *stereo16)
{
	mm_ds_system sys;
	mm_stream stream;

	memset(&sys, 0, sizeof(sys));             /* no soundbank: only the stream */
	mmInit(&sys);
	memset(&stream, 0, sizeof(stream));
	stream.sampling_rate = NDS_MIX_RATE;
	stream.buffer_length = 1600;              /* about 73 ms */
	stream.callback = fill_stream;
	stream.format = MM_STREAM_16BIT_STEREO;
	stream.minus_thread_prio = -(MAIN_THREAD_PRIO - 1);
	mmStreamOpen(&stream);
	audio_running = 1;
	*rate = NDS_MIX_RATE;
	*stereo16 = 1;
	return 1;
}

void port_audio_stop(void)
{
	if (audio_running) mmStreamClose();
	audio_running = 0;
}
void port_audio_pump(void) { }
void port_audio_lock(void) { if (audio_running) mutexLock(&audio_mutex); }
void port_audio_unlock(void) { if (audio_running) mutexUnlock(&audio_mutex); }

/* ------------------------------------------------------------------ */
/* Input: the buttons act as keys, laid out as on the GameCube:
 *
 *   D-pad            arrow keys
 *   A, R             Space   (charge the PSI circuit, menu select)
 *   B                Enter   (activate, read, confirm)
 *   X, Select        Tab     (map)
 *   Y                H       (help)
 *   Start            Esc     (quit prompt, close map or help)
 *   L                P       (pause)
 */

enum { V_UP, V_DOWN, V_LEFT, V_RIGHT, V_SPACE, V_ENTER, V_TAB, V_HELP, V_ESC, V_PAUSE, V_COUNT };

static const SDLKey vkey_sym[V_COUNT] = {
	SDLK_UP, SDLK_DOWN, SDLK_LEFT, SDLK_RIGHT, SDLK_SPACE,
	SDLK_RETURN, SDLK_TAB, SDLK_h, SDLK_ESCAPE, SDLK_p
};
static const u32 vkey_mask[V_COUNT] = {
	KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_A | KEY_R,
	KEY_B, KEY_X | KEY_SELECT, KEY_Y, KEY_START, KEY_L
};
static int vkey_down[V_COUNT];

static void check_exit(void)
{
	if (!pmMainLoop()) {
		fprintf(stderr, "meritous: asked to exit (power button or reset keys)\n");
		exit(0);
	}
}

/* While the lid is closed: the game waits here, so it's paused, with the
 * backlights off and the sound silent (fill_stream), until the lid opens.
 * The console doesn't sleep (see main), so this uses more power than
 * sleeping, but nothing can keep it from waking. */
static void lid_pause(void)
{
	fprintf(stderr, "meritous: lid closed, paused\n");
	lid_closed = 1;
	powerOff(PM_BACKLIGHT_TOP | PM_BACKLIGHT_BOTTOM);
	do {
		threadWaitForVBlank();
		scanKeys();
		check_exit();
	} while (keysHeld() & KEY_LID);
	powerOn(PM_BACKLIGHT_TOP | PM_BACKLIGHT_BOTTOM);
	lid_closed = 0;
	fprintf(stderr, "meritous: lid opened\n");
}

void port_input_poll(void)
{
	u32 held;
	int i;
	scanKeys();
	held = keysHeld();
	/* Once a frame: calico says when the program should end (the DSi's
	 * power button, or L+R+Start+Select), which it must do within about a
	 * second; and a closed lid pauses the game until it's opened. */
	check_exit();
	if (held & KEY_LID) {
		lid_pause();
		held = keysHeld();
	}
	for (i = 0; i < V_COUNT; i++) {
		int now = (held & vkey_mask[i]) != 0;
		if (now != vkey_down[i]) {
			vkey_down[i] = now;
			port_push_key(vkey_sym[i], now);
		}
	}
}

/* ------------------------------------------------------------------ */
/* Test hooks: a test build has TEST.TXT in its file system. */

const char *port_test_script(void)
{
	return nds_test_mode ? SCRIPT : NULL;
}

/* The heap's bounds, set by calico's start-up code. */
extern char *fake_heap_start, *fake_heap_end;

/* 'm': memory.  'p': where the time went since the last 'p'.  'R': as if
 * the power button had been pressed (pmPrepareToReset), to check the game
 * exits. */
void port_test_command(char cmd, int arg)
{
	(void)arg;
	if (cmd == 'R') pmPrepareToReset();
	if (cmd == 'm') {
		struct mallinfo mi = mallinfo();
		char *brk = sbrk(0);
		fprintf(stderr, "memory: %d KB allocated; %d KB free in the heap and %d KB never claimed (heap %p-%p, %d KB)\n",
		        mi.uordblks / 1024, mi.fordblks / 1024, (int)(fake_heap_end - brk) / 1024,
		        fake_heap_start, fake_heap_end, (int)(fake_heap_end - fake_heap_start) / 1024);
	}
	if (cmd == 'p') nds_stats_log();
}
