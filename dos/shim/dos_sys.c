/*
 * dos_sys.c - DOS system layer for Meritous: startup flags, keyboard
 * interrupt handler, SDL events, timing, joystick stubs and shutdown.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <crt0.h>
#include <dpmi.h>
#include <go32.h>
#include <pc.h>

#include "SDL.h"
#include "dos_internal.h"

/* Lock all program memory so the interrupt handlers (keyboard, Sound Blaster)
 * can never touch a page that is not present. */
int _crt0_startup_flags = _CRT0_FLAG_LOCK_MEMORY;

/* Meritous keeps a 640x480 int array (1.2 MB) on the stack in main(). */
unsigned _stklen = 4 * 1024 * 1024;

#define LOG_FILE "MERITOUS.LOG"

static char error_buf[256] = "";
static int sys_started = 0;
static int shut_down = 0;
static int log_active = 0;

void dos_set_error(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(error_buf, sizeof(error_buf), fmt, ap);
	va_end(ap);
}

char *SDL_GetError(void)
{
	return error_buf;
}

int SDL_Init(Uint32 flags)
{
	(void)flags;
	return 0;
}

/* ------------------------------------------------------------------ */
/* Keyboard: an INT 9 handler queues raw scancodes; SDL_PollEvent turns
 * them into key events.  The BIOS handler is not chained, so the BIOS
 * keyboard buffer never fills up and beeps. */

#define KB_RING 256
static volatile unsigned char kb_ring[KB_RING];
static volatile unsigned int kb_head = 0;
static unsigned int kb_tail = 0;
static int kb_installed = 0;
static _go32_dpmi_seginfo kb_old_handler, kb_new_handler;

static void kb_isr(void)
{
	unsigned char sc = inportb(0x60);
	kb_ring[kb_head % KB_RING] = sc;
	kb_head++;
	outportb(0x20, 0x20);
}

static void kb_install(void)
{
	if (kb_installed) return;
	_go32_dpmi_get_protected_mode_interrupt_vector(9, &kb_old_handler);
	kb_new_handler.pm_offset = (unsigned long)kb_isr;
	kb_new_handler.pm_selector = _go32_my_cs();
	if (_go32_dpmi_allocate_iret_wrapper(&kb_new_handler) != 0) return;
	_go32_dpmi_set_protected_mode_interrupt_vector(9, &kb_new_handler);
	kb_installed = 1;
}

static void kb_uninstall(void)
{
	if (!kb_installed) return;
	_go32_dpmi_set_protected_mode_interrupt_vector(9, &kb_old_handler);
	_go32_dpmi_free_iret_wrapper(&kb_new_handler);
	kb_installed = 0;
	/* Throw away anything the BIOS buffered before we took over. */
	while (kbhit()) getkey();
}

/* Set 1 scancodes -> SDL keys.  Numpad keys without the E0 prefix map to
 * the same keys as the cursor block so the numpad also works for moving. */
