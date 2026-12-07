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
//   With MERITOUS_COMPACT_BASELINE (the N64, which hasn't room for 2 MB),
//   the baseline is kept compressed instead, in pieces of BASE_CHUNK bytes
//   compressed separately, so that any part of it can be read back; only
//   every BASE_STRIDE-th block of it is indexed for matching.  The saves
//   are the same.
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
void LoadingScreen(int part, float progress);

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

static unsigned int block_hash(const unsigned char *p);

#ifndef MERITOUS_COMPACT_BASELINE

#define BASE_AT(o)        base[o]
#define BASE_CMP(o, p, n) memcmp(base + (o), (p), (n))
#define HAVE_BASE()       (base != NULL)

#else

/* The baseline, compressed: piece i holds bytes i * BASE_CHUNK onwards. */
#define BASE_CHUNK    16384
#define BASE_STRIDE   128               /* bytes between the blocks indexed */
#define ZHASH_BITS    14
static unsigned char **zpiece = NULL;
static unsigned short *zpiece_len = NULL;
static size_t zpieces = 0, zpieces_cap = 0;
static int zbase_ok = 0;
static unsigned char zraw[BASE_CHUNK];  /* the piece being made */
static size_t zraw_len = 0;
static z_stream zc;

/* Index of the blocks at every BASE_STRIDE bytes: the block's offset /
 * BASE_STRIDE + 1 in the low 16 bits and a check on its contents in the high ones, so that
 * a near miss doesn't cost decompressing a piece.  Kept with the baseline. */
static unsigned int *zindex = NULL;

/* Pieces decompressed, for reading the baseline back. */
static unsigned char zcache[2][BASE_CHUNK];
static long zcache_id[2] = { -1, -1 };
static int zcache_next = 0;

/* The piece last read, for reading on through it quickly. */
static const unsigned char *zcur = NULL;
static size_t zcur_start = 0, zcur_len = 0;

#define HAVE_BASE()       (zbase_ok)

static unsigned int block_tag(const unsigned char *p)
{
	unsigned int a, d, h;
	memcpy(&a, p, 4); memcpy(&d, p + 12, 4);
	h = (a ^ 0x5BD1E995u) * 0x2C1B3C6Du + d * 0x297A2D39u;
	h ^= h >> 13;
	return h & 0xFFFF;
}

static void zbase_free(void)
{
	size_t i;
	for (i = 0; i < zpieces; i++) free(zpiece[i]);
	free(zpiece);
	free(zpiece_len);
	zpiece = NULL;
	zpiece_len = NULL;
	zpieces = zpieces_cap = 0;
	zbase_ok = 0;
	zcache_id[0] = zcache_id[1] = -1;
	zcur_len = 0;
}

/* Compresses the piece in zraw and indexes its blocks. */
static void zbase_flush(void)
{
	static unsigned char out[BASE_CHUNK + BASE_CHUNK / 8 + 64];
	size_t i, start = zpieces * BASE_CHUNK;
	unsigned char *p;

	if (!zbase_ok || zraw_len == 0) return;
	base_crc = crc32(base_crc, zraw, zraw_len);
	for (i = 0; i + BLOCK <= zraw_len; i += BASE_STRIDE) {
		size_t n = (start + i) / BASE_STRIDE + 1;
		if (n > 0xFFFF) { zbase_ok = 0; return; }
		zindex[block_hash(zraw + i) & ((1u << ZHASH_BITS) - 1)] = block_tag(zraw + i) << 16 | (unsigned int)n;
	}
	if (deflateReset(&zc) != Z_OK) { zbase_ok = 0; return; }
	zc.next_in = zraw;
	zc.avail_in = zraw_len;
	zc.next_out = out;
	zc.avail_out = sizeof(out);
	if (deflate(&zc, Z_FINISH) != Z_STREAM_END) { zbase_ok = 0; return; }
	if (zpieces == zpieces_cap) {
		size_t cap = zpieces_cap ? zpieces_cap * 2 : 64;
		unsigned char **np = realloc(zpiece, cap * sizeof(*np));
		unsigned short *nl;
		if (np == NULL) { zbase_ok = 0; return; }
		zpiece = np;
		nl = realloc(zpiece_len, cap * sizeof(*nl));
		if (nl == NULL) { zbase_ok = 0; return; }
		zpiece_len = nl;
		zpieces_cap = cap;
	}
	p = malloc(sizeof(out) - zc.avail_out);
	if (p == NULL) { zbase_ok = 0; return; }
	memcpy(p, out, sizeof(out) - zc.avail_out);
	zpiece[zpieces] = p;
	zpiece_len[zpieces] = (unsigned short)(sizeof(out) - zc.avail_out);
	zpieces++;
	zraw_len = 0;
	/* The loading screen's last part; a dungeon serializes to about 2.1 MB. */
	if (zpieces % 4 == 0) LoadingScreen(3, (float)(zpieces * BASE_CHUNK) / 2150000.0f > 1.0f ? 1.0f : (float)(zpieces * BASE_CHUNK) / 2150000.0f);
}

