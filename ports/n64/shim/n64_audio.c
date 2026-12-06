/*
 * n64_audio.c - the N64 prototype's sound: the shared mixer's output,
 * 16-bit stereo at about 22050 Hz, through libdragon's audio buffers.
 *
 * Sound is mixed on the game's own thread, as on DOS and the classic Mac:
 * port_audio_pump() (called from the event, delay and screen-update
 * functions, and while decoding images) fills whichever of libdragon's
 * buffers have played.  If the game stalls longer than the buffers last,
 * the sound breaks up until the next pump.
 */
#include <stdio.h>
#include <stdlib.h>

#include <libdragon.h>

#include "SDL.h"
#include "port.h"
#include "n64.h"

#define RATE    22050
#define BUFFERS 6                     /* of about 1/25 s each */

static int running = 0;
static Uint32 buffered_ms = 0;         /* how long a full set of buffers plays */

/* For testing (the 'a' command). */
unsigned long n64_audio_underruns = 0;
int n64_audio_peak = 0;               /* loudest sample mixed since the last 'a' */

int port_audio_start(int *rate, int *stereo16)
{
	if (!running) {
		audio_init(RATE, BUFFERS);
		running = 1;
		buffered_ms = (Uint32)audio_get_buffer_length() * BUFFERS * 1000 / audio_get_frequency();
		fprintf(stderr, "sound: %d Hz, %d buffers of %d samples (%lu ms)\n", audio_get_frequency(),
		        BUFFERS, audio_get_buffer_length(), (unsigned long)buffered_ms);
	}
	*rate = audio_get_frequency();
	*stereo16 = 1;
	return 1;
}

void port_audio_stop(void)
{
	if (!running) return;
	running = 0;
	audio_close();
}

static uint64_t mix_ticks = 0;          /* how long the last buffer took to mix */

void n64_audio_pump_within(uint64_t ticks)
{
	static int busy = 0;
	static Uint32 last = 0;
	Uint32 now;
	uint64_t t0, start;
	if (!running || busy) return;
	busy = 1;
	now = SDL_GetTicks();
	if (last != 0 && now - last > buffered_ms) n64_audio_underruns++;
	last = now;
	start = get_ticks();
	while (audio_can_write() && get_ticks() - start + mix_ticks <= ticks) {
		short *buf = audio_write_begin();
		int n = audio_get_buffer_length(), i, v;
		t0 = get_ticks();
		port_mix(buf, n);
		for (i = 0; i < n * 2; i += 16) {
			v = buf[i] < 0 ? -buf[i] : buf[i];
			if (v > n64_audio_peak) n64_audio_peak = v;
		}
		audio_write_end();
		mix_ticks = get_ticks() - t0;
	}
	n64_ticks_mix += get_ticks() - start;
	busy = 0;
}

void port_audio_pump(void)
{
	n64_audio_pump_within(UINT64_MAX);
}

/* Mixing happens on the game's thread, so there is nothing to lock. */
void port_audio_lock(void) { }
void port_audio_unlock(void) { }
