/* HI5's channels in and out with brickio's process_mc (TrimUI addition, brickio 0.7.2).
 *
 * MULTICHANNEL off (the default): the input is the pair chosen in the audio pop-up (IN CH), mono into both
 * sides, and the mix goes to the pair chosen there (OUT CH), exactly as brickio did it for .process before.
 * MULTICHANNEL on: out 1-2 the mix; 3-7 SUB, KICK, SNARE, PERC and HAT, each mono; 8 the reverb's return (or,
 * in MONO + CLOCK, the clock pulses, the mix then staying stereo). A voice or the reverb on its own output
 * stays in the mix too, or leaves it (SENT ONES IN MIX). Each FM voice takes its own modulator (Song.in_src):
 * off, an input's mono channel 1-8 or pair 1-2 ... 7-8, or another voice.
 *
 * MULTICHANNEL and SENT ONES IN MIX are the setup's, not the song's: routing.txt (mcr_load / mcr_save). The
 * routing is a small table built on the main thread (mcr_build) and handed to the audio thread through two
 * slots and an atomic index (mcr_publish / mcr_acquire): no lock, no tearing. The audio thread reads in_ch /
 * out_ch each callback: a lane past out_ch is dropped (and its sound stays in the mix), an input past in_ch is
 * silence. Nothing in the callback allocates, locks, logs or touches a file. */
#pragma once

#define MCR_NV 5       /* the voices: SUB, KICK, SNARE, PERC, HAT (engine.h's order) */
#define MCR_NFM 4      /* the FM voices, the ones that take a modulator (the hat is a sampler) */
#define MCR_NLANE 6    /* the lanes after the mix: the five voices, then the reverb (or the clock): out 3-8 */
#define MCR_MAXCH 8    /* the layouts' most channels each way */
#define MCR_MAXFR 4096 /* brickio's most frames a callback */

/* Song.in_src: 0 off; 1-8 an input's mono channel; 9-12 its pairs 1-2, 3-4, 5-6, 7-8; 13-16 another voice
 * (SUB, KICK, SNARE, PERC: engine.h's INSRC_VOICE) */
enum { MCR_SRC_OFF = 0, MCR_SRC_MONO1 = 1, MCR_SRC_PAIR1 = 9, MCR_SRC_VOICE1 = 13, MCR_NSRC = 17 };

/* the setup's settings (routing.txt), main thread; mcr_dirty set when a row changes them */
typedef struct {
    int multichannel; /* 0: the pop-up's pairs, as before */
    int leave_mix;    /* a voice (or the reverb) on its own output leaves the mix (0: it stays in it too) */
} McSettings;
extern McSettings mcr_set;
extern int mcr_dirty;
int mcr_load(const char *path); /* 0 if there's no file (the defaults stay) */
int mcr_save(const char *path);

typedef struct {
    int multichannel, leave_mix;
    int in_pair, out_pair;          /* off: the pop-up's pairs, counted from 0 (as UaStatus) */
    int in_a[MCR_NV], in_b[MCR_NV]; /* on: each voice's input channels from 0 (a == b mono), -1 none */
} McRoute;

/* the table for these settings (main thread) */
void mcr_build(McRoute *r, const McSettings *s, const int in_src[MCR_NV], int in_pair, int out_pair);
/* hands r to the audio thread; 0 if it is still reading the slot that would be written (try again next
 * frame). Main thread only */
int mcr_publish(const McRoute *r);
/* the table now, at the start of each callback (audio thread only) */
const McRoute *mcr_acquire(void);

/* the input: off, the chosen pair into stereo (stereo[2 * frames], as brickio did: a pair the interface
 * hasn't, the first instead; mono into both); on, each FM voice's mono input into vin[v] (MCR_MAXFR each), or
 * vin_on[v] 0 for a voice with none (off, another voice, or past in_ch). A pair whose second channel is past
 * in_ch reads its first alone. NaNs read as 0 */
void mcr_inputs(const McRoute *r, const float *in, int in_ch, int frames, float *stereo, float *const vin[MCR_NV],
                int vin_on[MCR_NV]);
/* the lanes (bit l: lane l, out 3 + l) the interface has, and of those the ones out of the mix */
unsigned mcr_lanes_here(const McRoute *r, int out_ch);
unsigned mcr_leave(const McRoute *r, int out_ch);
/* the output: mix (stereo) to the pair (off) or to 1-2 (on), mono when out_ch is 1; on, lanes (MCR_NLANE a
 * frame, interleaved, or NULL) to 3-8, each only where out_ch has it. out is out_ch interleaved, zeroed */
void mcr_outputs(const McRoute *r, const float *mix, const float *lanes, float *out, int out_ch, int frames);

/* the source's name ("OFF", "IN 3", "IN 5-6", "KICK"), and whether it is there with in_ch input channels */
const char *mcr_src_name(int src);
int mcr_src_present(int src, int in_ch);
