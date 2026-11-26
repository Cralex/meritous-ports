/* SDL_image.h - IMG_Load for the ports of Meritous (PNG via stb_image). */
#ifndef MERITOUS_PORT_SDL_IMAGE_H
#define MERITOUS_PORT_SDL_IMAGE_H

#include "SDL.h"

/* Loads an image as an 8-bit surface with a greyscale palette.  Meritous's
 * PNGs are greyscale, and colour images are converted to luminance, which is
 * what blitting them onto the game's greyscale logical palette did. */
SDL_Surface *IMG_Load(const char *file);

#endif
