/*
 * lu_sys.c - the libultra build of the N64 port (personal use only; see
 * ports/n64/libultra/README.md): start-up, the game's data, newlib's
 * system calls, timing, the controllers and test hooks.  The screen is
 * in lu_video.c; the sound and saving are n64_audio.c and n64_save.c, on
 * lu_dragon.c.
 *
 * Start-up (lu_entry.s, then boot()): libultra starts an idle thread,
 * which starts the VI manager, the AI's thread (lu_dragon.c) and the
 * game's thread, and then idles.  The game runs on its thread as it does
 * on libdragon's main program, mixing the sound itself (port_audio_pump).
 *
 * The game's data (dat/) is an archive in the ROM after the program
 * (mkarchive.py), read by DMA through newlib's open() and read(), so the
 * game's fopen() works as it is.  newlib's output to stderr goes to the
 * IS-Viewer, which emulators print.
 */
/* libultra's headers first: its controller data has a field named
 * errno, which newlib's <errno.h> makes a macro (see pad_error). */
#include "lu.h"
#include "lu_dragon.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <malloc.h>
#include <sys/stat.h>
#include <sys/times.h>
#include <sys/time.h>

#include "SDL.h"
#include "port.h"
#include "n64.h"
#include "keynames.h"
#include "savedelta.h"

#define SCRIPT     "TEST.TXT"
#define STACK_SIZE (256 * 1024)
#define STACK_FILL 0x5A5A5A5Au

int meritous_main(int argc, char **argv);

int n64_test_mode = 0;

extern char _gp[];

void lu_start_thread(OSThread *t, OSId id, void (*entry)(void *), void *stack_top, OSPri pri)
{
	osCreateThread(t, id, entry, NULL, stack_top, pri);
	t->context.gp = (u64)(s32)(u32)_gp;
	osStartThread(t);
}

/* ------------------------------------------------------------------ */
/* The IS-Viewer: text written to the cartridge bus at 0x13FF0020, its
 * length then to 0x13FF0014.  On a cartridge without one, the writes go
 * nowhere. */

#define ISV_BASE 0x13FF0000u
#define ISV_MAX  0x200

static void isv_write(const char *s, int n)
{
	while (n > 0) {
		int len = n < ISV_MAX ? n : ISV_MAX, i;
		for (i = 0; i < len; i += 4) {
			u32 w = 0;
			int j;
			for (j = 0; j < 4; j++) w = w << 8 | (i + j < len ? (u8)s[i + j] : 0);
			io_write(ISV_BASE + 0x20 + i, w);
		}
		io_write(ISV_BASE + 0x14, len);
		s += len;
		n -= len;
	}
}

/* ------------------------------------------------------------------ */
/* The game's data: an archive in the ROM (mkarchive.py):
 *
 *     "MRTA", the number of files
 *     for each: its name (56 bytes), offset from the archive's start, size
 *     the files, each at an 8-byte boundary */

extern char _datRomStart[];        /* lu.ld: where the archive is in the ROM */
#define ROM_BASE 0x10000000u       /* the ROM on the cartridge bus */

struct arc_entry { char name[56]; u32 offset, size; };
static struct arc_entry *arc;
static int arc_count;

/* Reads ROM bytes by DMA, through a buffer for the alignment the PI
 * needs (8 bytes in RAM, 2 on the cartridge, even lengths). */
static u64 bounce[1024];             /* 8 KB */

static void rom_read(u32 rom, void *dst, u32 len)
{
	u8 *d = dst;
	while (len > 0) {
		u32 start = rom & ~1u, skip = rom - start;
		u32 n = len < sizeof(bounce) - skip ? len : sizeof(bounce) - skip;
		u32 dma = (skip + n + 1) & ~1u;
		osInvalDCache(bounce, sizeof(bounce));
		dma_read_raw_async(bounce, ROM_BASE + start, dma);
		dma_wait();
		memcpy(d, (u8 *)bounce + skip, n);
		d += n; rom += n; len -= n;
	}
}

static int arc_init(void)
{
	u32 head[2];
	u32 base = (u32)_datRomStart;
	rom_read(base, head, 8);
	if (head[0] != 0x4D525441u) return 0;          /* "MRTA" */
	arc_count = head[1];
	arc = malloc(arc_count * sizeof(*arc));
	if (arc == NULL) return 0;
	rom_read(base + 8, arc, arc_count * sizeof(*arc));
	return 1;
}

static struct arc_entry *arc_find(const char *path)
{
	int i;
	while (path[0] == '.' && path[1] == '/') path += 2;
	for (i = 0; i < arc_count; i++)
		if (strcmp(arc[i].name, path) == 0) return &arc[i];
	return NULL;
}

/* ------------------------------------------------------------------ */
/* newlib's system calls */

