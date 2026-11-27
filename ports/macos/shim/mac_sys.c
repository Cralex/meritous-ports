/*
 * mac_sys.c - classic Mac OS system layer for Meritous: Toolbox start-up,
 * file paths, the log file, keyboard input, timing, test hooks and
 * shutdown.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <Quickdraw.h>
#include <Fonts.h>
#include <Windows.h>
#include <Menus.h>
#include <TextEdit.h>
#include <Dialogs.h>
#include <Events.h>
#include <Processes.h>
#include <Files.h>
#include <MacMemory.h>

#include "SDL.h"
#include "SDL_mixer.h"
#include "port.h"
#include "mac.h"

/* Not declared by Retro68's headers; both are in InterfaceLib. */
typedef struct { UInt32 hi, lo; } mac_wide;
extern pascal void Microseconds(mac_wide *t);
extern pascal OSErr HSetVol(ConstStringPtr name, short vref, long dir);

#define LOG_FILE    "MERITOUS.LOG"
#define SCRIPT_FILE "TEST.TXT"

int mac_test_mode = 0;
static int started = 0;
static int shut_down = 0;

/* ------------------------------------------------------------------ */
/* Start-up: the Toolbox, and the game's folder as the default directory,
 * so that relative paths find the data however the game was launched. */

static void early_init(void)
{
	static int done = 0;
	ProcessSerialNumber psn;
	ProcessInfoRec info;
	FSSpec spec;
	int i;

	if (done) return;
	done = 1;

	MaxApplZone();
	for (i = 0; i < 8; i++) MoreMasters();
	InitGraf(&qd.thePort);
	InitFonts();
	InitWindows();
	InitMenus();
	TEInit();
	InitDialogs(NULL);
	InitCursor();
	FlushEvents(everyEvent, 0);

	memset(&info, 0, sizeof(info));
	info.processInfoLength = sizeof(info);
	info.processAppSpec = &spec;
	if (GetCurrentProcess(&psn) == noErr && GetProcessInformation(&psn, &info) == noErr)
		HSetVol(NULL, spec.vRefNum, spec.parID);
}

static void constructor_init(void) __attribute__((constructor));
static void constructor_init(void) { early_init(); }

/* ------------------------------------------------------------------ */
/* Paths (mac_compat.h): "dat/i/title.png" -> ":dat:i:title.png" */

static const char *mac_path(const char *path, char *buf, size_t size)
{
	size_t i = 0;
	if (strchr(path, '/') == NULL) return path;
	while (path[0] == '.' && path[1] == '/') path += 2;
	while (*path == '/') path++;
	buf[i++] = ':';
	for (; *path && i < size - 1; path++) buf[i++] = *path == '/' ? ':' : *path;
	buf[i] = 0;
	return buf;
}

FILE *mac_fopen(const char *path, const char *mode)
{
	char buf[256];
	early_init();
	return fopen(mac_path(path, buf, sizeof(buf)), mode);
}

FILE *mac_freopen(const char *path, const char *mode, FILE *f)
{
	char buf[256];
	early_init();
	return freopen(mac_path(path, buf, sizeof(buf)), mode, f);
}

#include <zlib.h>
gzFile mac_gzopen(const char *path, const char *mode)
{
	char buf[256];
	early_init();
	return gzopen(mac_path(path, buf, sizeof(buf)), mode);
}

/* rand() for the game (mac_compat.h).  Checking the sound queue costs a
 * call to Microseconds, so only every 1024th call does it. */
int mac_rand(void)
{
	static unsigned int n = 0;
	if ((++n & 1023) == 0) port_audio_pump();
	return rand();
}

/* ------------------------------------------------------------------ */
/* Keyboard: GetKeys() gives the state of every key; changes between polls
 * become key events.  Mac virtual key codes -> SDL keys.  The keypad's
 * 8/4/6/2 also move, like the arrows. */

