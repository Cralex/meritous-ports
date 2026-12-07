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
/* stb keeps its error message thread-local, read with rdhwr, which the
 * N64's VR4300 lacks: a failed load crashed there.  The ports have one
 * game thread. */
#define STBI_NO_THREAD_LOCALS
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
 * greyscale, RGB, palette, grey+alpha or RGBA image, or a damaged one.
 *
 * The image is inflated a row at a time, into one of two rows (the one
 * before is needed to undo the filters), so a large image needs little
 * more memory than its own pixels.  With rowv (zeroed, a pointer for each
 * row), each row goes in a block of its own rather than all in one, and
 * the result is rowv: the N64 keeps the ending's 1280x960 circuit that way
 * (port_img_load_rows), having no 1.2 MB block free by then. */
static unsigned char *decode_png(const unsigned char *buf, size_t len, int *pw, int *ph, unsigned char **rowv)
{
	static const unsigned char sig[8] = { 137, 'P', 'N', 'G', 13, 10, 26, 10 };
	static const int channels[7] = { 1, 0, 3, 1, 2, 0, 4 };
	unsigned char pal[256 * 3];
	unsigned char *rows = NULL, *out = NULL, *cur, *prev;
	size_t pos = 8, stride = 0, i;
	unsigned w = 0, h = 0, y;
	int type = -1, bpp = 0, ok = 0, started = 0;
	z_stream z;

	if (len < 8 || memcmp(buf, sig, 8) != 0) return NULL;
	memset(pal, 0, sizeof(pal));
	memset(&z, 0, sizeof(z));
	if (inflateInit(&z) != Z_OK) return NULL;

	/* The chunks before the image data. */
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
		} else if (memcmp(tag, "PLTE", 4) == 0) {
			memcpy(pal, data, clen < sizeof(pal) ? clen : sizeof(pal));
		} else if (memcmp(tag, "IDAT", 4) == 0) {
			break;
		} else if (memcmp(tag, "IEND", 4) == 0) {
			goto done;
		}
		pos += (size_t)clen + 12;
	}
	if (stride == 0 || pos + 12 > len) goto done;

	rows = calloc(2, stride);
	out = rowv != NULL ? (unsigned char *)rowv : malloc((size_t)w * h);
	if (rows == NULL || out == NULL) goto done;
	cur = rows;
	prev = rows + stride;                       /* zeros: the row above the first */

	for (y = 0; y < h; y++) {
		unsigned char *p = cur + 1;
		const unsigned char *q = prev + 1;
		size_t n = stride - 1;
		z.next_out = cur;
		z.avail_out = (unsigned)stride;
		while (z.avail_out > 0) {
			int r = inflate(&z, Z_NO_FLUSH);
			if (r == Z_STREAM_END) {
				if (z.avail_out > 0) goto done;
				break;
			}
			if (r != Z_OK && r != Z_BUF_ERROR) goto done;
			if (z.avail_out > 0 && z.avail_in == 0) {   /* on to the next IDAT chunk */
				unsigned clen;
				if (started) pos += (size_t)get32(buf + pos) + 12;
				started = 1;
				while (pos + 12 <= len && memcmp(buf + pos + 4, "IDAT", 4) != 0)
					pos += (size_t)get32(buf + pos) + 12;
				if (pos + 12 > len) goto done;
				clen = get32(buf + pos);
				if (clen > len - pos - 12) goto done;
				z.next_in = (unsigned char *)buf + pos + 8;
				z.avail_in = clen;
			}
		}
		/* Undo the row's filter. */
		switch (cur[0]) {
		case 0: break;
		case 1: for (i = bpp; i < n; i++) p[i] += p[i - bpp]; break;
		case 2: for (i = 0; i < n; i++) p[i] += q[i]; break;
		case 3:
			for (i = 0; i < n; i++)
				p[i] += ((i >= (size_t)bpp ? p[i - bpp] : 0) + q[i]) >> 1;
			break;
		case 4:
			for (i = 0; i < n; i++)
				p[i] += paeth(i >= (size_t)bpp ? p[i - bpp] : 0, q[i], i >= (size_t)bpp ? q[i - bpp] : 0);
			break;
		default: goto done;
		}
		{
			unsigned char *o = rowv ? (rowv[y] = malloc(w)) : out + (size_t)y * w;
			const unsigned char *s = p;
			unsigned x;
			if (o == NULL) goto done;
			for (x = 0; x < w; x++, s += bpp) {
				switch (type) {
				case 0: case 4: o[x] = s[0]; break;
				case 2: case 6: o[x] = luminance(s[0], s[1], s[2]); break;
				case 3: o[x] = luminance(pal[s[0] * 3], pal[s[0] * 3 + 1], pal[s[0] * 3 + 2]); break;
				}
			}
		}
		{ unsigned char *t = cur; cur = prev; prev = t; }
		if ((y + 1) % (PUMP_BYTES / stride + 1) == 0) port_audio_pump();
	}
	*pw = (int)w;
	*ph = (int)h;
	ok = 1;

done:
	inflateEnd(&z);
	free(rows);
	if (!ok) {
		if (rowv != NULL) {
			unsigned k;
			for (k = 0; k < h; k++) free(rowv[k]);
		} else free(out);
		return NULL;
	}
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
		data = decode_png(buf, len, &w, &h, NULL);
		if (data == NULL) data = stbi_load_from_memory(buf, (int)len, &w, &h, &comp, 1);
		free(buf);
	}
	if (data == NULL) {
		port_set_error("IMG_Load: %s: %s", file, readable ? stbi_failure_reason() : "cannot read the file");
		fprintf(stderr, "%s\n", SDL_GetError());
		return NULL;
	}
	/* The surface takes the decoded pixels (malloc'd; stbi_image_free() is
	 * free()) rather than a copy. */
	s = port_surface_from(w, h, data);
	if (s == NULL) free(data);
	return s;
}

/* A whole image as rows in blocks of their own (rows[0] to rows[h - 1]),
 * for an image too large to find one block for; NULL if it can't be
 * loaded.  port_img_free_rows frees them. */
unsigned char **port_img_load_rows(const char *file, int *w, int *h)
{
	unsigned char *buf, **rowv = NULL;
	size_t len = 0;
	buf = read_file(file, &len);
	if (buf != NULL && len > 24 && memcmp(buf + 12, "IHDR", 4) == 0) {
		unsigned ih = get32(buf + 20);
		if (ih > 0 && ih <= 8192) rowv = calloc(ih, sizeof(*rowv));
		if (rowv != NULL && decode_png(buf, len, w, h, rowv) == NULL) {
			free(rowv);
			rowv = NULL;
		}
	}
	free(buf);
	if (rowv == NULL) {
		port_set_error("port_img_load_rows: %s: cannot load it", file);
		fprintf(stderr, "%s\n", SDL_GetError());
	}
	return rowv;
}

void port_img_free_rows(unsigned char **rows, int h)
{
	int i;
	if (rows == NULL) return;
	for (i = 0; i < h; i++) free(rows[i]);
	free(rows);
}
