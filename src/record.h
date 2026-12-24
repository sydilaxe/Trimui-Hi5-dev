/* RECORD (TrimUI): the mix as it is heard, to rec/HI5_nnn.wav, 16 bits stereo.
 *
 * The audio thread puts its frames in a ring (no locks, no waiting); a thread of the recorder's own writes them, and keeps
 * the file's lengths right as it goes, so one cut short by the battery still plays. It begins on a bar line, to the
 * sample, and goes on through STOP, for the tails, until it is told to end. */
#pragma once
#include <stdint.h>

enum { REC_OFF, REC_ARMED, REC_ON, REC_ENDING };
int rec_state(void);
int rec_seconds(void);
/* waits for the next bar line (or for the song to start). 0: it can't, errno says why */
int rec_start(const char *dir);
void rec_stop(void);
/* from the UI's thread, now and then. 1: one has just ended, and what came of it is in msg */
int rec_poll(char *msg, int n);
void rec_close(void); /* at quit: ends one, and waits for its file */
/* from the audio thread: frames of the mix, the song's place after them in steps, and the steps a frame (0 stopped) */
void rec_push(const int16_t *pcm, int frames, int rate, double pos, double per_frame);
