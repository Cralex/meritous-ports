/* n64.h - shared between the N64 prototype's backend files. */
#ifndef MERITOUS_N64_H
#define MERITOUS_N64_H

#include <stdint.h>

extern int n64_test_mode;

void n64_video_init(void);
void n64_hw_verify(int on);

/* Where the time goes, in CPU ticks, for the test command 'p'. */
extern uint64_t n64_ticks_video, n64_ticks_mix, n64_ticks_delay;

/* Sound (n64_audio.c): mixes the buffers that have played, but no more
 * than fit in the time given (in CPU ticks), going by how long one took
 * last time. */
void n64_audio_pump_within(uint64_t ticks);

/* For the test command 'a'. */
extern unsigned long n64_audio_underruns;
extern int n64_audio_peak;

#endif
