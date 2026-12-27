/* PLAY's flower out of a sketchbook (sketch.c), in place of form.c's lotus */
#pragma once
#include "engine.h"

int sketch_load(const char *path); /* the pieces it is made of (sketch.art); 0: not there or not whole */
int sketch_ready(void);
/* over the flower's part of the page, which the caller has cleared. now: in 16ths; flash, col: each drum's; held: a bit a drum */
void sketch_draw(uint32_t *fb, double now, const float flash[NV], const uint32_t col[NV], int held, int blue);
void sketch_tip(int v, float *x, float *y); /* where a held drum's line comes in */
