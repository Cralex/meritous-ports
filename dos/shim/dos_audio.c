/*
 * dos_audio.c - Sound Blaster output, a sound-effect mixer and libxmp-lite
 * module playback for the DOS port of Meritous (SDL_mixer subset).
 *
 * The card plays an auto-init DMA ring buffer in conventional memory.  Audio
 * is mixed on the main thread: dos_audio_pump() (called from the event,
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
#include <sys/farptr.h>
#include <sys/movedata.h>

#include "xmp.h"
#include "SDL_mixer.h"
#include "dos_internal.h"

#define RING_FRAMES  8192            /* output frames in the DMA ring */
#define HALF_FRAMES  (RING_FRAMES / 2)
#define LEAD_FRAMES  1536            /* how far ahead of playback to mix */
#define RENDER_MAX   1024            /* frames mixed per step */
#define NUM_CHANNELS 16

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

/* Developer aid: MERITOUS_AUDIODUMP=<file> saves the mixed output as raw
 * PCM (16-bit stereo or 8-bit mono, at out_rate). */
static FILE *dump_file = NULL;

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

/* ------------------------------------------------------------------ */
/* Samples (WAV files are cached: the game reloads them for every sound) */

typedef struct {
	char *name;
	signed char *data;
	unsigned len;     /* in frames */
	unsigned rate;
} sample_t;

struct Mix_Chunk {
	sample_t *sample;
};

#define MAX_SAMPLES 64
static sample_t samples[MAX_SAMPLES];
static int num_samples = 0;

typedef struct {
	sample_t *sample;
	unsigned long pos;    /* 16.16 fixed point, in source frames */
	unsigned long step;
	int loops;            /* -1 forever, else remaining repeats */
	int volume;           /* 0..128 */
	int active;
} channel_t;

static channel_t channels[NUM_CHANNELS];

