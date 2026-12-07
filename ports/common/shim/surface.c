/*
 * surface.c - 8-bit paletted surfaces for the ports of Meritous: creation,
 * color-keyed blits with SDL 1.2 clipping, fills, and an 8-bit BMP writer.
 * The screen itself is a surface like any other; each backend shows it in
 * SDL_UpdateRect and handles its palette in SDL_SetPalette.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "SDL.h"
#include "port.h"

SDL_Surface *port_screen = NULL;   /* set by the backend's SDL_SetVideoMode */

/* ------------------------------------------------------------------ */
/* Surfaces */

SDL_Surface *port_create_surface(int w, int h)
{
	void *pixels = calloc((size_t)w * h, 1);
	SDL_Surface *s;
	if (pixels == NULL) {
		port_set_error("Out of memory creating a %dx%d surface", w, h);
		return NULL;
	}
	s = port_surface_from(w, h, pixels);
	if (s == NULL) free(pixels);
	return s;
}

/* A surface whose pixels are the w*h bytes given (malloc'd), which it
 * frees with itself.  NULL, leaving them, if there's no memory. */
SDL_Surface *port_surface_from(int w, int h, void *pixels)
{
	SDL_Surface *s;
	int i;

	s = calloc(1, sizeof(SDL_Surface));
	if (s == NULL) return NULL;
	s->format = calloc(1, sizeof(SDL_PixelFormat));
	if (s->format != NULL) s->format->palette = calloc(1, sizeof(SDL_Palette));
	if (s->format == NULL || s->format->palette == NULL ||
	    (s->format->palette->colors = calloc(256, sizeof(SDL_Color))) == NULL) {
		port_set_error("Out of memory creating a %dx%d surface", w, h);
		SDL_FreeSurface(s);
		return NULL;
	}
	s->format->palette->ncolors = 256;
	s->pixels = pixels;
	for (i = 0; i < 256; i++) {
		SDL_Color *c = &s->format->palette->colors[i];
		c->r = c->g = c->b = i;
	}
	s->format->BitsPerPixel = 8;
	s->format->BytesPerPixel = 1;
	s->w = w;
	s->h = h;
	s->pitch = w;
	s->clip_rect.w = w;
	s->clip_rect.h = h;
	s->refcount = 1;
	return s;
}

SDL_Surface *SDL_CreateRGBSurface(Uint32 flags, int width, int height, int depth,
                                  Uint32 Rmask, Uint32 Gmask, Uint32 Bmask, Uint32 Amask)
{
	(void)flags; (void)Rmask; (void)Gmask; (void)Bmask; (void)Amask;
	if (depth != 8) {
		port_set_error("Only 8-bit surfaces are supported");
		return NULL;
	}
	return port_create_surface(width, height);
}

void SDL_FreeSurface(SDL_Surface *s)
{
	if (s == NULL || s == port_screen) return;
	if (--s->refcount > 0) return;
	if (s->format) {
		if (s->format->palette) free(s->format->palette->colors);
		free(s->format->palette);
		free(s->format);
	}
	free(s->pixels);
	free(s);
}

int SDL_SetColorKey(SDL_Surface *s, Uint32 flag, Uint32 key)
{
	if (s == NULL) return -1;
	if (flag & SDL_SRCCOLORKEY) {
		s->flags |= SDL_SRCCOLORKEY;
		s->format->colorkey = key & 0xFF;
	} else {
		s->flags &= ~SDL_SRCCOLORKEY;
	}
	return 0;
}

/* Copies a row of pixels between different surfaces; a port can supply a
 * faster one (the DSi's newlib memcpy is slow for misaligned rows). */
#ifndef PORT_COPY_ROW
#define PORT_COPY_ROW memcpy
#endif

/* Same clipping as SDL 1.2's SDL_UpperBlit: clip the source rectangle to the
 * source surface, then the destination to its clip rectangle, and report the
 * final destination rectangle back through dstrect. */
