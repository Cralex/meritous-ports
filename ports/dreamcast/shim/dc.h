/* dc.h - declarations shared between the Dreamcast backend files. */
#ifndef MERITOUS_DC_H
#define MERITOUS_DC_H

#include <stdint.h>

/* dc_sys.c */
const char *dc_cable_name(void);

/* dc_video.c */
void dc_video_shutdown(void);
extern uint64_t dc_convert_us, dc_wait_us;

/* dc_audio.c */
extern uint64_t dc_mix_us;

#endif