static unsigned rd16(const unsigned char *p) { return p[0] | (p[1] << 8); }
static unsigned long rd32(const unsigned char *p)
{
	return p[0] | (p[1] << 8) | ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

static sample_t *load_sample(const char *file)
{
	FILE *f;
	long size;
	unsigned char *buf, *p, *end;
	unsigned fmt = 0, chans = 0, rate = 0, bits = 0;
	unsigned char *data = NULL;
	unsigned long data_len = 0;
	sample_t *s;
	unsigned i, frames, step;
	int k;

	for (k = 0; k < num_samples; k++) {
		if (strcmp(samples[k].name, file) == 0) return &samples[k];
	}
	if (num_samples == MAX_SAMPLES) return NULL;

	f = fopen(file, "rb");
	if (f == NULL) {
		fprintf(stderr, "Mix_LoadWAV: cannot open %s\n", file);
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = malloc(size);
	if (buf == NULL || fread(buf, 1, size, f) != (size_t)size || size < 12
	    || memcmp(buf, "RIFF", 4) != 0 || memcmp(buf + 8, "WAVE", 4) != 0) {
		fprintf(stderr, "Mix_LoadWAV: %s is not a WAV file\n", file);
		fclose(f);
		free(buf);
		return NULL;
	}
	fclose(f);

	p = buf + 12;
	end = buf + size;
	while (p + 8 <= end) {
		unsigned long clen = rd32(p + 4);
		unsigned char *body = p + 8;
		if (clen > (unsigned long)(end - body)) clen = end - body;
		if (memcmp(p, "fmt ", 4) == 0 && clen >= 16) {
			fmt = rd16(body);
			chans = rd16(body + 2);
			rate = rd32(body + 4);
			bits = rd16(body + 14);
		} else if (memcmp(p, "data", 4) == 0) {
			data = body;
			data_len = clen;
		}
		p = body + clen + (clen & 1);
	}
	if (fmt != 1 || (bits != 8 && bits != 16) || chans < 1 || chans > 2 || data == NULL || rate == 0) {
		fprintf(stderr, "Mix_LoadWAV: %s: unsupported WAV format\n", file);
		free(buf);
		return NULL;
	}

	step = (bits / 8) * chans;
	frames = data_len / step;
	s = &samples[num_samples];
	s->data = malloc(frames ? frames : 1);
	s->name = strdup(file);
	if (s->data == NULL || s->name == NULL) {
		free(s->data);
		free(s->name);
		free(buf);
		return NULL;
	}
	for (i = 0; i < frames; i++) {
		const unsigned char *fp = data + i * step;
		int v;
		if (bits == 8) {
			v = fp[0] - 128;
			if (chans == 2) v = (v + (fp[1] - 128)) / 2;
		} else {
			v = (short)rd16(fp) >> 8;
			if (chans == 2) v = (v + ((short)rd16(fp + 2) >> 8)) / 2;
		}
		s->data[i] = (signed char)v;
	}
	s->len = frames;
	s->rate = rate;
	free(buf);
	num_samples++;
	return s;
}

/* ------------------------------------------------------------------ */
/* Music */

struct Mix_Music {
	char *path;
};

static xmp_context xmp = NULL;
static Mix_Music *current_music = NULL;
static int music_active = 0;
static int music_loops = 0;          /* xmp loop argument: 0 = forever */
static int music_volume = MIX_MAX_VOLUME;

/* ------------------------------------------------------------------ */
/* Mixing */

static void render(void *out, int n)
{
	static short music[RENDER_MAX * 2];
	static int acc[RENDER_MAX * 2];
	int i, c;

	if (music_active) {
		if (xmp_play_buffer(xmp, music, n * 4, music_loops) < 0) {
			music_active = 0;
			memset(music, 0, n * 4);
		}
		for (i = 0; i < n * 2; i++) acc[i] = music[i] * music_volume >> 7;
	} else {
		memset(acc, 0, n * 2 * sizeof(int));
	}

	for (c = 0; c < NUM_CHANNELS; c++) {
		channel_t *ch = &channels[c];
		const signed char *d;
		int vol;
		if (!ch->active) continue;
		d = ch->sample->data;
		vol = ch->volume * 2;      /* 8-bit sample -> 16-bit at volume 128 */
		for (i = 0; i < n; i++) {
			unsigned idx = ch->pos >> 16;
			int v;
			if (idx >= ch->sample->len) {
				if (ch->loops != 0 && ch->sample->len > 0) {
					if (ch->loops > 0) ch->loops--;
					ch->pos -= (unsigned long)ch->sample->len << 16;
					idx = ch->pos >> 16;
					if (idx >= ch->sample->len) { ch->pos = 0; idx = 0; }
				} else {
					ch->active = 0;
					break;
				}
			}
			v = d[idx] * vol;
			acc[i * 2] += v;
			acc[i * 2 + 1] += v;
			ch->pos += ch->step;
		}
	}

	if (frame_bytes == 4) {
		short *o = out;
		for (i = 0; i < n * 2; i++) {
			int v = acc[i];
			o[i] = v > 32767 ? 32767 : (v < -32768 ? -32768 : v);
		}
	} else {
		unsigned char *o = out;
		for (i = 0; i < n; i++) {
			int v = (acc[i * 2] + acc[i * 2 + 1]) >> 9;
			o[i] = (v > 127 ? 127 : (v < -128 ? -128 : v)) + 128;
		}
	}
}

void dos_audio_pump(void)
{
	static int busy = 0;
	static unsigned char out[RENDER_MAX * 4];
	unsigned p, ahead;

	if (!audio_running || busy) return;
	busy = 1;

	p = play_frame();
	ahead = (write_frame - p) % RING_FRAMES;
	if (ahead > LEAD_FRAMES + RENDER_MAX) {
		/* We fell behind the card (a long stall); restart just ahead. */
		write_frame = (p + 64) % RING_FRAMES;
		ahead = 64;
	}
	while (ahead < LEAD_FRAMES) {
		unsigned n = LEAD_FRAMES - ahead;
		if (n > RENDER_MAX) n = RENDER_MAX;
		if (write_frame + n > RING_FRAMES) n = RING_FRAMES - write_frame;
		render(out, n);
		if (dump_file) fwrite(out, frame_bytes, n, dump_file);
		dosmemput(out, n * frame_bytes, ring_addr + write_frame * frame_bytes);
		write_frame = (write_frame + n) % RING_FRAMES;
		ahead += n;
	}
	busy = 0;
}

/* ------------------------------------------------------------------ */
/* SDL_mixer API */

int Mix_OpenAudio(int frequency, Uint16 format, int nchannels, int chunksize)
{
	int i;
	(void)frequency; (void)format; (void)nchannels; (void)chunksize;
	if (audio_running) return 0;
	for (i = 0; i < NUM_CHANNELS; i++) channels[i].volume = MIX_MAX_VOLUME;
	if (!sb_start()) return -1;
	xmp = xmp_create_context();
	if (getenv("MERITOUS_AUDIODUMP")) dump_file = fopen(getenv("MERITOUS_AUDIODUMP"), "wb");
	audio_running = 1;
	return 0;
}

void Mix_CloseAudio(void)
{
	dos_audio_shutdown();
}

void dos_audio_shutdown(void)
{
	if (!audio_running) return;
	audio_running = 0;
	sb_stop();
	if (dump_file) {
		fclose(dump_file);
		dump_file = NULL;
	}
	if (xmp) {
		if (music_active || current_music) {
			xmp_end_player(xmp);
			xmp_release_module(xmp);
		}
		xmp_free_context(xmp);
		xmp = NULL;
	}
	music_active = 0;
	current_music = NULL;
}

int Mix_AllocateChannels(int numchans)
{
	(void)numchans;
	return NUM_CHANNELS;
}

Mix_Chunk *Mix_LoadWAV(const char *file)
{
	sample_t *s = load_sample(file);
	Mix_Chunk *c;
	if (s == NULL) return NULL;
	c = malloc(sizeof(Mix_Chunk));
	if (c) c->sample = s;
	return c;
}

void Mix_FreeChunk(Mix_Chunk *chunk)
{
	free(chunk);   /* the sample data stays cached */
}

int Mix_PlayChannel(int channel, Mix_Chunk *chunk, int loops)
{
	channel_t *ch;
	if (chunk == NULL) return -1;
	if (channel < 0) {
		for (channel = 0; channel < NUM_CHANNELS; channel++)
			if (!channels[channel].active) break;
		if (channel == NUM_CHANNELS) return -1;
	}
	if (channel >= NUM_CHANNELS) return -1;
	if (!audio_running) return channel;

	ch = &channels[channel];
	ch->sample = chunk->sample;
	ch->pos = 0;
	ch->step = ((unsigned long)chunk->sample->rate << 16) / out_rate;
	ch->loops = loops;
	ch->active = 1;
	return channel;
}

int Mix_HaltChannel(int channel)
{
	int i;
	for (i = 0; i < NUM_CHANNELS; i++) {
		if (channel < 0 || channel == i) channels[i].active = 0;
	}
	return 0;
}

int Mix_Playing(int channel)
{
	int i, n = 0;
	if (channel >= 0) return channel < NUM_CHANNELS && channels[channel].active;
	for (i = 0; i < NUM_CHANNELS; i++) n += channels[i].active;
	return n;
}

int Mix_Volume(int channel, int volume)
{
	int i, old;
	if (volume > MIX_MAX_VOLUME) volume = MIX_MAX_VOLUME;
	if (channel < 0) {
		if (volume >= 0)
			for (i = 0; i < NUM_CHANNELS; i++) channels[i].volume = volume;
		return MIX_MAX_VOLUME;
	}
	if (channel >= NUM_CHANNELS) return 0;
	old = channels[channel].volume;
	if (volume >= 0) channels[channel].volume = volume;
	return old;
}

Mix_Music *Mix_LoadMUS(const char *file)
{
	Mix_Music *m;
	FILE *f = fopen(file, "rb");
	if (f == NULL) {
		fprintf(stderr, "Mix_LoadMUS: cannot open %s\n", file);
		return NULL;
	}
	fclose(f);
	m = malloc(sizeof(Mix_Music));
	if (m == NULL) return NULL;
	m->path = strdup(file);
	return m;
}

int Mix_HaltMusic(void)
{
	if (current_music && xmp) {
		xmp_end_player(xmp);
		xmp_release_module(xmp);
	}
	current_music = NULL;
	music_active = 0;
	return 0;
}

void Mix_FreeMusic(Mix_Music *music)
{
	if (music == NULL) return;
	if (music == current_music) Mix_HaltMusic();
	free(music->path);
	free(music);
}

int Mix_PlayMusic(Mix_Music *music, int loops)
{
	Mix_HaltMusic();
	if (music == NULL || !audio_running || xmp == NULL) return -1;
	if (xmp_load_module(xmp, music->path) != 0) {
		fprintf(stderr, "Mix_PlayMusic: cannot load %s\n", music->path);
		return -1;
	}
	if (xmp_start_player(xmp, out_rate, 0) != 0) {
		xmp_release_module(xmp);
		return -1;
	}
	current_music = music;
	music_loops = loops < 0 ? 0 : loops + 1;
	music_active = 1;
	return 0;
}

int Mix_VolumeMusic(int volume)
{
	int old = music_volume;
	if (volume >= 0) music_volume = volume > MIX_MAX_VOLUME ? MIX_MAX_VOLUME : volume;
	return old;
}
