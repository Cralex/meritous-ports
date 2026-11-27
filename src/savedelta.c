//
//   savedelta.c
//
//   Compact saved games, for systems with little storage.  Built only when
//   MERITOUS_COMPACT_SAVE is defined; otherwise the game writes its usual
//   gzip file.
//
//   A normal save holds the whole dungeon: about 2 MB of map, room and
//   monster data, almost all of it exactly as the generator made it.  Here
//   the dungeon is generated from a seed that is kept in the save.  At the
//   start of a game, the freshly generated dungeon is serialized with the
//   game's own save functions into a "baseline" kept in memory.  A save
//   serializes the current state the same way, and stores only how it
//   differs from the baseline: runs copied from the baseline and literal
//   bytes in between, compressed with zlib.  Loading regenerates the
//   dungeon from the seed, rebuilds the baseline, and feeds the reconstructed
//   save to the game's own load functions.
//
//   File layout (little-endian):
//     "MRSD" version (1 or 2, see SD_VERSION) 0 0 0, seed, baseline length, baseline CRC-32,
//     save length, save CRC-32, compressed length, then the compressed ops.
//   Each op is: literal count (varint), the literal bytes, then where the
//   copy starts relative to where the previous one ended plus the literals
//   (signed varint), and the copy length (varint).
//
//   This file is part of Meritous, under the GNU GPL version 3 or later.
//

#ifdef MERITOUS_COMPACT_SAVE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include <SDL.h>

#include "savedelta.h"

/* Game functions used to regenerate and serialize the dungeon */
extern int game_load;
void RandomGenerateMap(void);
void InitEnemies(void);
void DestroyDungeon(void);
void DestroyThings(void);
void FWChar(unsigned char i);
void WriteMapData(void);
void WriteCreatureData(void);

/* Version 1: the dungeon was generated with the original game's checkpoint
 * tiles (legacy_checkpoints in mapgen.c); 2: with the fixed ones.  A save
 * keeps the version its dungeon was generated with, so loading regenerates
 * the same dungeon (its CRC must match) in one pass. */
#define SD_VERSION   2
extern int legacy_checkpoints;
#define HEADER_LEN   32
#define BLOCK        16           /* baseline blocks indexed for matching */
#define HASH_BITS    17

enum { SINK_NONE, SINK_COUNT, SINK_BASELINE, SINK_ENCODE };
static int sink = SINK_NONE;

static unsigned int seed;
static unsigned char *base = NULL;
static size_t base_len = 0, base_fill = 0;
static unsigned long base_crc = 0;

/* ------------------------------------------------------------------ */
/* Baseline */

static int test_seed_set = 0;
static unsigned int test_seed;

void sd_test_seed(unsigned int s)
{
	test_seed = s;
	test_seed_set = 1;
}

void sd_new_game(void)
{
	legacy_checkpoints = 0;   /* new games get the fixed checkpoint tiles */
	seed = (unsigned int)rand() ^ ((unsigned int)SDL_GetTicks() << 16);
	if (test_seed_set) seed = test_seed;
	srand(seed);
}

int sd_capturing(void)
{
	return sink == SINK_COUNT || sink == SINK_BASELINE;
}

static void serialize_dungeon(void)
{
	FWChar(0x7C);
	WriteMapData();
	WriteCreatureData();
}

/* Serializes the dungeon twice: once to measure it, once to fill an
 * exactly sized buffer, so the 2 MB baseline is never reallocated. */
void sd_capture_baseline(void)
{
	free(base);
	base = NULL;
	base_len = base_fill = 0;

	sink = SINK_COUNT;
	serialize_dungeon();
	base = malloc(base_len);
	if (base == NULL) {
		fprintf(stderr, "Not enough memory to keep the dungeon for saving.\n");
		base_len = 0;
		sink = SINK_NONE;
		return;
	}
	sink = SINK_BASELINE;
	serialize_dungeon();
	sink = SINK_NONE;
	base_crc = crc32(0L, base, base_len);
}

/* ------------------------------------------------------------------ */
/* Output buffer and compressor */

static z_stream zs;
static unsigned char *zout = NULL;
static size_t zout_len = 0, zout_cap = 0;
static unsigned char obuf[4096];
static size_t obuf_len = 0;
static int deflate_ok = 0;

static void zout_reserve(size_t extra)
{
	if (zout_len + extra > zout_cap) {
		size_t cap = zout_cap ? zout_cap : 65536;
		unsigned char *p;
		while (cap < zout_len + extra) cap *= 2;
		p = realloc(zout, cap);
		if (p == NULL) { deflate_ok = 0; return; }
		zout = p;
		zout_cap = cap;
	}
}