static const unsigned short key_map[128] = {
	[0x00] = SDLK_a, [0x01] = SDLK_s, [0x02] = SDLK_d, [0x03] = SDLK_f,
	[0x04] = SDLK_h, [0x05] = SDLK_g, [0x06] = SDLK_z, [0x07] = SDLK_x,
	[0x08] = SDLK_c, [0x09] = SDLK_v, [0x0B] = SDLK_b, [0x0C] = SDLK_q,
	[0x0D] = SDLK_w, [0x0E] = SDLK_e, [0x0F] = SDLK_r, [0x10] = SDLK_y,
	[0x11] = SDLK_t, [0x12] = SDLK_1, [0x13] = SDLK_2, [0x14] = SDLK_3,
	[0x15] = SDLK_4, [0x16] = SDLK_6, [0x17] = SDLK_5, [0x18] = SDLK_EQUALS,
	[0x19] = SDLK_9, [0x1A] = SDLK_7, [0x1B] = SDLK_MINUS, [0x1C] = SDLK_8,
	[0x1D] = SDLK_0, [0x1E] = SDLK_RIGHTBRACKET, [0x1F] = SDLK_o,
	[0x20] = SDLK_u, [0x21] = SDLK_LEFTBRACKET, [0x22] = SDLK_i,
	[0x23] = SDLK_p, [0x24] = SDLK_RETURN, [0x25] = SDLK_l, [0x26] = SDLK_j,
	[0x27] = SDLK_QUOTE, [0x28] = SDLK_k, [0x29] = SDLK_SEMICOLON,
	[0x2A] = SDLK_BACKSLASH, [0x2B] = SDLK_COMMA, [0x2C] = SDLK_SLASH,
	[0x2D] = SDLK_n, [0x2E] = SDLK_m, [0x2F] = SDLK_PERIOD,
	[0x30] = SDLK_TAB, [0x31] = SDLK_SPACE, [0x32] = SDLK_BACKQUOTE,
	[0x33] = SDLK_BACKSPACE, [0x35] = SDLK_ESCAPE,
	[0x38] = SDLK_LSHIFT, [0x3A] = SDLK_LALT, [0x3B] = SDLK_LCTRL,
	[0x4C] = SDLK_RETURN,                         /* keypad Enter */
	[0x5B] = SDLK_UP, [0x54] = SDLK_DOWN, [0x56] = SDLK_LEFT, [0x58] = SDLK_RIGHT,
	[0x7A] = SDLK_F1, [0x78] = SDLK_F2, [0x63] = SDLK_F3, [0x76] = SDLK_F4,
	[0x60] = SDLK_F5, [0x61] = SDLK_F6, [0x62] = SDLK_F7, [0x64] = SDLK_F8,
	[0x65] = SDLK_F9, [0x6D] = SDLK_F10, [0x67] = SDLK_F11, [0x6F] = SDLK_F12,
	[0x73] = SDLK_HOME, [0x77] = SDLK_END, [0x74] = SDLK_PAGEUP,
	[0x79] = SDLK_PAGEDOWN, [0x75] = SDLK_DELETE,
	[0x7B] = SDLK_LEFT, [0x7C] = SDLK_RIGHT, [0x7D] = SDLK_DOWN, [0x7E] = SDLK_UP,
};

#define KEY_COMMAND 0x37
#define KEY_Q       0x0C

static unsigned char keys_before[16];

static int key_is_down(const unsigned char *k, int code)
{
	return (k[code >> 3] >> (code & 7)) & 1;
}

static void push_quit(void)
{
	SDL_Event e;
	memset(&e, 0, sizeof(e));
	e.type = SDL_QUIT;
	port_push_event(&e);
}

/* Lets the system run (cooperative multitasking) and takes the events the
 * game has no use for off the queue.  Command-Q asks the game to quit. */
void mac_poll_os(void)
{
	EventRecord ev;
	while (GetNextEvent(everyEvent, &ev)) {
		if (ev.what == keyDown && (ev.modifiers & cmdKey)
		    && ((ev.message & charCodeMask) == 'q' || (ev.message & charCodeMask) == 'Q'))
			push_quit();
		if (ev.what == updateEvt) {
			BeginUpdate((WindowPtr)ev.message);
			EndUpdate((WindowPtr)ev.message);
		}
	}
}