static void zbase_putc(unsigned char c)
{
	base_len++;
	zraw[zraw_len++] = c;
	if (zraw_len == BASE_CHUNK) zbase_flush();
}

/* The piece holding byte o of the baseline, decompressed. */
static const unsigned char *zbase_piece(size_t o)
{
	long id = (long)(o / BASE_CHUNK);
	int slot;
	z_stream zd;

	if (zcache_id[0] == id) return zcache[0];
	if (zcache_id[1] == id) return zcache[1];
	slot = zcache_next;
	zcache_next ^= 1;
	zcache_id[slot] = -1;
	zcur_len = 0;                     /* it may have been this slot */
	memset(&zd, 0, sizeof(zd));
	if (inflateInit2(&zd, 14) != Z_OK) return NULL;
	zd.next_in = zpiece[id];
	zd.avail_in = zpiece_len[id];
	zd.next_out = zcache[slot];
	zd.avail_out = BASE_CHUNK;
	if (inflate(&zd, Z_FINISH) != Z_STREAM_END) { inflateEnd(&zd); return NULL; }
	inflateEnd(&zd);
	zcache_id[slot] = id;
	return zcache[slot];
}

static unsigned char base_at_slow(size_t o)
{
	const unsigned char *p = zbase_piece(o);
	if (p == NULL) { zcur_len = 0; return 0; }
	zcur = p;
	zcur_start = o - o % BASE_CHUNK;
	zcur_len = base_len - zcur_start < BASE_CHUNK ? base_len - zcur_start : BASE_CHUNK;
	return p[o % BASE_CHUNK];
}

/* Byte o of the baseline (o < base_len); 0 if a piece won't decompress,
 * which the save's CRC then catches. */
static inline unsigned char BASE_AT(size_t o)
{
	if (o - zcur_start < zcur_len) return zcur[o - zcur_start];
	return base_at_slow(o);
}

static int BASE_CMP(size_t o, const unsigned char *t, size_t n)
{
	size_t i;
	for (i = 0; i < n; i++)
		if (BASE_AT(o + i) != t[i]) return 1;
	return 0;
}

#endif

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
#ifdef MERITOUS_COMPACT_BASELINE
/* One pass, compressing the baseline a piece at a time, quickly (level 1:
 * the map, most of it, compresses well anyway).  The compressor needs about
 * 130 KB while it runs (14-bit window, the pieces being 16 KB). */
void sd_capture_baseline(void)
{
	zbase_free();
	base_len = 0;
	base_crc = crc32(0L, Z_NULL, 0);
	zraw_len = 0;
	if (zindex == NULL) zindex = malloc(sizeof(*zindex) << ZHASH_BITS);
	memset(&zc, 0, sizeof(zc));
	zbase_ok = zindex != NULL && deflateInit2(&zc, 1, Z_DEFLATED, 14, 7, Z_DEFAULT_STRATEGY) == Z_OK;
	if (!zbase_ok) {
		fprintf(stderr, "Not enough memory to keep the dungeon for saving.\n");
		return;
	}
	memset(zindex, 0, sizeof(*zindex) << ZHASH_BITS);
	sink = SINK_BASELINE;
	serialize_dungeon();
	sink = SINK_NONE;
	zbase_flush();
	deflateEnd(&zc);
	if (!zbase_ok) {
		fprintf(stderr, "Not enough memory to keep the dungeon for saving.\n");
		zbase_free();
		return;
	}
	{
		size_t i, z = 0;
		for (i = 0; i < zpieces; i++) z += zpiece_len[i];
		fprintf(stderr, "baseline: %lu bytes, kept in %lu (%lu pieces); at %lu ms\n",
		        (unsigned long)base_len, (unsigned long)z, (unsigned long)zpieces, (unsigned long)SDL_GetTicks());
	}
}
#else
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
#endif

/* Frees the new dungeon kept for saving (before the ending, which needs
 * the memory and can't be saved).  A new game or a load keeps it again. */
