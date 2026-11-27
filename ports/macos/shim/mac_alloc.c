/*
 * mac_alloc.c - memory allocation for the game and the common shim in the
 * classic Mac OS port (mac_compat.h maps malloc, calloc, realloc, free and
 * strdup here).
 *
 * Retro68's malloc() calls the Memory Manager's NewPtr() for every block,
 * and free() DisposePtr().  The game keeps around 10,000 monsters and
 * gems as separate small blocks, and with that many blocks in the heap each
 * call gets slow: quitting to the title (freeing them all) took 0.7 s in
 * QEMU and several seconds on slower emulators, and every bullet fired
 * paid the same cost.
 *
 * Small blocks (up to 1 KB) here come from 64 KB chunks, with one free list
 * per size class (multiples of 16 bytes), so allocating and freeing take a
 * few instructions.  Freed small blocks are kept for reuse, not returned to
 * the system: the game frees and allocates the same kinds of block over
 * and over.  Larger blocks still get a NewPtr() each.
 *
 * Every block starts with an 8-byte header: its size class (or LARGE) and
 * the size asked for.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <MacMemory.h>

#define STEP        16
#define MAX_SMALL   1024                  /* largest small block, header included */
#define NUM_CLASSES (MAX_SMALL / STEP)
#define CHUNK       (64 * 1024)
#define LARGE       0xFFFFFFFFUL

typedef struct header {
	unsigned long cls;      /* size class, or LARGE */
	unsigned long size;     /* bytes asked for */
} header;

typedef struct free_block {
	header h;
	struct free_block *next;
} free_block;

static free_block *free_lists[NUM_CLASSES];
static char *chunk_next = NULL;
static char *chunk_end = NULL;

void *mac_malloc(size_t size)
{
	size_t total = size + sizeof(header);
	header *h;

	if (total < size) { errno = ENOMEM; return NULL; }
	if (total <= MAX_SMALL) {
		unsigned long cls = (total - 1) / STEP;        /* 0: up to 16 bytes */
		size_t block = (cls + 1) * STEP;
		free_block *f = free_lists[cls];
		if (f != NULL) {
			free_lists[cls] = f->next;
			h = &f->h;
		} else {
			if (chunk_next == NULL || (size_t)(chunk_end - chunk_next) < block) {
				chunk_next = NewPtr(CHUNK);
				if (chunk_next == NULL) { errno = ENOMEM; return NULL; }
				chunk_end = chunk_next + CHUNK;
			}
			h = (header *)chunk_next;
			chunk_next += block;
		}
		h->cls = cls;
	} else {
		h = (header *)NewPtr(total);
		if (h == NULL) { errno = ENOMEM; return NULL; }
		h->cls = LARGE;
	}
	h->size = size;
	return h + 1;
}

void mac_free(void *p)
{
	header *h;
	if (p == NULL) return;
	h = (header *)p - 1;
	if (h->cls == LARGE) {
		DisposePtr((Ptr)h);
	} else {
		free_block *f = (free_block *)h;
		f->next = free_lists[h->cls];
		free_lists[h->cls] = f;
	}
}

void *mac_calloc(size_t n, size_t size)
{
	void *p;
	if (size != 0 && n > (size_t)-1 / size) { errno = ENOMEM; return NULL; }
	p = mac_malloc(n * size);
	if (p != NULL) memset(p, 0, n * size);
	return p;
}

void *mac_realloc(void *p, size_t size)
{
	header *h;
	void *q;
	if (p == NULL) return mac_malloc(size);
	if (size == 0) { mac_free(p); return NULL; }
	h = (header *)p - 1;
	/* Still fits the block it's in. */
	if (h->cls != LARGE && size + sizeof(header) <= (h->cls + 1) * STEP) {
		h->size = size;
		return p;
	}
	q = mac_malloc(size);
	if (q == NULL) return NULL;
	memcpy(q, p, h->size < size ? h->size : size);
	mac_free(p);
	return q;
}

char *mac_strdup(const char *s)
{
	size_t n = strlen(s) + 1;
	char *p = mac_malloc(n);
	if (p != NULL) memcpy(p, s, n);
	return p;
}