void port_input_poll(void)
{
	unsigned char now[16];
	int code;

	mac_poll_os();
	GetKeys(now);
	for (code = 0; code < 128; code++) {
		int down = key_is_down(now, code);
		if (down == key_is_down(keys_before, code)) continue;
		if (key_is_down(now, KEY_COMMAND) && down) continue;   /* menu shortcuts */
		if (key_map[code]) port_push_key((SDLKey)key_map[code], down);
	}
	memcpy(keys_before, now, sizeof(now));
}

/* ------------------------------------------------------------------ */
/* Timing */

static unsigned long long microseconds(void)
{
	mac_wide t;
	Microseconds(&t);
	return ((unsigned long long)t.hi << 32) | t.lo;
}

Uint32 SDL_GetTicks(void)
{
	static unsigned long long start = 0;
	unsigned long long now = microseconds();
	if (start == 0) start = now;
	return (Uint32)((now - start) / 1000);
}

/* Busy-waits, feeding the sound: the Mac has no other work for the CPU
 * while the game is in front. */
void SDL_Delay(Uint32 ms)
{
	Uint32 until = SDL_GetTicks() + ms;
	while ((Sint32)(until - SDL_GetTicks()) > 0) port_audio_pump();
}

/* ------------------------------------------------------------------ */
/* Test hooks */

static int script_present(void)
{
	FILE *f = fopen(SCRIPT_FILE, "r");
	if (f == NULL) return 0;
	fclose(f);
	return 1;
}

const char *port_test_script(void)
{
	return mac_test_mode ? SCRIPT_FILE : NULL;
}

/* 'm': memory in the application's partition.
 * 'a': sound buffers queued and played, how often the queue ran dry, and
 *      since the last 'a', the loudest sample mixed and the longest time
 *      between top-ups of the queue. */
void port_test_command(char cmd, int arg)
{
	(void)arg;
	if (cmd == 'a')
	{
		fprintf(stderr, "audio: %lu buffers queued, %lu played, %lu underruns, "
		        "peak level %d, longest gap %lu ms\n",
		        mac_audio_sent(), mac_audio_finished(), mac_audio_underruns,
		        mac_audio_peak, mac_audio_max_gap);
		mac_audio_peak = 0;
		mac_audio_max_gap = 0;
	}
	if (cmd == 'm')
		fprintf(stderr, "memory: %ld KB free, largest block %ld KB\n",
		        (long)FreeMem() / 1024, (long)MaxBlock() / 1024);
}

/* ------------------------------------------------------------------ */
/* Start-up and shutdown */

#define ALERT_CANT_SAVE 128     /* meritous.r: 1 = Play Anyway, 2 = Quit */

/* The game saves into its own folder and says nothing if that fails, so
 * warn before it starts if the folder can't be written to (a CD, a locked
 * disk, a read-only shared volume).  Returns the File Manager's error. */
static OSErr check_writable(void)
{
	static const unsigned char name[] = "\x13Meritous write test";   /* Pascal string */
	OSErr err = HCreate(0, 0, name, 'MRTS', 'temp');
	if (err == noErr || err == dupFNErr) {
		HDelete(0, 0, name);
		return noErr;
	}
	return err;
}

void mac_sys_start(void)
{
	OSErr err;

	if (started) return;
	started = 1;
	early_init();
	mac_test_mode = script_present();
	err = check_writable();
	if (err != noErr && !mac_test_mode) {
		if (CautionAlert(ALERT_CANT_SAVE, NULL) == 2) exit(0);
	}
	/* The log is only kept for scripted tests; otherwise stderr goes
	 * nowhere. */
	if (mac_test_mode && freopen(LOG_FILE, "w", stderr) != NULL)
		setvbuf(stderr, NULL, _IONBF, 0);
	if (err != noErr) fprintf(stderr, "The game's folder can't be written to (error %d)\n", (int)err);
	GetKeys(keys_before);
	atexit(mac_shutdown);
	SDL_GetTicks();
}

void mac_shutdown(void)
{
	if (shut_down) return;
	shut_down = 1;
	Mix_CloseAudio();
	mac_audio_shutdown();
	mac_video_shutdown();
	fflush(stderr);
	/* An unattended test run ends by switching the Mac off, so that the
	 * emulator exits and its disk is left clean. */
	if (mac_test_mode) ShutDwnPower();
}

void SDL_Quit(void)
{
	mac_shutdown();
}
