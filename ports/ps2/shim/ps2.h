/* ps2.h - declarations shared between the PS2 backend files. */
#ifndef MERITOUS_PS2_H
#define MERITOUS_PS2_H

/* ps2_sys.c */
extern int ps2_test_mode;           /* a test script is running */

/* ps2_video.c */
void ps2_video_shutdown(void);

/* ps2_audio.c */
extern unsigned long ps2_audio_underruns;
extern int ps2_audio_peak;

#endif
