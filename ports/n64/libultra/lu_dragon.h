/*
 * lu_dragon.h - the few libdragon functions that n64_audio.c and
 * n64_save.c use, for the libultra build (lu_dragon.c).  Declared here
 * with plain C types, so that those files don't need libultra's headers.
 */
#ifndef MERITOUS_LU_DRAGON_H
#define MERITOUS_LU_DRAGON_H

#include <stddef.h>
#include <stdint.h>

/* The CPU's counter, which runs at half the CPU's clock (46.875 MHz),
 * kept as 64 bits. */
uint64_t get_ticks(void);
#define TICKS_PER_SECOND  46875000ULL
#define TICKS_TO_MS(t)    ((uint64_t)(t) / 46875)
#define TICKS_TO_US(t)    ((uint64_t)(t) * 8 / 375)
#define TICKS_FROM_MS(ms) ((uint64_t)(ms) * 46875)
#define get_ticks_ms()    ((uint32_t)TICKS_TO_MS(get_ticks()))

/* Interrupts off and on again; nested calls are counted. */
void disable_interrupts(void);
void enable_interrupts(void);

/* Memory the CPU reads and writes past its cache. */
void *malloc_uncached(size_t size);
void free_uncached(void *p);
#define PhysicalAddr(a) ((uint32_t)(uintptr_t)(a) & 0x1FFFFFFFu)

/* The AI's interrupt: the handler runs on a thread of its own, with
 * interrupts off, each time the AI interrupts. */
void register_AI_handler(void (*fn)(void));
void unregister_AI_handler(void (*fn)(void));
void set_AI_interrupt(int on);

typedef enum { TV_PAL = 0, TV_NTSC = 1, TV_MPAL = 2 } tv_type_t;
tv_type_t get_tv_type(void);

void data_cache_hit_writeback(volatile const void *p, unsigned long len);
void data_cache_hit_invalidate(volatile void *p, unsigned long len);
void data_cache_hit_writeback_invalidate(volatile void *p, unsigned long len);

/* DMA on the cartridge bus (PI), started by the CPU itself; dma_wait()
 * waits for it to finish. */
void dma_read_raw_async(void *ram, unsigned long pi_address, unsigned long len);
void dma_write_raw_async(const void *ram, unsigned long pi_address, unsigned long len);
void dma_wait(void);
uint32_t io_read(uint32_t pi_address);
void io_write(uint32_t pi_address, uint32_t value);

/* Set up by lu_sys.c's start-up. */
void lu_dragon_init(void);

#endif
