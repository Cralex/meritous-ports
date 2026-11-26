/*
 * dos_sb.c - Sound Blaster output for the DOS port of Meritous.  The mixing
 * itself is in ports/common/shim/mixer.c.
 *
 * The card plays an auto-init DMA ring buffer in conventional memory.  Audio
 * is mixed on the main thread: port_audio_pump() (called from the event,
 * delay and screen-update functions) reads the DMA position and keeps the
 * buffer filled about 70 ms ahead of playback.  The card's interrupt handler
 * only acknowledges the card and fills the half it has just played with
 * silence, so a long stall (such as level generation) goes quiet instead of
 * looping old audio.
 *
 * SB16 (DSP 4.x): 16-bit stereo, 22050 Hz.  Older cards (DSP 2.x/3.x): 8-bit
 * mono at about 22 kHz.  Settings come from the BLASTER environment variable;
 * without it the game runs silently.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dpmi.h>
#include <go32.h>
#include <pc.h>
#include <time.h>
#include <sys/farptr.h>
#include <sys/movedata.h>

#include "SDL.h"
#include "port.h"
#include <zlib.h>

#define RING_FRAMES  8192            /* output frames in the DMA ring */
#define HALF_FRAMES  (RING_FRAMES / 2)
#define LEAD_FRAMES  1536            /* how far ahead of playback to mix */
#define RENDER_MAX   1024            /* frames mixed per step */

/* ------------------------------------------------------------------ */
/* Sound Blaster hardware */

static int sb_base = 0x220, sb_irq = 5, sb_dma8 = 1, sb_dma16 = 5;
static int sb16 = 0;
static int out_rate = 22050;
static int frame_bytes = 4;          /* 4: 16-bit stereo, 1: 8-bit mono */
static int dma_channel;
static unsigned long ring_addr;      /* linear (= physical) address */
static int ring_dos_selector = -1;
static unsigned long silence_word;

static volatile int isr_half = 0;
static int isr_installed = 0;
static int isr_vector;
static _go32_dpmi_seginfo old_isr, new_isr;
static unsigned char old_pic1, old_pic2;

static int audio_running = 0;
static unsigned write_frame = 0;

static void dsp_write(int v)
{
	int t = 100000;
	while ((inportb(sb_base + 0xC) & 0x80) && --t) ;
	outportb(sb_base + 0xC, v);
}

static int dsp_read(void)
{
	int t = 100000;
	while (!(inportb(sb_base + 0xE) & 0x80) && --t) ;
	return inportb(sb_base + 0xA);
}

static int dsp_reset(void)
{
	int i;
	outportb(sb_base + 0x6, 1);
	for (i = 0; i < 16; i++) inportb(sb_base + 0x6);   /* >3 us */
	outportb(sb_base + 0x6, 0);
	for (i = 0; i < 10000; i++) {
		if ((inportb(sb_base + 0xE) & 0x80) && inportb(sb_base + 0xA) == 0xAA)
			return 1;
	}
	return 0;
}

static int parse_blaster(void)
{
	const char *b = getenv("BLASTER");
	if (b == NULL) return 0;
	while (*b) {
		char c = toupper((unsigned char)*b);
		const char *v = b + 1;
		switch (c) {
			case 'A': sb_base = strtol(v, NULL, 16); break;
			case 'I': sb_irq = strtol(v, NULL, 10); break;
			case 'D': sb_dma8 = strtol(v, NULL, 10); break;
			case 'H': sb_dma16 = strtol(v, NULL, 10); break;
		}
		while (*b && *b != ' ') b++;
		while (*b == ' ') b++;
	}
	return 1;
}

static void dma_program(int ch, unsigned long addr, unsigned long bytes)
{
	static const int page8[4] = {0x87, 0x83, 0x81, 0x82};
	static const int page16[4] = {0x8F, 0x8B, 0x89, 0x8A};

	if (ch < 4) {
		unsigned cnt = bytes - 1;
		outportb(0x0A, 0x04 | ch);            /* mask */
		outportb(0x0C, 0);                    /* clear flip-flop */
		outportb(0x0B, 0x58 | ch);            /* single, auto-init, read */
		outportb(ch * 2, addr & 0xFF);
		outportb(ch * 2, (addr >> 8) & 0xFF);
		outportb(page8[ch], (addr >> 16) & 0xFF);
		outportb(ch * 2 + 1, cnt & 0xFF);
		outportb(ch * 2 + 1, (cnt >> 8) & 0xFF);
		outportb(0x0A, ch);                   /* unmask */
	} else {
		int c = ch - 4;
		unsigned waddr = (addr >> 1) & 0xFFFF;
		unsigned cnt = bytes / 2 - 1;
		outportb(0xD4, 0x04 | c);
		outportb(0xD8, 0);
		outportb(0xD6, 0x58 | c);
		outportb(0xC0 + c * 4, waddr & 0xFF);
		outportb(0xC0 + c * 4, (waddr >> 8) & 0xFF);
		outportb(page16[c], (addr >> 16) & 0xFE);
		outportb(0xC2 + c * 4, cnt & 0xFF);
		outportb(0xC2 + c * 4, (cnt >> 8) & 0xFF);
		outportb(0xD4, c);
	}
}

