/*
 * mixer.c - SDL_mixer subset for the ports of Meritous: a sound-effect
 * mixer for the game's WAV files and libxmp-lite for its MOD/S3M/XM music.
 *
 * The backend opens the sound device with port_audio_start() and calls
 * port_mix() to fill its buffer, either from the game thread or from a
 * thread of its own (see port.h).  Effects are kept as 8-bit mono at their
 * own rate and resampled while mixing.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "xmp.h"
#include "SDL_mixer.h"
#include "port.h"

#define RENDER_MAX   1024            /* frames mixed per step */
#define NUM_CHANNELS 16

static int audio_running = 0;
static int out_rate = 22050;
static int out_stereo16 = 1;         /* 16-bit stereo, or 8-bit unsigned mono */

/* Developer aid: MERITOUS_AUDIODUMP=<file> saves the mixed output as raw
 * PCM (in the output format, at out_rate). */
static FILE *dump_file = NULL;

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
static unsigned char *module_data = NULL;   /* the current module's file */
static int music_active = 0;
static int music_paused = 0;         /* Mix_PauseMusic: kept, not mixed */
static int music_loops = 0;          /* xmp loop argument: 0 = forever */
static int music_volume = MIX_MAX_VOLUME;

/* ------------------------------------------------------------------ */
/* Mixing */

static void render(void *out, int n)
{
	static short music[RENDER_MAX * 2];
	static int acc[RENDER_MAX * 2];
	int i, c;

	if (music_active && !music_paused) {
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

	if (out_stereo16) {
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

void port_mix(void *out, int frames)
{
	unsigned char *p = out;
	int frame_bytes = out_stereo16 ? 4 : 1;

	while (frames > 0) {
		int n = frames > RENDER_MAX ? RENDER_MAX : frames;
		render(p, n);
		if (dump_file) fwrite(p, frame_bytes, n, dump_file);
		p += n * frame_bytes;
		frames -= n;
	}
}

/* ------------------------------------------------------------------ */
/* SDL_mixer API */

int Mix_OpenAudio(int frequency, Uint16 format, int nchannels, int chunksize)
{
	int i;
	(void)frequency; (void)format; (void)nchannels; (void)chunksize;
	if (audio_running) return 0;
	for (i = 0; i < NUM_CHANNELS; i++) channels[i].volume = MIX_MAX_VOLUME;
	xmp = xmp_create_context();
	if (xmp == NULL) return -1;
	if (getenv("MERITOUS_AUDIODUMP")) dump_file = fopen(getenv("MERITOUS_AUDIODUMP"), "wb");
	/* Set before starting: a backend with its own thread may call port_mix
	 * as soon as the device is open. */
	audio_running = 1;
	if (!port_audio_start(&out_rate, &out_stereo16)) {
		audio_running = 0;
		xmp_free_context(xmp);
		xmp = NULL;
		if (dump_file) fclose(dump_file);
		dump_file = NULL;
		return -1;
	}
	return 0;
}

void Mix_CloseAudio(void)
{
	if (!audio_running) return;
	port_audio_stop();
	audio_running = 0;
	if (dump_file) {
		fclose(dump_file);
		dump_file = NULL;
	}
	if (xmp) {
		if (current_music) {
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
	port_audio_lock();
	if (channel < 0) {
		for (channel = 0; channel < NUM_CHANNELS; channel++)
			if (!channels[channel].active) break;
	}
	if (channel >= NUM_CHANNELS) {
		port_audio_unlock();
		return -1;
	}
	if (audio_running) {
		ch = &channels[channel];
		ch->sample = chunk->sample;
		ch->pos = 0;
		ch->step = ((unsigned long)chunk->sample->rate << 16) / out_rate;
		ch->loops = loops;
		ch->active = 1;
	}
	port_audio_unlock();
	return channel;
}

int Mix_HaltChannel(int channel)
{
	int i;
	port_audio_lock();
	for (i = 0; i < NUM_CHANNELS; i++) {
		if (channel < 0 || channel == i) channels[i].active = 0;
	}
	port_audio_unlock();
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

/* A paused track keeps its place and isn't mixed, which saves the time
 * mixing it takes (MERITOUS_PAUSE_MUSIC).  Halting or playing music ends a
 * pause. */
void Mix_PauseMusic(void)
{
	port_audio_lock();
	music_paused = 1;
	port_audio_unlock();
}

void Mix_ResumeMusic(void)
{
	port_audio_lock();
	music_paused = 0;
	port_audio_unlock();
}

int Mix_HaltMusic(void)
{
	port_audio_lock();
	music_active = 0;
	music_paused = 0;
	if (current_music && xmp) {
		xmp_end_player(xmp);
		xmp_release_module(xmp);
	}
	current_music = NULL;
	port_audio_unlock();
	free(module_data);
	module_data = NULL;
	return 0;
}

void Mix_FreeMusic(Mix_Music *music)
{
	if (music == NULL) return;
	if (music == current_music) Mix_HaltMusic();
	free(music->path);
	free(music);
}

/* Reads a whole file, calling port_audio_pump() between pieces. */
static unsigned char *read_whole(const char *file, long *len)
{
	FILE *f = fopen(file, "rb");
	unsigned char *buf = NULL;
	long n, done = 0;
	if (f == NULL) return NULL;
	if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0
	    && (buf = malloc(n)) != NULL) {
		while (done < n) {
			size_t piece = n - done > 16384 ? 16384 : (size_t)(n - done);
			if (fread(buf + done, 1, piece, f) != piece) break;
			done += piece;
			port_audio_pump();
		}
		if (done != n) { free(buf); buf = NULL; }
	}
	fclose(f);
	*len = done;
	return buf;
}

/* The module is read into memory and loaded from there (libxmp's own file
 * loader needs stat(), which not every port's C library has), without
 * holding the audio lock, so a mixer thread keeps playing the effects
 * while a slow disc read is in progress: with music_active clear, render()
 * does not touch the xmp context.  libxmp may refer to the module data
 * until it is released, so the buffer is kept until then. */
int Mix_PlayMusic(Mix_Music *music, int loops)
{
	int ok;
	long len;
	Mix_HaltMusic();
	if (music == NULL || !audio_running || xmp == NULL) return -1;
	module_data = read_whole(music->path, &len);
	if (module_data == NULL || xmp_load_module_from_memory(xmp, module_data, len) != 0) {
		fprintf(stderr, "Mix_PlayMusic: cannot load %s\n", music->path);
		free(module_data);
		module_data = NULL;
		return -1;
	}
	port_audio_lock();
	ok = xmp_start_player(xmp, out_rate, 0) == 0;
	if (ok) {
		current_music = music;
		music_loops = loops < 0 ? 0 : loops + 1;
		music_active = 1;
	}
	port_audio_unlock();
	if (!ok) {
		xmp_release_module(xmp);
		return -1;
	}
	return 0;
}

int Mix_VolumeMusic(int volume)
{
	int old = music_volume;
	if (volume >= 0) music_volume = volume > MIX_MAX_VOLUME ? MIX_MAX_VOLUME : volume;
	return old;
}