static void deflate_chunk(int flush)
{
	if (!deflate_ok) return;
	zs.next_in = obuf;
	zs.avail_in = obuf_len;
	do {
		zout_reserve(16384);
		if (!deflate_ok) return;
		zs.next_out = zout + zout_len;
		zs.avail_out = zout_cap - zout_len;
		if (deflate(&zs, flush) == Z_STREAM_ERROR) { deflate_ok = 0; return; }
		zout_len = zout_cap - zs.avail_out;
	} while (zs.avail_out == 0 || (flush == Z_FINISH && zs.avail_in > 0));
	obuf_len = 0;
}

static void out_byte(unsigned char b)
{
	obuf[obuf_len++] = b;
	if (obuf_len == sizeof(obuf)) deflate_chunk(Z_NO_FLUSH);
}

static void out_varint(unsigned long v)
{
	while (v >= 0x80) {
		out_byte((unsigned char)(v | 0x80));
		v >>= 7;
	}
	out_byte((unsigned char)v);
}

static void out_svarint(long v)
{
	out_varint(v < 0 ? ((unsigned long)(-(v + 1)) << 1) | 1 : (unsigned long)v << 1);
}

/* ------------------------------------------------------------------ */
/* Delta encoder: matches the stream being saved against the baseline as it
 * is written, without keeping a copy of it. */

static unsigned int *index_tab = NULL;    /* block number + 1, by hash */
static unsigned char *lit = NULL;
static size_t lit_len = 0, lit_cap = 0;
static int in_copy = 0;
static size_t copy_start = 0, copy_len = 0;
static size_t prev_end = 0;               /* baseline position after the last copy */
static size_t enc_len = 0;
static unsigned long enc_crc = 0;
static size_t enc_lits = 0, enc_ops = 0;
static size_t lit_hist[64];          /* literal bytes by 64 KB of stream, for the log */

static unsigned int block_hash(const unsigned char *p)
{
	unsigned int a, b, c, d, h;
	memcpy(&a, p, 4); memcpy(&b, p + 4, 4); memcpy(&c, p + 8, 4); memcpy(&d, p + 12, 4);
	h = a * 0x9E3779B1u ^ b * 0x85EBCA77u ^ c * 0xC2B2AE3Du ^ d * 0x27D4EB2Fu;
	h ^= h >> 15;
	return h & ((1u << HASH_BITS) - 1);
}

static void emit_op(void)
{
	size_t i;
	out_varint(lit_len);
	for (i = 0; i < lit_len; i++) out_byte(lit[i]);
	enc_lits += lit_len;
	enc_ops++;
	{
		size_t at = (enc_len - lit_len) >> 16;
		lit_hist[at < 63 ? at : 63] += lit_len;
	}
	out_svarint((long)copy_start - (long)(prev_end + lit_len));
	out_varint(copy_len);
	prev_end = copy_start + copy_len;
	lit_len = 0;
	copy_len = 0;
	in_copy = 0;
}

static void start_copy(size_t off)
{
	copy_start = off;
	copy_len = BLOCK;
	lit_len -= BLOCK;
	/* Literals just before the block may match the baseline too. */
	while (lit_len > 0 && copy_start > 0 && base[copy_start - 1] == lit[lit_len - 1]) {
		copy_start--;
		copy_len++;
		lit_len--;
	}
	in_copy = 1;
}

static void try_match(void)
{
	const unsigned char *t = lit + lit_len - BLOCK;
	size_t e = prev_end + lit_len - BLOCK;   /* where an in-place run would continue */
	unsigned int b;

	if (e + BLOCK <= base_len && memcmp(base + e, t, BLOCK) == 0) {
		start_copy(e);
		return;
	}
	b = index_tab[block_hash(t)];
	if (b != 0) {
		size_t off = (size_t)(b - 1) * BLOCK;
		if (memcmp(base + off, t, BLOCK) == 0) start_copy(off);
	}
}

static void encode_byte(unsigned char c)
{
	enc_len++;
	enc_crc = crc32(enc_crc, &c, 1);
	if (in_copy) {
		if (copy_start + copy_len < base_len && base[copy_start + copy_len] == c) {
			copy_len++;
			return;
		}
		emit_op();
	}
	if (lit_len == lit_cap) {
		size_t cap = lit_cap ? lit_cap * 2 : 4096;
		unsigned char *p = realloc(lit, cap);
		if (p == NULL) { deflate_ok = 0; return; }
		lit = p;
		lit_cap = cap;
	}
	lit[lit_len++] = c;
	if (lit_len >= BLOCK) try_match();
}

void sd_putc(unsigned char c)
{
	switch (sink) {
		case SINK_COUNT:    base_len++; break;
		case SINK_BASELINE: if (base_fill < base_len) base[base_fill++] = c; break;
		case SINK_ENCODE:   encode_byte(c); break;
	}
}