static void dma_mask(int ch)
{
	if (ch < 4) outportb(0x0A, 0x04 | ch);
	else outportb(0xD4, 0x04 | (ch - 4));
}

static unsigned dma_count_once(void)
{
	unsigned lo, hi;
	if (dma_channel < 4) {
		outportb(0x0C, 0);
		lo = inportb(dma_channel * 2 + 1);
		hi = inportb(dma_channel * 2 + 1);
	} else {
		int c = dma_channel - 4;
		outportb(0xD8, 0);
		lo = inportb(0xC2 + c * 4);
		hi = inportb(0xC2 + c * 4);
	}
	return lo | (hi << 8);
}

/* Frame the card is currently playing. */
static unsigned play_frame(void)
{
	unsigned units, a, b, played;
	unsigned unit_bytes = dma_channel < 4 ? 1 : 2;

	units = RING_FRAMES * frame_bytes / unit_bytes;
	do {
		a = dma_count_once();
		b = dma_count_once();
	} while (a != b && (a - b) > 16 && (b - a) > 16);

	played = (units - 1 - (b & 0xFFFF)) & 0xFFFF;
	if (played >= units) played = 0;
	return (played * unit_bytes / frame_bytes) % RING_FRAMES;
}

static void sb_isr(void)
{
	unsigned long a, end;

	if (sb16) inportb(sb_base + 0xF);
	else inportb(sb_base + 0xE);

	a = ring_addr + (unsigned long)isr_half * HALF_FRAMES * frame_bytes;
	end = a + (unsigned long)HALF_FRAMES * frame_bytes;
	_farsetsel(_dos_ds);
	for (; a < end; a += 4) _farnspokel(a, silence_word);
	isr_half ^= 1;

	if (sb_irq >= 8) outportb(0xA0, 0x20);
	outportb(0x20, 0x20);
}

static int install_isr(void)
{
	isr_vector = sb_irq < 8 ? sb_irq + 0x08 : sb_irq - 8 + 0x70;
	_go32_dpmi_get_protected_mode_interrupt_vector(isr_vector, &old_isr);
	new_isr.pm_offset = (unsigned long)sb_isr;
	new_isr.pm_selector = _go32_my_cs();
	if (_go32_dpmi_allocate_iret_wrapper(&new_isr) != 0) return 0;
	_go32_dpmi_set_protected_mode_interrupt_vector(isr_vector, &new_isr);
	isr_installed = 1;

	old_pic1 = inportb(0x21);
	old_pic2 = inportb(0xA1);
	if (sb_irq < 8) {
		outportb(0x21, old_pic1 & ~(1 << sb_irq));
	} else {
		outportb(0x21, old_pic1 & ~(1 << 2));
		outportb(0xA1, old_pic2 & ~(1 << (sb_irq - 8)));
	}
	return 1;
}

static void uninstall_isr(void)
{
	if (!isr_installed) return;
	outportb(0x21, old_pic1);
	outportb(0xA1, old_pic2);
	_go32_dpmi_set_protected_mode_interrupt_vector(isr_vector, &old_isr);
	_go32_dpmi_free_iret_wrapper(&new_isr);
	isr_installed = 0;
}

static int alloc_ring(void)
{
	int seg;
	unsigned long ring_bytes = (unsigned long)RING_FRAMES * frame_bytes;
	unsigned char silence[1024];
	unsigned long off;

	/* 64 KB of DOS memory always holds a ring of up to 32 KB that does not
	 * cross a 64 KB physical boundary, which ISA DMA cannot do. */
	seg = __dpmi_allocate_dos_memory(65536 / 16, &ring_dos_selector);
	if (seg == -1) return 0;
	ring_addr = (unsigned long)seg << 4;
	if ((ring_addr & 0xFFFF) + ring_bytes > 0x10000)
		ring_addr = (ring_addr + 0xFFFF) & ~0xFFFFUL;

	memset(silence, frame_bytes == 1 ? 0x80 : 0x00, sizeof(silence));
	for (off = 0; off < ring_bytes; off += sizeof(silence))
		dosmemput(silence, sizeof(silence), ring_addr + off);
	return 1;
}

