/* Movement without hands (TrimUI): two modulators a voice, and what they can move.
 *
 * A modulator is a shape at a rate: a wave, random values (stepped, drifting, or eight that loop), or the loudness of
 * a drum (FOLLOW: the kick's on another's LEVEL, turned round, ducks it). It moves one thing of its voice:
 *   TUNE (the hat's PITCH), INDEX, LEVEL and SEND go on moving as the sound rings;
 *   everything else is taken as it stands when a hit is struck, the choices (ALGO, SAMPLE, the waveforms) too.
 * The beat's rates sit on the song's place, so a pattern plays the same each time and stays with a follower's clock.
 * Taken by the audio thread; no state here. All 0 is none. */
#pragma once
#include <stdint.h>

#define NMOVE 2 /* modulators a voice */
enum { SH_SINE, SH_TRIANGLE, SH_RISE, SH_FALL, SH_SQUARE, SH_RANDOM, SH_DRIFT, SH_PATTERN, SH_FOLLOW, /* + the voice */
       NSHAPE = SH_FOLLOW + 5 };
enum { TG_NONE, TG_LEVEL, TG_PAN, TG_SEND, TG_MORPH, TG_PARAM }; /* TG_PARAM + the voice's param */
#define NRATE 20
#define NRATE_BEAT 13 /* the first ones, in steps; the rest are in Hz */

typedef struct {
    uint8_t shape, rate, target, seed;
    int8_t depth; /* % of the target's range, -100..100 */
    uint8_t off; /* the voice's switch, in its first one: 1 nothing of MOTION is heard on it, all of it kept */
    uint8_t spare[2];
} Mover;

const char *move_shape_name(int shape);
void move_rate_name(const Mover *m, char *s, int n);
/* a shape, -1..1, after so many cycles (FOLLOW: 0) */
float move_shape(const Mover *m, double cycles);
/* cycles gone, at a place in the song (in steps) or, for a rate in Hz, at so many seconds */
double move_cycles(const Mover *m, double steps, double seconds);
int move_stepped(const Mover *m);        /* its values are held, not glided through */
float move_release(const Mover *m);      /* FOLLOW: seconds to let go */