void sd_forget_baseline(void)
{
#ifdef MERITOUS_COMPACT_BASELINE
	zbase_free();
	free(zindex);
	zindex = NULL;
#else
	free(base);
	base = NULL;
	base_len = base_fill = 0;
#endif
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
static Uint32 sd_t0;                      /* when the save or load started, for the log */
static unsigned long enc_crc = 0;
static size_t enc_lits = 0, enc_ops = 0;
static size_t lit_hist[64];          /* literal bytes by 64 KB of stream, for the log */

/* CRCs are taken over CRC_BATCH bytes at a time: zlib's crc32() costs
 * nearly as much for one byte as for many. */
#define CRC_BATCH 256
static unsigned char crc_buf[CRC_BATCH];
static size_t crc_n = 0;

static void crc_flush(unsigned long *crc)
{
	if (crc_n > 0) *crc = crc32(*crc, crc_buf, crc_n);
	crc_n = 0;
}

static inline void crc_add(unsigned long *crc, unsigned char c)
{
	crc_buf[crc_n++] = c;
	if (crc_n == CRC_BATCH) crc_flush(crc);
}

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
	while (lit_len > 0 && copy_start > 0 && BASE_AT(copy_start - 1) == lit[lit_len - 1]) {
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

	if (e + BLOCK <= base_len && BASE_CMP(e, t, BLOCK) == 0) {
		start_copy(e);
		return;
	}
#ifdef MERITOUS_COMPACT_BASELINE
	b = zindex[block_hash(t) & ((1u << ZHASH_BITS) - 1)];
	if (b != 0 && (b >> 16) == block_tag(t)) {
		size_t off = (size_t)((b & 0xFFFF) - 1) * BASE_STRIDE;
		if (BASE_CMP(off, t, BLOCK) == 0) start_copy(off);
	}
#else
	b = index_tab[block_hash(t)];
	if (b != 0) {
		size_t off = (size_t)(b - 1) * BLOCK;
		if (memcmp(base + off, t, BLOCK) == 0) start_copy(off);
	}
#endif
}

static void encode_byte(unsigned char c)
{
	enc_len++;
	if (in_copy) {
		if (copy_start + copy_len < base_len && BASE_AT(copy_start + copy_len) == c) {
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

/* The bytes being saved are gathered ENC_BUF at a time, so that their CRC
 * is taken at once and a run copied from the baseline is followed in a
 * tight loop: one call per byte cost more than the rest of the work on
 * slow machines. */
#define ENC_BUF 4096
static unsigned char enc_buf[ENC_BUF];
static size_t enc_buf_n = 0;

static void encode_flush(void)
{
	size_t i = 0, n = enc_buf_n;

	enc_crc = crc32(enc_crc, enc_buf, n);
	while (i < n) {
		if (in_copy) {
			size_t at = copy_start + copy_len, from = i;
			while (i < n && at < base_len && BASE_AT(at) == enc_buf[i]) { at++; i++; }
			copy_len += i - from;
			enc_len += i - from;
			if (i == n) break;
		}
		encode_byte(enc_buf[i++]);
	}
	enc_buf_n = 0;
}

void sd_putc(unsigned char c)
{
	switch (sink) {
		case SINK_COUNT:    base_len++; break;
#ifdef MERITOUS_COMPACT_BASELINE
		case SINK_BASELINE: zbase_putc(c); break;
#else
		case SINK_BASELINE: if (base_fill < base_len) base[base_fill++] = c; break;
#endif
		case SINK_ENCODE:
			enc_buf[enc_buf_n++] = c;
			if (enc_buf_n == ENC_BUF) encode_flush();
			break;
	}
}

void sd_open_write(void)
{
	size_t i, nblocks = base_len / BLOCK;

	sd_t0 = SDL_GetTicks();
	in_copy = 0;
	lit_len = copy_len = copy_start = prev_end = 0;
	enc_len = 0;
	enc_crc = crc32(0L, Z_NULL, 0);
	enc_buf_n = 0;
	enc_lits = enc_ops = 0;
	memset(lit_hist, 0, sizeof(lit_hist));
	zout_len = 0;
	obuf_len = 0;

	memset(&zs, 0, sizeof(zs));
#ifdef MERITOUS_COMPACT_BASELINE
	/* The baseline's index is kept with it.  A smaller compressor (64 KB
	 * window and hash) than the other ports'; its output reads the same. */
	(void)i; (void)nblocks;
	deflate_ok = HAVE_BASE() && deflateInit2(&zs, 9, Z_DEFLATED, 15, 7, Z_DEFAULT_STRATEGY) == Z_OK;
#else
	deflate_ok = deflateInit(&zs, 9) == Z_OK;
	index_tab = calloc((size_t)1 << HASH_BITS, sizeof(unsigned int));
	if (index_tab == NULL) deflate_ok = 0;
	if (deflate_ok) {
		/* Later blocks win, which is as good as any for matching. */
		for (i = 0; i < nblocks; i++) index_tab[block_hash(base + i * BLOCK)] = (unsigned int)i + 1;
	}
#endif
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

	encode_flush();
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
		fprintf(stderr, "save: %lu ms; seed %u, %lu bytes, %lu literal in %lu ops, %lu compressed; literals by 64K:",
		        (unsigned long)(SDL_GetTicks() - sd_t0), seed, (unsigned long)enc_len, (unsigned long)enc_lits, (unsigned long)enc_ops, (unsigned long)zout_len);
		for (i = 0; i < 64; i++) if (lit_hist[i]) fprintf(stderr, " %d:%lu", i, (unsigned long)lit_hist[i]);
		fprintf(stderr, "\n");
	}
	if (deflate_ok && HAVE_BASE()) {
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
	return HAVE_BASE();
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
	crc_n = 0;
	return 0;
}

/* The CRC of n bytes of the baseline from o, added to crc. */
static unsigned long base_crc_range(unsigned long crc, size_t o, size_t n)
{
#ifdef MERITOUS_COMPACT_BASELINE
	while (n > 0) {
		const unsigned char *p = zbase_piece(o);
		size_t at = o % BASE_CHUNK, k = BASE_CHUNK - at < n ? BASE_CHUNK - at : n;
		if (p == NULL) return crc ^ 1;  /* fails the check */
		crc = crc32(crc, p + at, k);
		o += k;
		n -= k;
	}
	zcur_len = 0;
	return crc;
#else
	return crc32(crc, base + o, n);
#endif
}

/* Decodes the save without keeping it, a copy at a time, for its CRC
 * (dec_crc); returns how many bytes it held.  It reads as sd_getc does,
 * stopping after dec_total bytes. */
static size_t check_save(void)
{
	size_t got = 0, n;
	long v;

	while (got < dec_total) {
		v = in_varint();
		if (v < 0) break;
		lit_rem = (size_t)v;
		cpos = prev_end + lit_rem;
		while (lit_rem > 0 && got < dec_total) {
			v = in_byte();
			if (v < 0) { crc_flush(&dec_crc); return got; }
			crc_add(&dec_crc, (unsigned char)v);
			lit_rem--;
			got++;
		}
		crc_flush(&dec_crc);
		if (got == dec_total || lit_rem > 0) break;
		v = in_varint();
		if (v < 0) break;
		cpos += (v & 1) ? -((v >> 1) + 1) : (v >> 1);
		v = in_varint();
		if (v < 0) break;
		copy_rem = (size_t)v;
		prev_end = cpos + copy_rem;
		n = copy_rem < dec_total - got ? copy_rem : dec_total - got;
		if (cpos > base_len || n > base_len - cpos) {
			fprintf(stderr, "load: copy outside the baseline at %lu\n", (unsigned long)cpos);
			break;
		}
		dec_crc = base_crc_range(dec_crc, cpos, n);
		got += n;
	}
	crc_flush(&dec_crc);
	return got;
}

int sd_open_read(const char *name)
{
	size_t len;
	unsigned long want_base_len, want_base_crc, comp_len;

	sd_t0 = SDL_GetTicks();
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
	fprintf(stderr, "load: %lu ms; baseline %lu bytes, CRC %s\n", (unsigned long)(SDL_GetTicks() - sd_t0), (unsigned long)base_len,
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
		size_t i = check_save();
		inflateEnd(&zi);
		if (i < dec_total || dec_crc != want_crc) {
			fprintf(stderr, "%s is damaged (%lu of %lu bytes read back).\n", name,
			        (unsigned long)i, (unsigned long)dec_total);
			goto fail;
		}
	}
	fprintf(stderr, "load: %lu ms; the save decodes and matches its CRC\n", (unsigned long)(SDL_GetTicks() - sd_t0));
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

#ifdef MERITOUS_COMPACT_BASELINE
	/* The usual case: on through a copy, in the piece last read. */
	if (phase == 3 && copy_rem > 0 && dec_len < dec_total && cpos - zcur_start < zcur_len) {
		c = zcur[cpos - zcur_start];
		cpos++;
		copy_rem--;
		goto out;
	}
#endif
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
					c = BASE_AT(cpos);
					cpos++;
					copy_rem--;
					goto out;
				}
				phase = 0;
				break;
		}
	}
out:
	dec_len++;
	crc_add(&dec_crc, c);
	return c;
}

void sd_close_read(void)
{
	if (file_data == NULL) return;
	crc_flush(&dec_crc);
	if (dec_len != dec_total || dec_crc != want_crc)
		fprintf(stderr, "Warning: the saved game did not read back exactly (%lu of %lu bytes).\n",
		        (unsigned long)dec_len, (unsigned long)dec_total);
	else
		fprintf(stderr, "load: %lu ms; %lu bytes read back exactly\n", (unsigned long)(SDL_GetTicks() - sd_t0), (unsigned long)dec_len);
	inflateEnd(&zi);
	free(file_data);
	file_data = NULL;
}

#endif /* MERITOUS_COMPACT_SAVE */
