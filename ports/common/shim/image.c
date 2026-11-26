/*
 * image.c - IMG_Load for the ports of Meritous.
 *
 * The game's images are 8-bit, non-interlaced PNGs (greyscale, RGB or
 * palette).  Those are decoded here with zlib, a piece at a time, calling
 * port_audio_pump() in between: decoding the title screen takes about half
 * a second on a slow machine, and on DOS, where sound is mixed on the game
 * thread, the music used to drop out whenever a large image was loaded
 * (starting the title music, and the first frame after Continue).  Any
 * other PNG goes to stb_image.  Both give the same pixels.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include "stb_image.h"

#include "SDL_image.h"
#include "port.h"

#define PUMP_BYTES 8192   /* decoded bytes between calls to port_audio_pump() */

static unsigned get32(const unsigned char *p)
{
	return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3];
}

/* The same conversion stb_image uses for one-component output. */
static unsigned char luminance(int r, int g, int b)
{
	return (unsigned char)((r * 77 + g * 150 + b * 29) >> 8);
}

static int paeth(int a, int b, int c)
{
	int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
	if (pa <= pb && pa <= pc) return a;
	return pb <= pc ? b : c;
}

/* Decodes the PNG in buf to one byte per pixel.  Returns NULL (and leaves
 * the file to stb_image) for anything other than an 8-bit, non-interlaced
 * greyscale, RGB, palette, grey+alpha or RGBA image, or a damaged one. */
static unsigned char *decode_png(const unsigned char *buf, size_t len, int *pw, int *ph)
{
	static const unsigned char sig[8] = { 137, 'P', 'N', 'G', 13, 10, 26, 10 };
	static const int channels[7] = { 1, 0, 3, 1, 2, 0, 4 };
	unsigned char pal[256 * 3];
	unsigned char *raw = NULL, *out = NULL, *prev, *row;
	size_t pos = 8, raw_len = 0, stride = 0, i;
	unsigned w = 0, h = 0, y;
	int type = -1, bpp = 0, ok = 0, ended = 0;
	z_stream z;

	if (len < 8 || memcmp(buf, sig, 8) != 0) return NULL;
	memset(pal, 0, sizeof(pal));
	memset(&z, 0, sizeof(z));
	if (inflateInit(&z) != Z_OK) return NULL;

	while (pos + 12 <= len) {
		unsigned clen = get32(buf + pos);
		const unsigned char *tag = buf + pos + 4, *data = buf + pos + 8;
		if (clen > len - pos - 12) goto done;
		if (memcmp(tag, "IHDR", 4) == 0 && clen >= 13) {
			w = get32(data);
			h = get32(data + 4);
			type = data[9];
			if (data[8] != 8 || data[12] != 0 || type > 6 || channels[type] == 0) goto done;
			if (w == 0 || h == 0 || w > 8192 || h > 8192) goto done;
			bpp = channels[type];
			stride = (size_t)w * bpp + 1;
			raw_len = stride * h;
			raw = malloc(raw_len);
			if (raw == NULL) goto done;
			z.next_out = raw;
			z.avail_out = 0;
		} else if (memcmp(tag, "PLTE", 4) == 0) {
			memcpy(pal, data, clen < sizeof(pal) ? clen : sizeof(pal));
		} else if (memcmp(tag, "IDAT", 4) == 0) {
			if (raw == NULL) goto done;
			z.next_in = (unsigned char *)data;
			z.avail_in = clen;
			while (z.avail_in > 0 && !ended) {
				size_t left = raw_len - (size_t)(z.next_out - raw);
				int r;
				if (left == 0) break;
				z.avail_out = left < PUMP_BYTES ? (unsigned)left : PUMP_BYTES;
				r = inflate(&z, Z_NO_FLUSH);
				if (r == Z_STREAM_END) ended = 1;
				else if (r != Z_OK && r != Z_BUF_ERROR) goto done;
				port_audio_pump();
			}
		} else if (memcmp(tag, "IEND", 4) == 0) {
			break;
		}
		pos += (size_t)clen + 12;
	}
	if (raw == NULL || (size_t)(z.next_out - raw) != raw_len) goto done;

	/* Undo the row filters, in place. */
	prev = NULL;
	for (y = 0; y < h; y++) {
		row = raw + y * stride;
		unsigned char *p = row + 1, *q = prev ? prev + 1 : NULL;
		size_t n = stride - 1;
		switch (row[0]) {
		case 0: break;
		case 1: for (i = bpp; i < n; i++) p[i] += p[i - bpp]; break;
		case 2: if (q) for (i = 0; i < n; i++) p[i] += q[i]; break;
		case 3:
			for (i = 0; i < n; i++)
				p[i] += ((i >= (size_t)bpp ? p[i - bpp] : 0) + (q ? q[i] : 0)) >> 1;
			break;
		case 4:
			for (i = 0; i < n; i++)
				p[i] += paeth(i >= (size_t)bpp ? p[i - bpp] : 0, q ? q[i] : 0,
				              (q && i >= (size_t)bpp) ? q[i - bpp] : 0);
			break;
		default: goto done;
		}
		prev = row;
		if ((y + 1) % (PUMP_BYTES / stride + 1) == 0) port_audio_pump();
	}

	out = malloc((size_t)w * h);
	if (out == NULL) goto done;
	for (y = 0; y < h; y++) {
		const unsigned char *p = raw + y * stride + 1;
		unsigned char *o = out + (size_t)y * w;
		unsigned x;
		for (x = 0; x < w; x++, p += bpp) {
			switch (type) {
			case 0: case 4: o[x] = p[0]; break;
			case 2: case 6: o[x] = luminance(p[0], p[1], p[2]); break;
			case 3: o[x] = luminance(pal[p[0] * 3], pal[p[0] * 3 + 1], pal[p[0] * 3 + 2]); break;
			}
		}
	}
	*pw = (int)w;
	*ph = (int)h;
	ok = 1;

done:
	inflateEnd(&z);
	free(raw);
	if (!ok) { free(out); return NULL; }
	return out;
}

static unsigned char *read_file(const char *file, size_t *len)
{
	FILE *f = fopen(file, "rb");
	unsigned char *buf = NULL;
	long n;
	if (f == NULL) return NULL;
	if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 0) {
		rewind(f);
		buf = malloc((size_t)n);
		if (buf != NULL && fread(buf, 1, (size_t)n, f) != (size_t)n) {
			free(buf);
			buf = NULL;
		}
		*len = (size_t)n;
	}
	fclose(f);
	return buf;
}

SDL_Surface *IMG_Load(const char *file)
{
	int w = 0, h = 0, comp, readable;
	unsigned char *data = NULL, *buf;
	size_t len = 0;
	SDL_Surface *s;

	/* One byte per pixel: greyscale PNGs load unchanged; colour ones become
	 * luminance, matching the game's greyscale logical palette. */
	buf = read_file(file, &len);
	readable = buf != NULL;
	if (readable) {
		port_audio_pump();
		data = decode_png(buf, len, &w, &h);
		if (data == NULL) data = stbi_load_from_memory(buf, (int)len, &w, &h, &comp, 1);
		free(buf);
	}
	if (data == NULL) {
		port_set_error("IMG_Load: %s: %s", file, readable ? stbi_failure_reason() : "cannot read the file");
		fprintf(stderr, "%s\n", SDL_GetError());
		return NULL;
	}
	s = port_create_surface(w, h);
	if (s != NULL) memcpy(s->pixels, data, (size_t)w * h);
	free(data);   /* stbi_image_free() is free() */
	return s;
}
