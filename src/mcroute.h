/* HI5's channels in and out with brickio's process_mc (TrimUI addition, brickio 0.7.2).
 *
 * MULTICHANNEL off (the default): the input is the pair chosen in the audio pop-up (IN CH), mono into both
 * sides, and the mix goes to the pair chosen there (OUT CH), exactly as brickio did it for .process before.
 * MULTICHANNEL on: out 1-2 the mix, 3-7 SUB, KICK, SNARE, PERC and HAT, each mono (each stays in the mix
 * too); each FM voice takes its own input (Song.in_src): off, a mono channel 1-8 or a pair 1-2 ... 7-8.
 *
 * The routing is a small table built on the main thread (mcr_build) and handed to the audio thread
 * through two slots and an atomic index (mcr_publish / mcr_acquire): no lock, no tearing. The audio
 * thread reads in_ch / out_ch each callback: a lane past out_ch is dropped (its voice is in the mix), an
 * input past in_ch is silence. Nothing in the callback allocates, locks, logs or touches a file. */
#pragma once

#define MCR_NV 5      /* the voices: SUB, KICK, SNARE, PERC, HAT (engine.h's order) */
#define MCR_NFM 4     /* the FM voices, the ones that take an input (the hat is a sampler) */
#define MCR_MAXCH 8   /* the layouts' most channels each way */
#define MCR_MAXFR 4096 /* brickio's most frames a callback */

/* Song.in_src: 0 off; 1-8 the mono channel; 9-12 the pairs 1-2, 3-4, 5-6, 7-8 */
enum { MCR_SRC_OFF = 0, MCR_SRC_MONO1 = 1, MCR_SRC_PAIR1 = 9, MCR_NSRC = 13 };

typedef struct {
    int multichannel;
    int in_pair, out_pair;      /* off: the pop-up's pairs, counted from 0 (as UaStatus) */
    int in_a[MCR_NV], in_b[MCR_NV]; /* on: each voice's input channels from 0 (a == b mono), -1 none */
} McRoute;

/* the table for these settings (main thread) */
void mcr_build(McRoute *r, int multichannel, const int in_src[MCR_NV], int in_pair, int out_pair);
/* hands r to the audio thread; 0 if it is still reading the slot that would be written (try again next
 * frame). Main thread only */
int mcr_publish(const McRoute *r);
/* the table now, at the start of each callback (audio thread only) */
const McRoute *mcr_acquire(void);

/* the input: off, the chosen pair into stereo (stereo[2 * frames], silence past in_ch as brickio did: the
 * first pair instead, mono into both); on, each FM voice's mono signal into vin[v] (MCR_MAXFR each), or
 * vin_on[v] 0 for a voice with none (off, or past in_ch). A pair whose second channel is past in_ch reads
 * its first alone. NaNs read as 0 */
void mcr_inputs(const McRoute *r, const float *in, int in_ch, int frames, float *stereo, float *const vin[MCR_NV],
                int vin_on[MCR_NV]);
/* the output: mix (stereo) to the pair (off) or to 1-2 (on), mono when out_ch is 1; on, lanes (MCR_NV a
 * frame, interleaved, or NULL) to 3-7, each only where out_ch has it. out is out_ch interleaved, zeroed */
void mcr_outputs(const McRoute *r, const float *mix, const float *lanes, float *out, int out_ch, int frames);

/* the source's name ("OFF", "IN 3", "IN 5-6"), and whether it is on an interface with in_ch channels */
const char *mcr_src_name(int src);
int mcr_src_present(int src, int in_ch);
