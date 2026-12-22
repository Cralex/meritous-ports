/*
 * lu_dragon.c - the libdragon functions n64_audio.c and n64_save.c use
 * (lu_dragon.h), on libultra.
 *
 * The cartridge bus is used only by the game's own thread, which drives
 * the PI's registers itself; there is no PI manager.
 */
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#include "lu.h"
#include "lu_dragon.h"

/* ------------------------------------------------------------------ */
/* Time */

/* The counter is 32 bits and wraps every 92 seconds; the high part
 * counts the wraps, as long as it's read more often than that (the game
 * reads it many times a frame). */
uint64_t get_ticks(void)
{
	static uint32_t last, high;
	u32 mask = __osDisableInt();
	uint32_t now = osGetCount();
	uint64_t t;
	if (now < last) high++;
	last = now;
	t = (uint64_t)high << 32 | now;
	__osRestoreInt(mask);
	return t;
}

/* ------------------------------------------------------------------ */
/* Interrupts */

static int int_depth = 0;
static u32 int_mask;

void disable_interrupts(void)
{
	u32 m = __osDisableInt();
	if (int_depth++ == 0) int_mask = m;
}

void enable_interrupts(void)
{
	if (int_depth > 0 && --int_depth == 0) __osRestoreInt(int_mask);
}

/* ------------------------------------------------------------------ */
/* Uncached memory: a block from the heap, dropped from the cache and
 * used through KSEG1. */

void *malloc_uncached(size_t size)
{
	void *p;
	size = (size + 15) & ~(size_t)15;
	p = memalign(16, size);
	if (p == NULL) return NULL;
	osWritebackDCache(p, size);
	osInvalDCache(p, size);
	return (void *)K0_TO_K1(p);
}

void free_uncached(void *p)
{
	if (p != NULL) free((void *)K1_TO_K0(p));
}

/* ------------------------------------------------------------------ */
/* The AI's interrupt, passed on to a thread of its own. */

static void (*ai_handler)(void);
static int ai_on = 0;
static OSMesgQueue ai_queue;
static OSMesg ai_msg[4];
static OSThread ai_thread;
static u64 ai_stack[1024];

static void ai_thread_main(void *arg)
{
	(void)arg;
	for (;;) {
		u32 mask;
		osRecvMesg(&ai_queue, NULL, OS_MESG_BLOCK);
		mask = __osDisableInt();
		if (ai_on && ai_handler != NULL) ai_handler();
		__osRestoreInt(mask);
	}
}

void register_AI_handler(void (*fn)(void)) { ai_handler = fn; }

void unregister_AI_handler(void (*fn)(void))
{
	if (ai_handler == fn) ai_handler = NULL;
}

void set_AI_interrupt(int on) { ai_on = on; }

tv_type_t get_tv_type(void)
{
	return osTvType == OS_TV_PAL ? TV_PAL : osTvType == OS_TV_MPAL ? TV_MPAL : TV_NTSC;
}

/* ------------------------------------------------------------------ */
/* The cache */

void data_cache_hit_writeback(volatile const void *p, unsigned long len)
{
	osWritebackDCache((void *)p, len);
}

void data_cache_hit_invalidate(volatile void *p, unsigned long len)
{
	osInvalDCache((void *)p, len);
}

void data_cache_hit_writeback_invalidate(volatile void *p, unsigned long len)
{
	osWritebackDCache((void *)p, len);
	osInvalDCache((void *)p, len);
}

/* ------------------------------------------------------------------ */
/* The cartridge bus, driven through the PI's registers.  (libultra's
 * __osPiRaw functions add the ROM's base to every address, which would
 * turn the SRAM's 0x08000000 into a ROM address.) */

#define PI_REG(n) (*(volatile u32 *)PHYS_TO_K1(PI_BASE_REG + 4 * (n)))   /* RAM, cart, RAM->cart, cart->RAM, status */

void dma_wait(void)
{
	while (PI_REG(4) & (PI_STATUS_DMA_BUSY | PI_STATUS_IO_BUSY)) { }
}

void dma_read_raw_async(void *ram, unsigned long pi_address, unsigned long len)
{
	dma_wait();
	PI_REG(0) = osVirtualToPhysical(ram);
	PI_REG(1) = pi_address & 0x1FFFFFFF;
	PI_REG(3) = len - 1;
}

void dma_write_raw_async(const void *ram, unsigned long pi_address, unsigned long len)
{
	dma_wait();
	PI_REG(0) = osVirtualToPhysical((void *)ram);
	PI_REG(1) = pi_address & 0x1FFFFFFF;
	PI_REG(2) = len - 1;
}

uint32_t io_read(uint32_t pi_address)
{
	dma_wait();
	return *(volatile u32 *)PHYS_TO_K1(pi_address & 0x1FFFFFFF);
}

void io_write(uint32_t pi_address, uint32_t value)
{
	dma_wait();
	*(volatile u32 *)PHYS_TO_K1(pi_address & 0x1FFFFFFF) = value;
}

void lu_dragon_init(void)
{
	osCreateMesgQueue(&ai_queue, ai_msg, 4);
	osSetEventMesg(OS_EVENT_AI, &ai_queue, NULL);
	lu_start_thread(&ai_thread, 4, ai_thread_main, ai_stack + 1024, LU_PRI_AUDIO);
}