#define MAX_FILES 16
static struct { struct arc_entry *e; u32 pos; } files[MAX_FILES];

int open(const char *path, int flags, ...)
{
	struct arc_entry *e;
	int fd;
	if ((flags & 3) != 0) { errno = EROFS; return -1; }   /* read-only */
	e = arc_find(path);
	if (e == NULL) { errno = ENOENT; return -1; }
	for (fd = 3; fd < MAX_FILES; fd++)
		if (files[fd].e == NULL) {
			files[fd].e = e;
			files[fd].pos = 0;
			return fd;
		}
	errno = EMFILE;
	return -1;
}

int close(int fd)
{
	if (fd >= 3 && fd < MAX_FILES) files[fd].e = NULL;
	return 0;
}

int read(int fd, void *buf, size_t n)
{
	struct arc_entry *e;
	if (fd < 3 || fd >= MAX_FILES || (e = files[fd].e) == NULL) { errno = EBADF; return -1; }
	if (files[fd].pos >= e->size) return 0;
	if (n > e->size - files[fd].pos) n = e->size - files[fd].pos;
	rom_read((u32)_datRomStart + e->offset + files[fd].pos, buf, n);
	files[fd].pos += n;
	return n;
}

int write(int fd, const void *buf, size_t n)
{
	if (fd == 1 || fd == 2) {
		isv_write(buf, n);
		return n;
	}
	errno = EBADF;
	return -1;
}

off_t lseek(int fd, off_t off, int whence)
{
	struct arc_entry *e;
	off_t pos;
	if (fd < 3 || fd >= MAX_FILES || (e = files[fd].e) == NULL) { errno = EBADF; return -1; }
	pos = whence == SEEK_SET ? off : whence == SEEK_CUR ? (off_t)files[fd].pos + off : (off_t)e->size + off;
	if (pos < 0) { errno = EINVAL; return -1; }
	files[fd].pos = pos;
	return pos;
}

int fstat(int fd, struct stat *st)
{
	memset(st, 0, sizeof(*st));
	if (fd < 3) { st->st_mode = S_IFCHR; return 0; }
	if (fd >= MAX_FILES || files[fd].e == NULL) { errno = EBADF; return -1; }
	st->st_mode = S_IFREG;
	st->st_size = files[fd].e->size;
	return 0;
}

int stat(const char *path, struct stat *st)
{
	struct arc_entry *e = arc_find(path);
	memset(st, 0, sizeof(*st));
	if (e == NULL) { errno = ENOENT; return -1; }
	st->st_mode = S_IFREG;
	st->st_size = e->size;
	return 0;
}

int isatty(int fd) { return fd < 3; }

/* The heap runs from the end of the program to the framebuffers
 * (lu_video.c), which are at the top of memory. */
extern char end[];
extern char *lu_heap_limit;
static char *heap_top = NULL;

void *sbrk(ptrdiff_t incr)
{
	char *old;
	if (heap_top == NULL) heap_top = (char *)(((u32)end + 15) & ~15u);
	if (heap_top + incr > lu_heap_limit || heap_top + incr < end) {
		errno = ENOMEM;
		return (void *)-1;
	}
	old = heap_top;
	heap_top += incr;
	return old;
}

void _exit(int status)
{
	(void)status;
	for (;;) { }
}

int kill(int pid, int sig) { (void)pid; (void)sig; errno = EINVAL; return -1; }
int getpid(void) { return 1; }
int link(const char *a, const char *b) { (void)a; (void)b; errno = EROFS; return -1; }
int unlink(const char *a) { (void)a; errno = EROFS; return -1; }
clock_t times(struct tms *t) { memset(t, 0, sizeof(*t)); return (clock_t)-1; }

int gettimeofday(struct timeval *tv, void *tz)
{
	uint64_t us = TICKS_TO_US(get_ticks());
	(void)tz;
	tv->tv_sec = us / 1000000;
	tv->tv_usec = us % 1000000;
	return 0;
}

/* ------------------------------------------------------------------ */
/* Files: fopen() for the game (n64_compat.h).  Nothing can be written;
 * saved games go in the cartridge's SRAM (n64_save.c). */

FILE *n64_fopen(const char *path, const char *mode)
{
	if (strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+')) {
		errno = EROFS;
		return NULL;
	}
	while (path[0] == '.' && path[1] == '/') path += 2;
	if (strncmp(path, "dat/", 4) != 0 && strcmp(path, SCRIPT) != 0) {
		errno = ENOENT;           /* such as the saved game */
		return NULL;
	}
	return fopen(path, mode);
}

/* ------------------------------------------------------------------ */
/* Timing: the CPU's counter.  SDL_Delay waits keeping the sound fed. */

static uint64_t start_ticks;

Uint32 SDL_GetTicks(void)
{
	return (Uint32)TICKS_TO_MS(get_ticks() - start_ticks);
}