int SDL_BlitSurface(SDL_Surface *src, SDL_Rect *srcrect, SDL_Surface *dst, SDL_Rect *dstrect)
{
	int sx, sy, w, h, dx, dy;
	int y;
	SDL_Rect *clip;

	if (src == NULL || dst == NULL) return -1;

	dx = dstrect ? dstrect->x : 0;
	dy = dstrect ? dstrect->y : 0;
	if (srcrect) {
		sx = srcrect->x; sy = srcrect->y;
		w = srcrect->w;  h = srcrect->h;
		if (sx < 0) { w += sx; dx -= sx; sx = 0; }
		if (sy < 0) { h += sy; dy -= sy; sy = 0; }
		if (w > src->w - sx) w = src->w - sx;
		if (h > src->h - sy) h = src->h - sy;
	} else {
		sx = sy = 0;
		w = src->w; h = src->h;
	}

	clip = &dst->clip_rect;
	if (dx < clip->x) { w -= clip->x - dx; sx += clip->x - dx; dx = clip->x; }
	if (dy < clip->y) { h -= clip->y - dy; sy += clip->y - dy; dy = clip->y; }
	if (dx + w > clip->x + clip->w) w = clip->x + clip->w - dx;
	if (dy + h > clip->y + clip->h) h = clip->y + clip->h - dy;

	if (w <= 0 || h <= 0) {
		if (dstrect) { dstrect->w = 0; dstrect->h = 0; }
		return 0;
	}
	if (dstrect) {
		dstrect->x = dx; dstrect->y = dy;
		dstrect->w = w;  dstrect->h = h;
	}

#ifdef PORT_HWBLIT
	if (port_hw_active && dst == port_screen && src != dst && !(src->flags & SDL_SRCCOLORKEY)) {
		port_hw_blit(src, sx, sy, w, h, dx, dy);
		return 0;
	}
#endif
	if (src->flags & SDL_SRCCOLORKEY) {
		Uint8 key = src->format->colorkey;
		for (y = 0; y < h; y++) {
			const Uint8 *s = (const Uint8 *)src->pixels + (sy + y) * src->pitch + sx;
			Uint8 *d = (Uint8 *)dst->pixels + (dy + y) * dst->pitch + dx;
			int x;
			for (x = 0; x < w; x++) {
				if (s[x] != key) d[x] = s[x];
			}
		}
	} else if (src != dst) {
		/* Different surfaces never overlap.  memcpy is much faster than
		 * memmove on some C libraries (newlib on the Dreamcast) for the
		 * short, misaligned rows of the map's 32x32 tiles. */
		for (y = 0; y < h; y++) {
			PORT_COPY_ROW((Uint8 *)dst->pixels + (dy + y) * dst->pitch + dx,
			              (const Uint8 *)src->pixels + (sy + y) * src->pitch + sx, w);
		}
	} else {
		for (y = 0; y < h; y++) {
			memmove((Uint8 *)dst->pixels + (dy + y) * dst->pitch + dx,
			        (const Uint8 *)src->pixels + (sy + y) * src->pitch + sx, w);
		}
	}
	return 0;
}

int SDL_FillRect(SDL_Surface *dst, SDL_Rect *dstrect, Uint32 color)
{
	int x0, y0, x1, y1, y;
	SDL_Rect *clip;

	if (dst == NULL) return -1;
	clip = &dst->clip_rect;
	if (dstrect) {
		x0 = dstrect->x; y0 = dstrect->y;
		x1 = x0 + dstrect->w; y1 = y0 + dstrect->h;
	} else {
		x0 = clip->x; y0 = clip->y;
		x1 = clip->x + clip->w; y1 = clip->y + clip->h;
	}
	if (x0 < clip->x) x0 = clip->x;
	if (y0 < clip->y) y0 = clip->y;
	if (x1 > clip->x + clip->w) x1 = clip->x + clip->w;
	if (y1 > clip->y + clip->h) y1 = clip->y + clip->h;
	if (x1 <= x0 || y1 <= y0) {
		if (dstrect) { dstrect->w = 0; dstrect->h = 0; }
		return 0;
	}
	if (dstrect) {
		dstrect->x = x0; dstrect->y = y0;
		dstrect->w = x1 - x0; dstrect->h = y1 - y0;
	}
#ifdef PORT_HWBLIT
	if (port_hw_active && dst == port_screen) {
		port_hw_fill(x0, y0, x1 - x0, y1 - y0, color & 0xFF);
		return 0;
	}
#endif
	for (y = y0; y < y1; y++) {
		memset((Uint8 *)dst->pixels + y * dst->pitch + x0, color & 0xFF, x1 - x0);
	}
	return 0;
}

int SDL_ShowCursor(int toggle) { (void)toggle; return 0; }
void SDL_WM_SetCaption(const char *title, const char *icon) { (void)title; (void)icon; }
void SDL_WM_SetIcon(SDL_Surface *icon, Uint8 *mask) { (void)icon; (void)mask; }

/* ------------------------------------------------------------------ */
/* 8-bit BMP writer (screenshots, map dumps) */

static void put16(FILE *f, unsigned v) { fputc(v & 0xFF, f); fputc((v >> 8) & 0xFF, f); }
static void put32(FILE *f, unsigned long v) { put16(f, v & 0xFFFF); put16(f, (v >> 16) & 0xFFFF); }

int port_save_bmp(SDL_Surface *s, const SDL_Color *pal, const char *file)
{
	FILE *f;
	int row_size, y, i;
	unsigned long data_size;
	static const Uint8 pad[3] = {0, 0, 0};

	if (s == NULL) return -1;
	f = fopen(file, "wb");
	if (f == NULL) {
		port_set_error("Could not open %s", file);
		return -1;
	}
	row_size = (s->w + 3) & ~3;
	data_size = (unsigned long)row_size * s->h;

	fputc('B', f); fputc('M', f);
	put32(f, 14 + 40 + 1024 + data_size);
	put32(f, 0);
	put32(f, 14 + 40 + 1024);
	put32(f, 40);
	put32(f, s->w);
	put32(f, s->h);
	put16(f, 1);
	put16(f, 8);
	put32(f, 0);
	put32(f, data_size);
	put32(f, 2835);
	put32(f, 2835);
	put32(f, 256);
	put32(f, 0);
	for (i = 0; i < 256; i++) {
		const SDL_Color *c = &pal[i];
		fputc(c->b, f); fputc(c->g, f); fputc(c->r, f); fputc(0, f);
	}
	for (y = s->h - 1; y >= 0; y--) {
		fwrite((Uint8 *)s->pixels + y * s->pitch, 1, s->w, f);
		fwrite(pad, 1, row_size - s->w, f);
	}
	fclose(f);
	return 0;
}

int SDL_SaveBMP(SDL_Surface *s, const char *file)
{
	if (s == NULL) return -1;
	return port_save_bmp(s, s->format->palette->colors, file);
}
