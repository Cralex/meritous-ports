/* dos.h - declarations shared between the DOS backend files. */
#ifndef MERITOUS_DOS_H
#define MERITOUS_DOS_H

/* dos_sys.c */
void dos_sys_start(void);      /* keyboard handler, exit hooks, log file */
void dos_shutdown(void);       /* restores the machine; safe to call twice */

/* dos_video.c */
void dos_video_shutdown(void);

/* dos_sb.c (testing) */
#include <time.h>
extern unsigned long dos_audio_underruns;
extern uclock_t dos_audio_max_gap;

#endif
