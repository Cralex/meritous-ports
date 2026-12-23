/*
 * n64_audio.c - the N64 prototype's sound: the shared mixer's output,
 * 16-bit stereo at about 22050 Hz, through the audio interface (AI).
 *
 * Sound is mixed on the game's own thread, as on DOS and the classic Mac:
 * port_audio_pump() (called from the event, delay and screen-update
 * functions, and while decoding images) fills whichever buffers have
 * played.  If the game stalls longer than the buffers last, the sound
 * breaks up until the next pump.
 *
 * The buffers are handed to the AI here rather than by libdragon's audio
 * functions, which work the same way (a ring of buffers; the AI's
 * interrupt queues the next ones, two at most, as earlier ones finish) but
 * give the AI a buffer's address as the CPU sees it (0xA0xxxxxx).  The
 * N64 uses the low 24 bits; RetroArch's Mupen64Plus-Next uses all of it,
 * reads far outside the emulated memory and crashes.  Here the AI gets
 * the physical address.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#ifdef N64_LIBULTRA
#include "lu_dragon.h"       /* the libultra build (ports/n64/libultra) */
#else
#include <libdragon.h>
#endif

#include "SDL.h"
#include "port.h"
#include "n64.h"

#ifdef N64_AUDIO_RATE
#define RATE    N64_AUDIO_RATE        /* set by the build (Makefile.n64-libultra) */
#else
#define RATE    22050
#endif
#define BUFFERS 6                     /* of about 1/25 s each */

/* ------------------------------------------------------------------ */
/* The AI */

#define AI_REG(n) ((volatile uint32_t *)0xA4500000)[n]
#define AI_ADDR    0
#define AI_LEN     1
#define AI_CONTROL 2
#define AI_STATUS  3
#define AI_DACRATE 4
#define AI_BITRATE 5
#define AI_FULL (1u << 31)
#define AI_BUSY (1u << 30)

static short *ai_buf[BUFFERS];
static void *ai_alloc[BUFFERS];
static int ai_len;                      /* samples (stereo pairs) a buffer */
static int ai_freq;
/* Buffers in order: ai_filled have been written and not yet played, the
 * oldest ai_queued of them handed to the AI; ai_next is the next to
 * write. */
static volatile int ai_filled, ai_queued;
static int ai_next;

/* Counts what the AI has finished, and hands it what's waiting (with
 * interrupts off). */
static void ai_service(void)
{
	uint32_t status = AI_REG(AI_STATUS);
	if (ai_queued > 1 && !(status & AI_FULL)) { ai_queued--; ai_filled--; }
	if (ai_queued > 0 && !(status & AI_BUSY)) { ai_queued--; ai_filled--; }
	while (ai_queued < 2 && ai_queued < ai_filled) {
		int i = (ai_next - ai_filled + ai_queued + BUFFERS) % BUFFERS;
		AI_REG(AI_ADDR) = PhysicalAddr(ai_buf[i]);
		AI_REG(AI_LEN) = (ai_len * 4) & ~7;
		AI_REG(AI_CONTROL) = 1;
		ai_queued++;
	}
}

static void ai_interrupt(void)
{
	ai_service();
}

/* The rate is the nearest the AI's clock gives, as libdragon works it out. */
static void ai_init(int freq)
{
	int clock = get_tv_type() == TV_PAL ? 49656530 : get_tv_type() == TV_MPAL ? 48628322 : 48681818;
	int dacrate = ((2 * clock / freq) + 1) / 2, i;
	AI_REG(AI_DACRATE) = dacrate - 1;
	AI_REG(AI_BITRATE) = 16 - 1;
	ai_freq = 2 * clock / ((2 * clock / freq) + 1);
	ai_len = (ai_freq / 25) & ~7;
	for (i = 0; i < BUFFERS; i++) {
		ai_alloc[i] = malloc_uncached(ai_len * 4 + 8);
		ai_buf[i] = ai_alloc[i];
		/* The AI's DMA goes wrong on a buffer that ends on an 8 KB
		 * boundary (as libdragon notes). */
		if ((((uint32_t)ai_buf[i] + ai_len * 4) & 0x1FFF) == 0) ai_buf[i] += 4;
		memset(ai_buf[i], 0, ai_len * 4);
	}
	ai_filled = ai_queued = ai_next = 0;
	register_AI_handler(ai_interrupt);
	set_AI_interrupt(1);
}

static void ai_close(void)
{
	int i;
	set_AI_interrupt(0);
	unregister_AI_handler(ai_interrupt);
	AI_REG(AI_CONTROL) = 0;
	for (i = 0; i < BUFFERS; i++) free_uncached(ai_alloc[i]);
}

static int ai_can_write(void) { return ai_filled < BUFFERS; }
static short *ai_write_begin(void) { return ai_buf[ai_next]; }

static void ai_write_end(void)
{
	disable_interrupts();
	ai_next = (ai_next + 1) % BUFFERS;
	ai_filled++;
	ai_service();
	enable_interrupts();
}

/* ------------------------------------------------------------------ */

static int running = 0;
static Uint32 buffered_ms = 0;         /* how long a full set of buffers plays */

/* For testing (the 'a' command). */
unsigned long n64_audio_underruns = 0;
int n64_audio_peak = 0;               /* loudest sample mixed since the last 'a' */

int port_audio_start(int *rate, int *stereo16)
{
	if (!running) {
		ai_init(RATE);
		running = 1;
		buffered_ms = (Uint32)ai_len * BUFFERS * 1000 / ai_freq;
		fprintf(stderr, "sound: %d Hz, %d buffers of %d samples (%lu ms)\n", ai_freq,
		        BUFFERS, ai_len, (unsigned long)buffered_ms);
	}
	*rate = ai_freq;
	*stereo16 = 1;
	return 1;
}

void port_audio_stop(void)
{
	if (!running) return;
	running = 0;
	ai_close();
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
	while (ai_can_write() && get_ticks() - start + mix_ticks <= ticks) {
		short *buf = ai_write_begin();
		int n = ai_len, i, v;
		t0 = get_ticks();
		port_mix(buf, n);
		for (i = 0; i < n * 2; i += 16) {
			v = buf[i] < 0 ? -buf[i] : buf[i];
			if (v > n64_audio_peak) n64_audio_peak = v;
		}
		ai_write_end();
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