static const unsigned short key_map[128] = {
	[0x01] = SDLK_ESCAPE,
	[0x02] = SDLK_1, [0x03] = SDLK_2, [0x04] = SDLK_3, [0x05] = SDLK_4,
	[0x06] = SDLK_5, [0x07] = SDLK_6, [0x08] = SDLK_7, [0x09] = SDLK_8,
	[0x0A] = SDLK_9, [0x0B] = SDLK_0, [0x0C] = SDLK_MINUS, [0x0D] = SDLK_EQUALS,
	[0x0E] = SDLK_BACKSPACE, [0x0F] = SDLK_TAB,
	[0x10] = SDLK_q, [0x11] = SDLK_w, [0x12] = SDLK_e, [0x13] = SDLK_r,
	[0x14] = SDLK_t, [0x15] = SDLK_y, [0x16] = SDLK_u, [0x17] = SDLK_i,
	[0x18] = SDLK_o, [0x19] = SDLK_p, [0x1A] = SDLK_LEFTBRACKET,
	[0x1B] = SDLK_RIGHTBRACKET, [0x1C] = SDLK_RETURN, [0x1D] = SDLK_LCTRL,
	[0x1E] = SDLK_a, [0x1F] = SDLK_s, [0x20] = SDLK_d, [0x21] = SDLK_f,
	[0x22] = SDLK_g, [0x23] = SDLK_h, [0x24] = SDLK_j, [0x25] = SDLK_k,
	[0x26] = SDLK_l, [0x27] = SDLK_SEMICOLON, [0x28] = SDLK_QUOTE,
	[0x29] = SDLK_BACKQUOTE, [0x2A] = SDLK_LSHIFT, [0x2B] = SDLK_BACKSLASH,
	[0x2C] = SDLK_z, [0x2D] = SDLK_x, [0x2E] = SDLK_c, [0x2F] = SDLK_v,
	[0x30] = SDLK_b, [0x31] = SDLK_n, [0x32] = SDLK_m, [0x33] = SDLK_COMMA,
	[0x34] = SDLK_PERIOD, [0x35] = SDLK_SLASH, [0x36] = SDLK_RSHIFT,
	[0x38] = SDLK_LALT, [0x39] = SDLK_SPACE,
	[0x3B] = SDLK_F1, [0x3C] = SDLK_F2, [0x3D] = SDLK_F3, [0x3E] = SDLK_F4,
	[0x3F] = SDLK_F5, [0x40] = SDLK_F6, [0x41] = SDLK_F7, [0x42] = SDLK_F8,
	[0x43] = SDLK_F9, [0x44] = SDLK_F10,
	[0x47] = SDLK_HOME, [0x48] = SDLK_UP, [0x49] = SDLK_PAGEUP,
	[0x4B] = SDLK_LEFT, [0x4D] = SDLK_RIGHT,
	[0x4F] = SDLK_END, [0x50] = SDLK_DOWN, [0x51] = SDLK_PAGEDOWN,
	[0x52] = SDLK_INSERT, [0x53] = SDLK_DELETE,
	[0x57] = SDLK_F11, [0x58] = SDLK_F12,
};

static SDLKey translate_key(int extended, int code)
{
	if (extended) {
		switch (code) {
			case 0x1C: return SDLK_RETURN;   /* keypad Enter */
			case 0x1D: return SDLK_RCTRL;
			case 0x38: return SDLK_RALT;
			case 0x35: return SDLK_SLASH;
			case 0x2A: case 0x36: return SDLK_UNKNOWN; /* fake shifts */
		}
	}
	return (SDLKey)key_map[code & 0x7F];
}

#define EVQ 64
static SDL_Event ev_queue[EVQ];
static int ev_head = 0, ev_count = 0;
static unsigned char key_down[2][128];

static void push_event(const SDL_Event *e)
{
	if (ev_count == EVQ) return;
	ev_queue[(ev_head + ev_count) % EVQ] = *e;
	ev_count++;
}

static void process_scancodes(void)
{
	static int extended = 0;
	static int skip = 0;

	while (kb_tail != kb_head) {
		unsigned char sc = kb_ring[kb_tail % KB_RING];
		int code, release;
		SDLKey sym;
		SDL_Event e;

		kb_tail++;
		if (skip > 0) { skip--; continue; }
		if (sc == 0xE0) { extended = 1; continue; }
		if (sc == 0xE1) { skip = 5; continue; }   /* Pause key sequence */

		code = sc & 0x7F;
		release = sc & 0x80;
		sym = translate_key(extended, code);

		/* Typematic repeats are dropped, like SDL 1.2 without key repeat. */
		if (release) {
			if (!key_down[extended][code]) { extended = 0; continue; }
			key_down[extended][code] = 0;
		} else {
			if (key_down[extended][code]) { extended = 0; continue; }
			key_down[extended][code] = 1;
		}
		extended = 0;
		if (sym == SDLK_UNKNOWN) continue;

		memset(&e, 0, sizeof(e));
		e.type = release ? SDL_KEYUP : SDL_KEYDOWN;
		e.key.type = e.type;
		e.key.state = release ? 0 : 1;
		e.key.keysym.scancode = code;
		e.key.keysym.sym = sym;
		push_event(&e);
	}
}