uint64_t n64_ticks_video = 0, n64_ticks_mix = 0, n64_ticks_delay = 0;

void SDL_Delay(Uint32 ms)
{
	uint64_t t0 = get_ticks(), until = t0 + TICKS_FROM_MS((uint64_t)ms), now;
	while ((now = get_ticks()) < until)
		n64_audio_pump_within(until - now);
	n64_ticks_delay += get_ticks() - t0;
}

void lu_wait(OSMesgQueue *q)
{
	while (osRecvMesg(q, NULL, OS_MESG_NOBLOCK) != 0)
		n64_audio_pump_within(TICKS_FROM_MS(1));
}

/* ------------------------------------------------------------------ */
/* Start-up */

u64 lu_boot_stack[1024];             /* lu_entry.s */

static OSThread idle_thread, game_thread;
static u64 idle_stack[1024];
static u64 game_stack[STACK_SIZE / 8];

static OSMesgQueue si_queue;
static OSMesg si_msg;
static OSContStatus cont_status[MAXCONTROLLERS];
static OSContPad cont_pad[MAXCONTROLLERS];

static void report_exit(void)
{
	fprintf(stderr, "meritous: exit\n");
}

static void game_main(void *arg)
{
	static char *argv[] = { "meritous", NULL };
	u8 pattern;
	u32 *p;
	(void)arg;

	start_ticks = get_ticks();
	lu_video_early();
	for (p = (u32 *)game_stack; p < (u32 *)game_stack + STACK_SIZE / 4 - 1024; p++) *p = STACK_FILL;
	if (osMemSize < 0x800000) {
		fprintf(stderr, "meritous: no Expansion Pak\n");
		for (;;) { }
	}
	if (!arc_init()) {
		fprintf(stderr, "meritous: the game's data wasn't found in the ROM\n");
		for (;;) { }
	}
	osCreateMesgQueue(&si_queue, &si_msg, 1);
	osSetEventMesg(OS_EVENT_SI, &si_queue, NULL);
	osContInit(&si_queue, &pattern, cont_status);
	n64_test_mode = arc_find(SCRIPT) != NULL;
	atexit(report_exit);
	n64_video_init();
	fprintf(stderr, "meritous: starting, %lu KB of RAM (libultra)\n", (unsigned long)osMemSize / 1024);
	exit(meritous_main(1, argv));
}

static void idle_main(void *arg)
{
	(void)arg;
	osCreateViManager(OS_PRIORITY_VIMGR);
	lu_dragon_init();
	lu_start_thread(&game_thread, 3, game_main, game_stack + STACK_SIZE / 8, LU_PRI_GAME);
	osSetThreadPri(NULL, OS_PRIORITY_IDLE);
	for (;;) { }
}

/* From lu_entry.s, on lu_boot_stack. */
void boot(void)
{
	osInitialize();
	lu_start_thread(&idle_thread, 1, idle_main, idle_stack + 1024, LU_PRI_IDLE);
}

void SDL_Quit(void)
{
}

/* ------------------------------------------------------------------ */
/* Input: the controllers act as keys, laid out as on the other consoles:
 *
 *   Control stick / D-pad  arrow keys
 *   A, Z                   Space   (charge the PSI circuit, menu select)
 *   B                      Enter   (activate, read, confirm)
 *   R                      Tab     (map)
 *   C-Up                   H       (help)
 *   Start                  Esc     (quit prompt, close map or help)
 *   L                      P       (pause)
 */

enum { V_UP, V_DOWN, V_LEFT, V_RIGHT, V_SPACE, V_ENTER, V_TAB, V_HELP, V_ESC, V_PAUSE, V_COUNT };

static const SDLKey vkey_sym[V_COUNT] = {
	SDLK_UP, SDLK_DOWN, SDLK_LEFT, SDLK_RIGHT, SDLK_SPACE,
	SDLK_RETURN, SDLK_TAB, SDLK_h, SDLK_ESCAPE, SDLK_p
};

static int vkey_down[V_COUNT];
static int pads_connected = 1;

#pragma push_macro("errno")
#undef errno
static int pad_error(const OSContPad *p) { return p->errno; }
#pragma pop_macro("errno")

static int axis_on(int value, int was_on)
{
	return was_on ? value > 20 : value > 40;
}

