/*
 * events.c - SDL errors, the event queue and joystick stubs, shared by the
 * ports of Meritous.  Backends turn their keyboards and gamepads into key
 * events with port_push_key() from port_input_poll().
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "SDL.h"
#include "port.h"

static char error_buf[256] = "";

void port_set_error(const char *fmt, ...)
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
/* Event queue */

#define EVQ 64
static SDL_Event ev_queue[EVQ];
static int ev_head = 0, ev_count = 0;

void port_push_event(const SDL_Event *e)
{
	if (ev_count == EVQ) return;
	ev_queue[(ev_head + ev_count) % EVQ] = *e;
	ev_count++;
}

void port_push_key(SDLKey sym, int down)
{
	SDL_Event e;
	if (sym == SDLK_UNKNOWN) return;
	memset(&e, 0, sizeof(e));
	e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
	e.key.type = e.type;
	e.key.state = down ? 1 : 0;
	e.key.keysym.sym = sym;
	port_push_event(&e);
}

int port_pop_event(SDL_Event *e)
{
	if (ev_count == 0) return 0;
	if (e != NULL) {
		*e = ev_queue[ev_head];
		ev_head = (ev_head + 1) % EVQ;
		ev_count--;
	}
	return 1;
}

int SDL_PollEvent(SDL_Event *event)
{
	SDL_Event scripted;

	port_audio_pump();
	port_input_poll();
	if (port_test_poll(&scripted)) port_push_event(&scripted);
	return port_pop_event(event);
}

/* ------------------------------------------------------------------ */
/* Joystick: none are reported.  The game's own gamepad code would only
 * move and charge, so backends map their gamepads to key events instead,
 * which reach every function (map, help, menus). */

int SDL_NumJoysticks(void) { return 0; }
const char *SDL_JoystickName(int index) { (void)index; return NULL; }
SDL_Joystick *SDL_JoystickOpen(int index)
{
	(void)index;
	port_set_error("No joystick support");
	return NULL;
}
int SDL_JoystickNumAxes(SDL_Joystick *j) { (void)j; return 0; }
int SDL_JoystickNumButtons(SDL_Joystick *j) { (void)j; return 0; }
int SDL_JoystickNumBalls(SDL_Joystick *j) { (void)j; return 0; }
int SDL_JoystickNumHats(SDL_Joystick *j) { (void)j; return 0; }
void SDL_JoystickUpdate(void) { }
Sint16 SDL_JoystickGetAxis(SDL_Joystick *j, int a) { (void)j; (void)a; return 0; }
Uint8 SDL_JoystickGetButton(SDL_Joystick *j, int b) { (void)j; (void)b; return 0; }
