/*
 * dc_audio.c - sound output for the Dreamcast port of Meritous.
 *
 * A KallistiOS sound stream (16-bit stereo, 22050 Hz) plays on the AICA.
 * A thread of its own polls the stream and fills it from the shared mixer
 * (ports/common/shim/mixer.c), so music keeps playing while the game
 * thread is busy, for example generating the dungeon.  A mutex keeps the
 * mixer and the game's Mix_* calls apart.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <kos.h>
#include <dc/sound/sound.h>
#include <dc/sound/stream.h>

#include "SDL.h"
#include "port.h"
#include "dc.h"

#define OUT_RATE     22050
#define STREAM_BYTES 8192            /* AICA buffer: about 93 ms per channel */
#define POLL_MS      5

static snd_stream_hnd_t stream = SND_STREAM_INVALID;
static kthread_t *audio_thread = NULL;
static volatile int running = 0;
static mutex_t mix_lock = MUTEX_INITIALIZER;

uint64_t dc_mix_us = 0;              /* time spent mixing, for 'p' */

static uint8_t mix_buf[STREAM_BYTES] __attribute__((aligned(32)));

static void *stream_callback(snd_stream_hnd_t hnd, int bytes, int *got)
{
	int frames;
	(void)hnd;

	if (bytes > (int)sizeof(mix_buf)) bytes = sizeof(mix_buf);
	frames = bytes / 4;
	mutex_lock(&mix_lock);
	{
		uint64_t t0 = timer_us_gettime64();
		port_mix(mix_buf, frames);
		dc_mix_us += timer_us_gettime64() - t0;
	}
	mutex_unlock(&mix_lock);
	*got = frames * 4;
	return mix_buf;
}

static void *audio_main(void *arg)
{
	(void)arg;
	while (running) {
		snd_stream_poll(stream);
		thd_sleep(POLL_MS);
	}
	return NULL;
}

int port_audio_start(int *rate, int *stereo16)
{
	kthread_attr_t attr;

	if (running) return 1;
	if (snd_stream_init() < 0) {
		fprintf(stderr, "Could not start the sound stream; sound disabled.\n");
		return 0;
	}
	stream = snd_stream_alloc(stream_callback, STREAM_BYTES);
	if (stream == SND_STREAM_INVALID) {
		snd_stream_shutdown();
		fprintf(stderr, "Could not allocate a sound stream; sound disabled.\n");
		return 0;
	}
	*rate = OUT_RATE;
	*stereo16 = 1;

	snd_stream_start(stream, OUT_RATE, 1);
	running = 1;

	/* Above the game thread, so a busy game cannot starve the sound. */
	memset(&attr, 0, sizeof(attr));
	attr.prio = PRIO_DEFAULT - 2;
	attr.label = "audio";
	audio_thread = thd_create_ex(&attr, audio_main, NULL);
	if (audio_thread == NULL) {
		running = 0;
		snd_stream_stop(stream);
		snd_stream_destroy(stream);
		snd_stream_shutdown();
		return 0;
	}
	return 1;
}

void port_audio_stop(void)
{
	if (!running) return;
	running = 0;
	thd_join(audio_thread, NULL);
	audio_thread = NULL;
	snd_stream_stop(stream);
	snd_stream_destroy(stream);
	snd_stream_shutdown();
	stream = SND_STREAM_INVALID;
}

/* The audio thread does the mixing. */
void port_audio_pump(void) { }

void port_audio_lock(void) { mutex_lock(&mix_lock); }
void port_audio_unlock(void) { mutex_unlock(&mix_lock); }
