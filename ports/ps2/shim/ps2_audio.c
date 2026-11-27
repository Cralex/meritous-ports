/*
 * ps2_audio.c - sound output for the PS2 port of Meritous.
 *
 * audsrv, running on the I/O processor, plays 16-bit stereo through the
 * SPU2 from a ring buffer it keeps.  A thread of our own, above the game's
 * priority, mixes 1024 frames at a time from the shared mixer
 * (ports/common/shim/mixer.c), waits until audsrv has room, and sends
 * them, so the music keeps playing while the game is busy (building the
 * dungeon, say).  A semaphore keeps the mixer and the game's Mix_* calls
 * apart.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <kernel.h>
#include <audsrv.h>
#include <ps2_audio_driver.h>

#include "SDL.h"
#include "port.h"
#include "ps2.h"

#define RATE        22050
#define FRAMES      1024                 /* per chunk: 46 ms */
#define AUDIO_PRIO  32                   /* lower is more urgent; main runs at 64 */
#define STACK_SIZE  (64 * 1024)

static short mix_buf[FRAMES * 2] __attribute__((aligned(64)));
static unsigned char stack[STACK_SIZE] __attribute__((aligned(16)));
static volatile int running = 0;
static int thread_id = -1, lock_sema = -1, done_sema = -1;

unsigned long ps2_audio_underruns = 0;
int ps2_audio_peak = 0;

extern void *_gp;

static void audio_main(void *arg)
{
	(void)arg;
	while (running) {
		int i;
		WaitSema(lock_sema);
		port_mix(mix_buf, FRAMES);
		SignalSema(lock_sema);
		for (i = 0; i < FRAMES * 2; i += 16) {
			int v = mix_buf[i] < 0 ? -mix_buf[i] : mix_buf[i];
			if (v > ps2_audio_peak) ps2_audio_peak = v;
		}
		if (audsrv_queued() == 0) ps2_audio_underruns++;
		audsrv_wait_audio(sizeof(mix_buf));
		audsrv_play_audio((const char *)mix_buf, sizeof(mix_buf));
	}
	SignalSema(done_sema);
	ExitDeleteThread();
}

int port_audio_start(int *rate, int *stereo16)
{
	struct audsrv_fmt_t fmt;
	ee_sema_t sema;
	ee_thread_t th;

	if (running) return 1;
	if (init_audio_driver() < 0) {
		fprintf(stderr, "Could not start audsrv; sound disabled.\n");
		return 0;
	}
	fmt.freq = RATE;
	fmt.bits = 16;
	fmt.channels = 2;
	if (audsrv_set_format(&fmt) != 0) {
		fprintf(stderr, "audsrv refused 16-bit stereo at %d Hz; sound disabled.\n", RATE);
		return 0;
	}
	audsrv_set_volume(MAX_VOLUME);
	*rate = RATE;
	*stereo16 = 1;

	memset(&sema, 0, sizeof(sema));
	sema.init_count = 1;
	sema.max_count = 1;
	lock_sema = CreateSema(&sema);
	sema.init_count = 0;
	done_sema = CreateSema(&sema);

	/* The game runs on the main thread: put it below the sound. */
	ChangeThreadPriority(GetThreadId(), 64);
	memset(&th, 0, sizeof(th));
	th.func = (void *)audio_main;
	th.stack = stack;
	th.stack_size = STACK_SIZE;
	th.gp_reg = &_gp;
	th.initial_priority = AUDIO_PRIO;
	thread_id = CreateThread(&th);
	if (thread_id < 0) {
		fprintf(stderr, "Could not start the sound thread; sound disabled.\n");
		return 0;
	}
	running = 1;
	StartThread(thread_id, NULL);
	return 1;
}

void port_audio_stop(void)
{
	if (!running) return;
	running = 0;
	WaitSema(done_sema);
	audsrv_stop_audio();
}

/* The audio thread does the mixing. */
void port_audio_pump(void) { }

void port_audio_lock(void) { if (lock_sema >= 0) WaitSema(lock_sema); }
void port_audio_unlock(void) { if (lock_sema >= 0) SignalSema(lock_sema); }
