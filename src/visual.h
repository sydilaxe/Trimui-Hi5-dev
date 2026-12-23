/* The sound on the screen (TrimUI), after RadioScan's PLAY page: each voice's waveform round its rings, a glitch's
 * petals, and the mix's spectrum behind them. It only reads what engine_tap_read gives: nothing here is heard. */
#pragma once
#include <stdint.h>

#define VIS_MIX 5 /* the tap after the voices: the mix (NV) */

void vis_update(void);     /* once a frame, before drawing */
float vis_at(int tap, float u); /* its waveform at u (0..1, round again), about -1..1 */
float vis_level(int tap);  /* how loud it is against its own recent peak, 0..1; 0 in silence */
/* a tap's waveform round a circle, swinging out and in from base by up to swing; a still circle in silence */
void vis_ring(int tap, float cx, float cy, float base, float swing, uint32_t col, float t);
/* the same along a line, in the box x, y, w, h */
void vis_scope(int tap, int x, int y, int w, int h, uint32_t col);
/* a closed shape of petals between r0 and r1: amount 0 is a circle at r0 */
void vis_petals(float cx, float cy, float r0, float r1, int petals, float amount, float spin, uint32_t col);
/* the mix's spectrum, mirrored round the middle of y0..y1, over bg */
void vis_spectrum(int y0, int y1, uint32_t bg);
