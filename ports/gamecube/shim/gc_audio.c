/*
 * gc_audio.c - sound output for the GameCube port of Meritous.
 *
 * The audio interface plays 16-bit stereo at 32 kHz by DMA from main RAM,
 * one buffer at a time.  Its interrupt arrives as a buffer starts playing;
 * the handler queues the next buffer and wakes the mixing thread, which
 * refills the ones that have finished from the shared mixer
 * (ports/common/shim/mixer.c).  The thread runs above the game's priority,
 * so the music keeps playing while the game is busy (building the
 * dungeon, say).  A mutex keeps the mixer and the game's Mix_* calls apart.
 *
 * Samples go to the audio interface right channel first (as Dolphin plays
 * them), so each frame from the mixer has its halves swapped.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <gccore.h>

#include "SDL.h"
#include "port.h"
#include "gc.h"

#define RATE        32000
#define FRAMES      1024                 /* per buffer: 32 ms */
#define NUM_BUFS    4                    /* playing, queued, and two to fill */
#define BUF_BYTES   (FRAMES * 4)
#define AUDIO_PRIO  80

static u32 buffers[NUM_BUFS][FRAMES] __attribute__((aligned(32)));
static u32 silence[FRAMES] __attribute__((aligned(32)));
static volatile int ready[NUM_BUFS];    /* mixed, and not yet finished playing */
static volatile int playing = -1;       /* buffer playing, or -1 for silence */
static volatile int queued = -1;        /* buffer queued after it, or -1 */
static volatile int next_buf = 0;       /* the buffer to play next, in order */
static volatile int running = 0;
static lwp_t thread = LWP_THREAD_NULL;
static lwpq_t wake;
static mutex_t lock;

unsigned long gc_audio_underruns = 0;
int gc_audio_peak = 0;

/* Interrupt: the queued buffer has started playing, and the one before it
 * has finished.  Queue the next buffer in order (or silence, if the mixer
 * has fallen behind), and wake the mixer to refill the finished one. */
static void dma_callback(void)
{
	if (playing >= 0) ready[playing] = 0;
	playing = queued;
	if (ready[next_buf]) {
		AUDIO_InitDMA((u32)buffers[next_buf], BUF_BYTES);
		queued = next_buf;
		next_buf = (next_buf + 1) % NUM_BUFS;
	} else {
		AUDIO_InitDMA((u32)silence, BUF_BYTES);
		queued = -1;
		if (running) gc_audio_underruns++;
	}
	LWP_ThreadSignal(wake);
}

static void fill(int b)
{
	int i;
	u32 *p = buffers[b];
	LWP_MutexLock(lock);
	port_mix(p, FRAMES);
	LWP_MutexUnlock(lock);
	for (i = 0; i < FRAMES; i++) {
		s16 left = (s16)(p[i] >> 16);
		int v = left < 0 ? -left : left;
		if (v > gc_audio_peak) gc_audio_peak = v;
		p[i] = (p[i] << 16) | (p[i] >> 16);     /* right channel first */
	}
	DCFlushRange(p, BUF_BYTES);
	ready[b] = 1;
}

static void *audio_main(void *arg)
{
	(void)arg;
	while (running) {
		int i;
		/* Fill the free buffers, in the order they will play. */
		for (i = 0; i < NUM_BUFS; i++) {
			int b = (next_buf + i) % NUM_BUFS;
			if (!ready[b]) fill(b);
		}
		LWP_ThreadSleep(wake);
	}
	return NULL;
}

int port_audio_start(int *rate, int *stereo16)
{
	int i;
	if (running) return 1;
	AUDIO_Init(NULL);
	AUDIO_SetDSPSampleRate(AI_SAMPLERATE_32KHZ);
	LWP_InitQueue(&wake);
	LWP_MutexInit(&lock, false);
	memset(silence, 0, sizeof(silence));
	DCFlushRange(silence, sizeof(silence));
	for (i = 0; i < NUM_BUFS; i++) ready[i] = 0;
	*rate = RATE;
	*stereo16 = 1;

	/* Start with a buffer of silence; the mixer fills those after it. */
	memset(buffers[0], 0, BUF_BYTES);
	DCFlushRange(buffers[0], BUF_BYTES);
	ready[0] = 1;
	playing = -1;
	queued = 0;
	next_buf = 1;
	running = 1;
	if (LWP_CreateThread(&thread, audio_main, NULL, NULL, 64 * 1024, AUDIO_PRIO) != 0) {
		running = 0;
		fprintf(stderr, "Could not start the sound thread; sound disabled.\n");
		return 0;
	}
	AUDIO_RegisterDMACallback(dma_callback);
	AUDIO_InitDMA((u32)buffers[0], BUF_BYTES);
	AUDIO_StartDMA();
	return 1;
}

void port_audio_stop(void)
{
	if (!running) return;
	running = 0;
	AUDIO_StopDMA();
	AUDIO_RegisterDMACallback(NULL);
	LWP_ThreadSignal(wake);
	LWP_JoinThread(thread, NULL);
	thread = LWP_THREAD_NULL;
}

/* The audio thread does the mixing. */
void port_audio_pump(void) { }

void port_audio_lock(void) { if (running) LWP_MutexLock(lock); }
void port_audio_unlock(void) { if (running) LWP_MutexUnlock(lock); }
