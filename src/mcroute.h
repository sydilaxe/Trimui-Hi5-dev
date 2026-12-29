/* HI5's channels in and out with brickio's process_mc, on brickio's routing page (TrimUI addition).
 *
 * The outputs are brickio's routing page (lib/brickio/uaroute.h, the same page in every app): six lanes, SUB,
 * KICK, SNARE, PERC, HAT and REVERB (the reverb's return; in MONO + CLOCK, the clock pulses, the mix then
 * staying stereo), each with its OUT (the main mix only, a pair or one channel) and, on an output of its own,
 * IN MAIN MIX (whether it stays in the mix too). Presets: MIX ONLY (the mix on the pop-up's OUT CH, as before),
 * STEMS (3-8 each lane mono, in the mix too), STEMS ONLY (the same, out of the mix), TWO OUTS (SUB and KICK in the
 * mix, the rest on 3-4 and out of it: two stereo interfaces, brickio's OUTPUT 2) and FOUR OUTS
 * (the same with SNARE on 3-4, PERC and HAT on 5-6 and the reverb on 7-8: four of them). The routing is the
 * setup's, kept in routing.txt (uar_save); the first one, "multichannel=" / "leave_mix=", is read into it once.
 *
 * The inputs stay the song's: with every lane in the main mix (MIX ONLY), the pop-up's IN CH pair into the
 * FM voices as before (INPUT TO, MODULATES, DEPTH); with any lane on an output of its own, each FM voice takes its own
 * modulator (Song.in_src): off, an input's mono channel 1-8 or pair 1-2 ... 7-8, or another voice. That is what
 * MULTICHANNEL on did.
 *
 * The routing goes to the audio thread through brickio's UarBox (uar_follow: a 10 ms dip around a change); the
 * voices' inputs and the pop-up's pairs through two slots and an atomic index (mcr_publish / mcr_acquire): no
 * lock, no tearing. Each callback makes the plan for the interface of the moment (uar_resolve): a lane past
 * out_ch stays in the mix, an input past in_ch is silence. Nothing in the callback allocates, locks, logs or
 * touches a file. */
#pragma once

#include "uaroute.h"

#define MCR_NV 5       /* the voices: SUB, KICK, SNARE, PERC, HAT (engine.h's order) */
#define MCR_NFM 4      /* the FM voices, the ones that take a modulator (the hat is a sampler) */
#define MCR_NLANE 6    /* the page's lanes: the five voices, then the reverb (or the clock) */
#define MCR_LANE_VERB 5
#define MCR_MAXCH 8    /* the most channels each way */
#define MCR_MAXFR 4096 /* brickio's most frames a callback */

/* Song.in_src: 0 off; 1-8 an input's mono channel; 9-12 its pairs 1-2, 3-4, 5-6, 7-8; 13-16 another voice
 * (SUB, KICK, SNARE, PERC: engine.h's INSRC_VOICE) */
enum { MCR_SRC_OFF = 0, MCR_SRC_MONO1 = 1, MCR_SRC_PAIR1 = 9, MCR_SRC_VOICE1 = 13, MCR_NSRC = 17 };

/* the page (main thread): its lanes and presets, and the routing it edits. The app sets mcr_page.channels and
 * mcr_page.changed (publish with mcr_routing_publish, save with mcr_save) */
enum { MCR_P_MIX, MCR_P_STEMS, MCR_P_STEMS_ONLY, MCR_P_TWO_OUTS, MCR_P_FOUR_OUTS, MCR_PRESETS };
extern const UarLaneInfo mcr_lane_info[MCR_NLANE];
extern const UarPreset mcr_preset[MCR_PRESETS];
extern UarRouting mcr_routing;
extern UarPage mcr_page;
extern UarBox mcr_box;
void mcr_default(UarRouting *r); /* MIX ONLY */
/* routing.txt: brickio's, or the first one ("multichannel=1", "leave_mix=1") read into a preset. 0 if there's
 * no file (MIX ONLY) */
int mcr_load(const char *path);
int mcr_save(const char *path);
/* the routing to the audio thread (main thread) */
void mcr_routing_publish(void);
/* any lane on an output of its own: the FM voices take their own modulators (main thread) */
int mcr_per_voice(const UarRouting *r);

/* the voices' inputs and the pop-up's pairs, for the audio thread */
typedef struct {
    int per_voice;                  /* each FM voice its own modulator (mcr_per_voice) */
    int in_pair, out_pair;          /* the pop-up's pairs, counted from 0 (as UaStatus) */
    int in_a[MCR_NV], in_b[MCR_NV]; /* per voice: each voice's input channels from 0 (a == b mono), -1 none */
} McRoute;
void mcr_build(McRoute *r, int per_voice, const int in_src[MCR_NV], int in_pair, int out_pair);
/* hands r to the audio thread; 0 if it is still reading the slot that would be written (try again next
 * frame). Main thread only */
int mcr_publish(const McRoute *r);
/* the table now, at the start of each callback (audio thread only) */
const McRoute *mcr_acquire(void);

/* per voice: each FM voice's mono input into vin[v] (MCR_MAXFR each), or vin_on[v] 0 for a voice with none
 * (off, another voice, or past in_ch). A pair whose second channel is past in_ch reads its first alone. NaNs
 * read as 0 */
void mcr_inputs(const McRoute *r, const float *in, int in_ch, int frames, float *const vin[MCR_NV], int vin_on[MCR_NV]);
/* the main input (the pop-up's IN CH pair, as brickio did for .process: one the interface hasn't, 1-2; mono into
 * both sides) as stereo; 0 when there's none. NaNs read as 0 */
int mcr_main_input(const UarPlan *p, const float *in, int in_ch, int frames, float *stereo);
/* the lanes (bit l) on an output of their own here, and of those the ones out of the mix */
unsigned mcr_own(const UarPlan *p);
unsigned mcr_leave(const UarPlan *p);
/* the output: mix (stereo) on the main pair (mono when out_ch is 1); lanes (MCR_NLANE a frame, interleaved, or
 * NULL) each on its own output, mono. out is out_ch interleaved, zeroed */
void mcr_outputs(const UarPlan *p, const float *mix, const float *lanes, float *out, int out_ch, int frames);

/* the source's name ("OFF", "IN 3", "IN 5-6", "KICK"), and whether it is there with in_ch input channels */
const char *mcr_src_name(int src);
int mcr_src_present(int src, int in_ch);