int SDL_PollEvent(SDL_Event *event)
{
	SDL_Event scripted;

	dos_audio_pump();
	process_scancodes();
	if (dos_test_poll(&scripted)) push_event(&scripted);
	if (ev_count == 0) return 0;
	if (event != NULL) {
		*event = ev_queue[ev_head];
		ev_head = (ev_head + 1) % EVQ;
		ev_count--;
	}
	return 1;
}

/* ------------------------------------------------------------------ */
/* Timing */

Uint32 SDL_GetTicks(void)
{
	static int started = 0;
	static uclock_t start;
	uclock_t now = uclock();

	if (!started) {
		start = now;
		started = 1;
	}
	return (Uint32)((unsigned long long)(now - start) * 1000ULL / UCLOCKS_PER_SEC);
}

/* Busy-waits: __dpmi_yield() would release the CPU, but DOSBox then sleeps
 * until the next 18.2 Hz timer tick, which caps the game at 18 fps. */
void dos_idle(void)
{
	dos_audio_pump();
}

void SDL_Delay(Uint32 ms)
{
	Uint32 until = SDL_GetTicks() + ms;
	while ((Sint32)(until - SDL_GetTicks()) > 0) {
		dos_idle();
	}
}

/* ------------------------------------------------------------------ */
/* Joystick: none on DOS. */

int SDL_NumJoysticks(void) { return 0; }
const char *SDL_JoystickName(int index) { (void)index; return NULL; }
SDL_Joystick *SDL_JoystickOpen(int index)
{
	(void)index;
	dos_set_error("No joystick support on DOS");
	return NULL;
}
int SDL_JoystickNumAxes(SDL_Joystick *j) { (void)j; return 0; }
int SDL_JoystickNumButtons(SDL_Joystick *j) { (void)j; return 0; }
int SDL_JoystickNumBalls(SDL_Joystick *j) { (void)j; return 0; }
int SDL_JoystickNumHats(SDL_Joystick *j) { (void)j; return 0; }
void SDL_JoystickUpdate(void) { }
Sint16 SDL_JoystickGetAxis(SDL_Joystick *j, int a) { (void)j; (void)a; return 0; }
Uint8 SDL_JoystickGetButton(SDL_Joystick *j, int b) { (void)j; (void)b; return 0; }

/* ------------------------------------------------------------------ */
/* Startup / shutdown */

static void crash_handler(int sig)
{
	dos_shutdown();
	signal(sig, SIG_DFL);
	raise(sig);
}

/* While the game is in graphics mode, its console output goes to
 * MERITOUS.LOG (stdout is discarded: it only carries joystick chatter).
 * Anything written to stderr is shown on the text screen at exit. */
static void log_start(void)
{
	if (freopen(LOG_FILE, "w", stderr) == NULL) return;
	setvbuf(stderr, NULL, _IONBF, 0);
	freopen("NUL", "w", stdout);
	log_active = 1;
}

static void log_finish(void)
{
	FILE *f;
	char buf[256];
	size_t n, total = 0;

	if (!log_active) return;
	log_active = 0;
	fflush(stderr);
	freopen("CON", "w", stdout);
	freopen("CON", "w", stderr);

	f = fopen(LOG_FILE, "r");
	if (f == NULL) return;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
		fwrite(buf, 1, n, stdout);
		total += n;
	}
	fclose(f);
	fflush(stdout);
	if (total == 0) remove(LOG_FILE);
}

void dos_sys_start(void)
{
	if (sys_started) return;
	sys_started = 1;

	atexit(dos_shutdown);
	signal(SIGSEGV, crash_handler);
	signal(SIGFPE, crash_handler);
	signal(SIGILL, crash_handler);
	signal(SIGABRT, crash_handler);

	SDL_GetTicks();
	log_start();
	kb_install();
}

void dos_shutdown(void)
{
	if (shut_down) return;
	shut_down = 1;

	dos_audio_shutdown();
	kb_uninstall();
	dos_video_shutdown();
	log_finish();
}

void SDL_Quit(void)
{
	dos_shutdown();
}