static int sb_start(void)
{
	int major, minor;

	if (!parse_blaster()) return 0;
	if (!dsp_reset()) {
		fprintf(stderr, "No Sound Blaster at port %X; sound disabled.\n", sb_base);
		return 0;
	}
	dsp_write(0xE1);
	major = dsp_read();
	minor = dsp_read();
	(void)minor;
	if (major < 2) {
		fprintf(stderr, "Sound Blaster DSP %d.x is too old; sound disabled.\n", major);
		return 0;
	}

	sb16 = (major >= 4);
	if (sb16) {
		frame_bytes = 4;
		dma_channel = sb_dma16;
		out_rate = 22050;
		silence_word = 0;
	} else {
		frame_bytes = 1;
		dma_channel = sb_dma8;
		out_rate = 1000000 / 45;   /* time constant 211 */
		silence_word = 0x80808080UL;
	}
	if (dma_channel < 0 || dma_channel > 7 || dma_channel == 4 || sb_irq < 2 || sb_irq > 15) {
		fprintf(stderr, "Unusable BLASTER settings; sound disabled.\n");
		return 0;
	}
	if (!alloc_ring()) {
		fprintf(stderr, "Not enough DOS memory for the sound buffer; sound disabled.\n");
		return 0;
	}
	if (!install_isr()) {
		fprintf(stderr, "Could not install the sound interrupt handler; sound disabled.\n");
		return 0;
	}

	isr_half = 0;
	write_frame = 0;
	dma_program(dma_channel, ring_addr, (unsigned long)RING_FRAMES * frame_bytes);

	if (sb16) {
		unsigned len = HALF_FRAMES * 2 - 1;   /* 16-bit samples, both channels */
		dsp_write(0x41);
		dsp_write(out_rate >> 8);
		dsp_write(out_rate & 0xFF);
		dsp_write(0xB6);                      /* 16-bit, auto-init, FIFO */
		dsp_write(0x30);                      /* signed, stereo */
		dsp_write(len & 0xFF);
		dsp_write(len >> 8);
	} else {
		unsigned len = HALF_FRAMES - 1;
		dsp_write(0xD1);                      /* speaker on */
		dsp_write(0x40);
		dsp_write(211);
		dsp_write(0x48);
		dsp_write(len & 0xFF);
		dsp_write(len >> 8);
		dsp_write(0x1C);                      /* 8-bit auto-init */
	}
	return 1;
}

static void sb_stop(void)
{
	if (sb16) {
		dsp_write(0xD5);
		dsp_write(0xD9);
	} else {
		dsp_write(0xD0);
		dsp_write(0xDA);
		dsp_write(0xD3);
	}
	dma_mask(dma_channel);
	dsp_reset();
	uninstall_isr();
	if (ring_dos_selector >= 0) {
		__dpmi_free_dos_memory(ring_dos_selector);
		ring_dos_selector = -1;
	}
}

/* For testing (the 'a' command): how often playback caught up with the
 * mixed audio, and the longest time between two pumps. */
unsigned long dos_audio_underruns = 0;
uclock_t dos_audio_max_gap = 0;

void port_audio_pump(void)
{
	static int busy = 0;
	static unsigned char out[RENDER_MAX * 4];
	static uclock_t last = 0;
	unsigned p, ahead;
	uclock_t now;

	if (!audio_running || busy) return;
	busy = 1;

	now = uclock();
	if (last && now - last > dos_audio_max_gap) dos_audio_max_gap = now - last;
	last = now;

	p = play_frame();
	ahead = (write_frame - p) % RING_FRAMES;
	if (ahead > LEAD_FRAMES + RENDER_MAX) {
		/* We fell behind the card (a long stall); restart just ahead. */
		dos_audio_underruns++;
		write_frame = (p + 64) % RING_FRAMES;
		ahead = 64;
	}
	while (ahead < LEAD_FRAMES) {
		unsigned n = LEAD_FRAMES - ahead;
		if (n > RENDER_MAX) n = RENDER_MAX;
		if (write_frame + n > RING_FRAMES) n = RING_FRAMES - write_frame;
		port_mix(out, n);
		dosmemput(out, n * frame_bytes, ring_addr + write_frame * frame_bytes);
		write_frame = (write_frame + n) % RING_FRAMES;
		ahead += n;
	}
	busy = 0;
}

/* Saving and loading (dos_compat.h): keep the music going through the
 * byte-at-a-time compression of a saved game. */
#define PUMP_BYTES 2048

int dos_gzputc(gzFile file, int c)
{
	static unsigned n = 0;
	if (++n % PUMP_BYTES == 0) port_audio_pump();
	return gzputc(file, c);
}

int dos_gzgetc(gzFile file)
{
	static unsigned n = 0;
	if (++n % PUMP_BYTES == 0) port_audio_pump();
	return gzgetc(file);
}

/* ------------------------------------------------------------------ */
/* Backend interface (port.h) */

int port_audio_start(int *rate, int *stereo16)
{
	if (audio_running) return 1;
	if (!sb_start()) return 0;
	*rate = out_rate;
	*stereo16 = frame_bytes == 4;
	audio_running = 1;
	return 1;
}

void port_audio_stop(void)
{
	if (!audio_running) return;
	audio_running = 0;
	sb_stop();
}

/* Mixing happens on the game thread, so there is nothing to lock. */
void port_audio_lock(void) { }
void port_audio_unlock(void) { }
