/*
 * mac_audio.c - Sound Manager output for the classic Mac OS port of
 * Meritous.
 *
 * Sound is mixed on the game's own thread, as on DOS: port_audio_pump()
 * (called from the event, delay and screen-update functions, and while
 * saving, loading and decoding images) keeps a few short buffers queued on
 * a sound channel.  Each buffer is followed by a callBackCmd, whose
 * callback only counts the buffers that have finished playing, so nothing
 * is mixed at interrupt time.  If the game stalls long enough for the
 * queue to run dry, the channel simply goes quiet until the next pump.
 *
 * 16-bit stereo at 22050 Hz, in the PowerPC's own (big-endian) byte order.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <Sound.h>

#include "SDL.h"
#include "port.h"
#include "mac.h"

#define RATE        22050
#define FRAMES      512                /* per buffer: 23 ms */
#define NUM_BUFS    12
#define QUEUED_MAX  8                  /* buffers kept queued: about 186 ms */
#define CALLBACK_ID 0x4D52             /* 'MR' */

#ifndef initStereo
#define initStereo 0x00C0
#endif

static SndChannelPtr chan = NULL;
static SndCallbackUPP callback_upp = NULL;
static ExtSoundHeader headers[NUM_BUFS];
static short *buffers[NUM_BUFS];
static unsigned long sent = 0;                  /* buffers queued so far */
static volatile unsigned long finished = 0;     /* buffers played so far */
static int running = 0;

/* For testing (the 'a' command). */
unsigned long mac_audio_underruns = 0;
int mac_audio_peak = 0;             /* loudest sample mixed since the last 'a' */
unsigned long mac_audio_max_gap = 0;    /* longest time between pumps (ms) */
unsigned long mac_audio_sent(void) { return sent; }
unsigned long mac_audio_finished(void) { return finished; }

static pascal void buffer_done(SndChannelPtr c, SndCommand *cmd)
{
	(void)c;
	if (cmd->param1 == CALLBACK_ID) finished++;
}

int port_audio_start(int *rate, int *stereo16)
{
	OSErr err;
	int i;

	if (running) return 1;
	for (i = 0; i < NUM_BUFS; i++) {
		buffers[i] = (short *)malloc(FRAMES * 4);
		if (buffers[i] == NULL) return 0;
	}
	callback_upp = NewSndCallbackUPP(buffer_done);
	err = SndNewChannel(&chan, sampledSynth, initStereo, callback_upp);
	if (err != noErr) {
		fprintf(stderr, "No sound: SndNewChannel failed (%d)\n", (int)err);
		chan = NULL;
		return 0;
	}
	*rate = RATE;
	*stereo16 = 1;
	sent = finished = 0;
	running = 1;
	return 1;
}

void port_audio_stop(void)
{
	if (!running) return;
	running = 0;
	SndDisposeChannel(chan, true);
	chan = NULL;
}

void mac_audio_shutdown(void)
{
	port_audio_stop();
}

void port_audio_pump(void)
{
	static int busy = 0;
	static Uint32 last = 0;
	Uint32 now;
	if (!running || busy) return;
	busy = 1;
	now = SDL_GetTicks();
	if (last != 0 && now - last > mac_audio_max_gap) mac_audio_max_gap = now - last;
	last = now;
	if (sent > 0 && sent == finished) mac_audio_underruns++;
	while (sent - finished < QUEUED_MAX) {
		int b = (int)(sent % NUM_BUFS);
		ExtSoundHeader *h = &headers[b];
		SndCommand cmd;

		port_mix(buffers[b], FRAMES);
		{
			int i, v;
			for (i = 0; i < FRAMES * 2; i += 16) {
				v = buffers[b][i] < 0 ? -buffers[b][i] : buffers[b][i];
				if (v > mac_audio_peak) mac_audio_peak = v;
			}
		}
		memset(h, 0, sizeof(*h));
		h->samplePtr = (Ptr)buffers[b];
		h->numChannels = 2;
		h->sampleRate = (Fixed)((unsigned long)RATE << 16);
		h->encode = extSH;
		h->baseFrequency = 60;          /* middle C: play at the given rate */
		h->numFrames = FRAMES;
		h->sampleSize = 16;

		cmd.cmd = bufferCmd;
		cmd.param1 = 0;
		cmd.param2 = (long)h;
		if (SndDoCommand(chan, &cmd, true) != noErr) break;
		cmd.cmd = callBackCmd;
		cmd.param1 = CALLBACK_ID;
		cmd.param2 = 0;
		SndDoCommand(chan, &cmd, true);
		sent++;
	}
	busy = 0;
}

/* Mixing happens on the game thread, so there is nothing to lock. */
void port_audio_lock(void) { }
void port_audio_unlock(void) { }
