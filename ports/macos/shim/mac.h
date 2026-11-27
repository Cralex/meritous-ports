/* mac.h - declarations shared between the classic Mac OS backend files. */
#ifndef MERITOUS_MAC_H
#define MERITOUS_MAC_H

/* mac_sys.c */
void mac_sys_start(void);       /* log file, keyboard state, exit hooks */
void mac_shutdown(void);        /* restores the screen and sound; safe to call twice */
void mac_poll_os(void);         /* lets the system run; handles Command-Q */
extern int mac_test_mode;       /* a test script is running */

/* mac_video.c */
void mac_video_shutdown(void);

/* mac_audio.c */
void mac_audio_shutdown(void);
extern unsigned long mac_audio_underruns;   /* for the 'a' test command */
extern int mac_audio_peak;
extern unsigned long mac_audio_max_gap;
unsigned long mac_audio_sent(void);
unsigned long mac_audio_finished(void);

#endif