void port_input_poll(void)
{
	int now[V_COUNT];
	int i, connected = 0;

	memset(now, 0, sizeof(now));
	osContStartReadData(&si_queue);
	lu_wait(&si_queue);
	osContGetReadData(cont_pad);
	for (i = 0; i < MAXCONTROLLERS; i++) {
		OSContPad *in = &cont_pad[i];
		u16 b = in->button;
		if (pad_error(in) != 0) continue;
		connected++;
		now[V_UP]    |= (b & U_JPAD) || axis_on(in->stick_y, vkey_down[V_UP]);
		now[V_DOWN]  |= (b & D_JPAD) || axis_on(-in->stick_y, vkey_down[V_DOWN]);
		now[V_LEFT]  |= (b & L_JPAD) || axis_on(-in->stick_x, vkey_down[V_LEFT]);
		now[V_RIGHT] |= (b & R_JPAD) || axis_on(in->stick_x, vkey_down[V_RIGHT]);
		now[V_SPACE] |= (b & (A_BUTTON | Z_TRIG)) != 0;
		now[V_ENTER] |= (b & B_BUTTON) != 0;
		now[V_TAB]   |= (b & R_TRIG) != 0;
		now[V_HELP]  |= (b & U_CBUTTONS) != 0;
		now[V_ESC]   |= (b & START_BUTTON) != 0;
		now[V_PAUSE] |= (b & L_TRIG) != 0;
	}
	pads_connected = connected;
	for (i = 0; i < V_COUNT; i++) {
		now[i] = now[i] != 0;
		if (now[i] != vkey_down[i]) {
			vkey_down[i] = now[i];
			port_push_key(vkey_sym[i], now[i]);
		}
	}
}

const char *port_controller_warning(void)
{
	if (n64_test_mode) return NULL;
	return pads_connected ? NULL : "No controller: connect one to continue.";
}

char *port_key_text(int which)
{
	switch (which) {
	case PORT_KEY_ACTIVATE:   return "B";
	case PORT_KEY_HELP:       return "C-Up";
	case PORT_TXT_TELEPORT_1: return "Use the D-pad to locate a checkpoint. Press B to";
	case PORT_TXT_TELEPORT_2: return "teleport to this checkpoint. Press Start or R once you are done.";
	default:                  return "Press B to confirm.";
	}
}

/* ------------------------------------------------------------------ */
/* Test hooks: a test build has TEST.TXT in its archive. */

const char *port_test_script(void)
{
	return n64_test_mode ? SCRIPT : NULL;
}

extern char _codeStart[];
extern int total_enemies, killed_enemies, total_gems;

/* As in n64_sys.c: 'm' memory, 'a' sound, 'p' time, 'z' the next seed,
 * 'w' save. */
void port_test_command(char cmd, int arg)
{
	if (cmd == 'm') {
		struct mallinfo mi = mallinfo();
		u32 *p = (u32 *)game_stack;
		int program = (int)(end - _codeStart);
		while (*p == STACK_FILL) p++;
		fprintf(stderr, "memory: program %d KB; heap %d KB in use, %d KB claimed (most so far), "
		        "%d KB never claimed; stack %d KB deepest of %d KB; RAM %lu KB\n",
		        program / 1024, mi.uordblks / 1024, mi.arena / 1024,
		        (int)(lu_heap_limit - (char *)sbrk(0)) / 1024,
		        (int)((u32 *)(game_stack + STACK_SIZE / 8) - p) * 4 / 1024, STACK_SIZE / 1024,
		        (unsigned long)osMemSize / 1024);
		fprintf(stderr, "monsters: %d (%d killed); gems lying: %d\n", total_enemies, killed_enemies, total_gems);
		{
			size_t lo = 0, hi = 8u << 20;
			while (hi - lo > 16384) {
				size_t mid = (lo + hi) / 2;
				void *q = malloc(mid);
				if (q != NULL) { free(q); lo = mid; } else hi = mid;
			}
			fprintf(stderr, "memory: the largest free block is about %lu KB\n", (unsigned long)lo / 1024);
		}
	}
	if (cmd == 'r') n64_hw_verify(arg);
	if (cmd == 'z') sd_test_seed((unsigned int)arg);
	if (cmd == 'w') {
		void DoSaveGame(void);
		DoSaveGame();
	}
	if (cmd == 'p') {
		static uint64_t since = 0;
		uint64_t now = get_ticks(), all = now - since;
		fprintf(stderr, "time: %lu ms: screen updates %lu ms, waiting %lu ms, the game %lu ms; "
		        "sound mixing (within those) %lu ms\n",
		        (unsigned long)TICKS_TO_MS(all), (unsigned long)TICKS_TO_MS(n64_ticks_video),
		        (unsigned long)TICKS_TO_MS(n64_ticks_delay),
		        (unsigned long)TICKS_TO_MS(all - n64_ticks_video - n64_ticks_delay),
		        (unsigned long)TICKS_TO_MS(n64_ticks_mix));
		since = now;
		n64_ticks_video = n64_ticks_mix = n64_ticks_delay = 0;
	}
	if (cmd == 'a') {
		fprintf(stderr, "audio: %lu underruns, peak level %d\n", n64_audio_underruns, n64_audio_peak);
		n64_audio_peak = 0;
	}
}