void sd_open_write(void)
{
	size_t i, nblocks = base_len / BLOCK;

	in_copy = 0;
	lit_len = copy_len = copy_start = prev_end = 0;
	enc_len = 0;
	enc_crc = crc32(0L, Z_NULL, 0);
	enc_lits = enc_ops = 0;
	memset(lit_hist, 0, sizeof(lit_hist));
	zout_len = 0;
	obuf_len = 0;

	memset(&zs, 0, sizeof(zs));
	deflate_ok = deflateInit(&zs, 9) == Z_OK;
	index_tab = calloc((size_t)1 << HASH_BITS, sizeof(unsigned int));
	if (index_tab == NULL) deflate_ok = 0;
	if (deflate_ok) {
		/* Later blocks win, which is as good as any for matching. */
		for (i = 0; i < nblocks; i++) index_tab[block_hash(base + i * BLOCK)] = (unsigned int)i + 1;
	}
	sink = SINK_ENCODE;
}

static void put32(unsigned char *p, unsigned long v)
{
	p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; p[2] = (v >> 16) & 0xFF; p[3] = (v >> 24) & 0xFF;
}

static unsigned long get32(const unsigned char *p)
{
	return p[0] | (p[1] << 8) | ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

int sd_close_write(const char *name)
{
	unsigned char *file;
	int ret = -1;

	sink = SINK_NONE;
	if (in_copy || lit_len > 0) {
		if (!in_copy) { copy_start = prev_end + lit_len; copy_len = 0; }
		emit_op();
	}
	deflate_chunk(Z_FINISH);
	deflateEnd(&zs);
	free(index_tab);
	index_tab = NULL;
	free(lit);
	lit = NULL;
	lit_cap = 0;

	{
		int i;
		fprintf(stderr, "save: seed %u, %lu bytes, %lu literal in %lu ops, %lu compressed; literals by 64K:",
		        seed, (unsigned long)enc_len, (unsigned long)enc_lits, (unsigned long)enc_ops, (unsigned long)zout_len);
		for (i = 0; i < 64; i++) if (lit_hist[i]) fprintf(stderr, " %d:%lu", i, (unsigned long)lit_hist[i]);
		fprintf(stderr, "\n");
	}
	if (deflate_ok && base != NULL) {
		file = malloc(HEADER_LEN + zout_len);
		if (file != NULL) {
			memcpy(file, "MRSD", 4);
			file[4] = legacy_checkpoints ? 1 : SD_VERSION; file[5] = file[6] = file[7] = 0;
			put32(file + 8, seed);
			put32(file + 12, base_len);
			put32(file + 16, base_crc);
			put32(file + 20, enc_len);
			put32(file + 24, enc_crc);
			put32(file + 28, zout_len);
			memcpy(file + HEADER_LEN, zout, zout_len);
			ret = port_save_store(name, file, HEADER_LEN + zout_len);
			free(file);
		}
	}
	if (ret != 0) fprintf(stderr, "The game could not be saved.\n");
	free(zout);
	zout = NULL;
	zout_cap = zout_len = 0;
	return ret;
}

/* ------------------------------------------------------------------ */
/* Decoder */

static unsigned char *file_data = NULL;
static z_stream zi;
static unsigned char ibuf[4096];
static size_t ibuf_pos = 0, ibuf_len = 0;
static int phase;                 /* 0: op start, 1: literals, 2: copy params, 3: copy */
static size_t lit_rem, cpos, copy_rem;
static size_t dec_len, dec_total;
static unsigned long dec_crc, want_crc;

static int in_byte(void)
{
	if (ibuf_pos == ibuf_len) {
		int r;
		zi.next_out = ibuf;
		zi.avail_out = sizeof(ibuf);
		r = inflate(&zi, Z_NO_FLUSH);
		if (r != Z_OK && r != Z_STREAM_END) {
			fprintf(stderr, "load: inflate error %d\n", r);
			return -1;
		}
		ibuf_len = sizeof(ibuf) - zi.avail_out;
		ibuf_pos = 0;
		if (ibuf_len == 0) return -1;
	}
	return ibuf[ibuf_pos++];
}

static long in_varint(void)
{
	unsigned long v = 0;
	int shift = 0, b;
	do {
		b = in_byte();
		if (b < 0) return -1;
		v |= (unsigned long)(b & 0x7F) << shift;
		shift += 7;
	} while (b & 0x80);
	return (long)v;
}

int sd_exists(const char *name)
{
	return port_save_exists(name);
}

/* Regenerates the dungeon the save was made in, keeps it as the baseline,
 * and clears it again: the game's load functions then rebuild the saved
 * state from the reconstructed stream. */
static int regenerate(unsigned int s)
{
	seed = s;
	game_load = 0;
	srand(seed);
	RandomGenerateMap();
	InitEnemies();
	sd_capture_baseline();
	DestroyDungeon();
	DestroyThings();
	return base != NULL;
}

static int start_decoding(unsigned long comp_len)
{
	memset(&zi, 0, sizeof(zi));
	if (inflateInit(&zi) != Z_OK) return -1;
	zi.next_in = file_data + HEADER_LEN;
	zi.avail_in = comp_len;
	ibuf_pos = ibuf_len = 0;
	phase = 0;
	prev_end = 0;
	dec_len = 0;
	dec_crc = crc32(0L, Z_NULL, 0);
	return 0;
}

int sd_open_read(const char *name)
{
	size_t len;
	unsigned long want_base_len, want_base_crc, comp_len;

	file_data = port_save_load(name, &len);
	if (file_data == NULL) return -1;
	if (len < HEADER_LEN || memcmp(file_data, "MRSD", 4) != 0 || file_data[4] < 1 || file_data[4] > SD_VERSION) {
		fprintf(stderr, "%s is not a saved game this version can read.\n", name);
		goto fail;
	}
	want_base_len = get32(file_data + 12);
	want_base_crc = get32(file_data + 16);
	dec_total = get32(file_data + 20);
	want_crc = get32(file_data + 24);
	comp_len = get32(file_data + 28);
	if (HEADER_LEN + comp_len > len) {
		fprintf(stderr, "%s is damaged.\n", name);
		goto fail;
	}
	fprintf(stderr, "load: seed %lu, regenerating the dungeon\n", get32(file_data + 8));
	legacy_checkpoints = file_data[4] == 1;   /* kept while this game is played */
	if (!regenerate(get32(file_data + 8))) goto fail;
	fprintf(stderr, "load: baseline %lu bytes, CRC %s\n", (unsigned long)base_len,
	        base_crc == want_base_crc ? "matches" : "differs");
	if (base_len != want_base_len || base_crc != want_base_crc) {
		fprintf(stderr, "%s was saved by a different version of the game.\n", name);
		goto fail;
	}

	/* Decode the whole save once, checking its length and CRC, before the
	 * game builds anything from it: a damaged save is refused here rather
	 * than read as garbage.  Then start again for the real read. */
	if (start_decoding(comp_len) != 0) goto fail;
	{
		size_t i;
		for (i = 0; i < dec_total; i++)
			if (sd_getc() < 0) break;
		inflateEnd(&zi);
		if (i < dec_total || dec_crc != want_crc) {
			fprintf(stderr, "%s is damaged (%lu of %lu bytes read back).\n", name,
			        (unsigned long)i, (unsigned long)dec_total);
			goto fail;
		}
	}
	if (start_decoding(comp_len) != 0) goto fail;
	return 0;

fail:
	free(file_data);
	file_data = NULL;
	return -1;
}

int sd_getc(void)
{
	unsigned char c;
	long v;

	if (file_data == NULL || dec_len >= dec_total) return -1;
	for (;;) {
		switch (phase) {
			case 0:
				v = in_varint();
				if (v < 0) return -1;
				lit_rem = (size_t)v;
				cpos = prev_end + lit_rem;   /* copy origin before the offset */
				phase = 1;
				break;
			case 1:
				if (lit_rem > 0) {
					v = in_byte();
					if (v < 0) return -1;
					lit_rem--;
					c = (unsigned char)v;
					goto out;
				}
				phase = 2;
				break;
			case 2:
				v = in_varint();
				if (v < 0) return -1;
				cpos += (v & 1) ? -((v >> 1) + 1) : (v >> 1);
				v = in_varint();
				if (v < 0) return -1;
				copy_rem = (size_t)v;
				prev_end = cpos + copy_rem;
				phase = 3;
				break;
			case 3:
				if (copy_rem > 0) {
					if (cpos >= base_len) {
						fprintf(stderr, "load: copy outside the baseline at %lu\n", (unsigned long)cpos);
						return -1;
					}
					c = base[cpos++];
					copy_rem--;
					goto out;
				}
				phase = 0;
				break;
		}
	}
out:
	dec_len++;
	dec_crc = crc32(dec_crc, &c, 1);
	return c;
}

void sd_close_read(void)
{
	if (file_data == NULL) return;
	if (dec_len != dec_total || dec_crc != want_crc)
		fprintf(stderr, "Warning: the saved game did not read back exactly (%lu of %lu bytes).\n",
		        (unsigned long)dec_len, (unsigned long)dec_total);
	else
		fprintf(stderr, "load: %lu bytes read back exactly\n", (unsigned long)dec_len);
	inflateEnd(&zi);
	free(file_data);
	file_data = NULL;
}

#endif /* MERITOUS_COMPACT_SAVE */
