/* dos_image.c - IMG_Load for the DOS port of Meritous, using stb_image. */
#include <stdio.h>
#include <string.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include "stb_image.h"

#include "SDL_image.h"
#include "dos_internal.h"

SDL_Surface *IMG_Load(const char *file)
{
	int w, h, comp;
	unsigned char *data;
	SDL_Surface *s;

	/* One component: greyscale PNGs load unchanged; colour ones become
	 * luminance, matching the game's greyscale logical palette. */
	data = stbi_load(file, &w, &h, &comp, 1);
	if (data == NULL) {
		dos_set_error("IMG_Load: %s: %s", file, stbi_failure_reason());
		fprintf(stderr, "%s\n", SDL_GetError());
		return NULL;
	}
	s = dos_create_surface(w, h);
	if (s != NULL) memcpy(s->pixels, data, (size_t)w * h);
	stbi_image_free(data);
	return s;
}
