//
//   savedelta.h
//
//   Compact saved games, for systems with little storage (the Dreamcast's
//   VMU holds 100 KB; a normal save is about 600 KB).  Built only when
//   MERITOUS_COMPACT_SAVE is defined.  See savedelta.c.
//
//   This file is part of Meritous, under the GNU GPL version 3 or later.
//

#ifndef MERITOUS_SAVEDELTA_H
#define MERITOUS_SAVEDELTA_H

#include <stddef.h>

#ifdef MERITOUS_COMPACT_SAVE

/* Called by the game (levelblit.c, save.c) */
void sd_new_game(void);                /* pick a seed and seed rand() before generating */
void sd_capture_baseline(void);        /* after InitEnemies(): remember the new dungeon */
void sd_forget_baseline(void);         /* before the ending: free it */
int  sd_exists(const char *name);
void sd_open_write(void);
void sd_putc(unsigned char c);
int  sd_close_write(const char *name); /* 0 on success */
int  sd_open_read(const char *name);   /* regenerates the dungeon; 0 on success */
int  sd_getc(void);
void sd_close_read(void);
int  sd_capturing(void);               /* 1 while the baseline is being serialized */
void sd_test_seed(unsigned int s);     /* testing: the next new game uses this seed */

/* Provided by the platform: where save files are kept. */
int   port_save_store(const char *name, const void *data, size_t len);  /* 0 on success */
void *port_save_load(const char *name, size_t *len);                  /* malloc'd, or NULL */
int   port_save_exists(const char *name);

#endif

#endif
