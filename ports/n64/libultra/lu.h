/*
 * lu.h - shared between the libultra build's own files (lu_*.c), which
 * include libultra's headers.
 */
#ifndef MERITOUS_LU_H
#define MERITOUS_LU_H

#include <ultra64.h>

/* libultra's internal functions for interrupts off and back. */
u32 __osDisableInt(void);
void __osRestoreInt(u32 mask);

/* Thread priorities.  The idle thread starts the others and then runs
 * only when nothing else can; the game runs below the AI's thread, which
 * the AI's interrupt wakes. */
#define LU_PRI_IDLE  1
#define LU_PRI_GAME  10
#define LU_PRI_AUDIO 20

/* Starts a thread with newlib's small-data pointer ($gp) set: newlib
 * reaches _impure_ptr through it, and libultra starts threads with 0. */
void lu_start_thread(OSThread *t, OSId id, void (*entry)(void *), void *stack_top, OSPri pri);

/* Waits for a message without blocking the audio: the sound is mixed
 * while waiting. */
void lu_wait(OSMesgQueue *q);

/* Sets where the heap ends (below the framebuffers), before any malloc. */
void lu_video_early(void);

#endif
