/* nds_port.h - shared between the DSi prototype's backend files. */
#ifndef MERITOUS_NDS_H
#define MERITOUS_NDS_H

#include <nds/ndstypes.h>

#define NDS_MIX_RATE 22050

extern int nds_test_mode;
extern u64 nds_sleep_us;

u64  nds_usec(void);
void nds_video_init(void);
void nds_stats_log(void);
void nds_notice_frame(void);

#endif
