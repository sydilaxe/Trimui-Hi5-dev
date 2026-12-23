/* The PLAY page's picture and its small game (TrimUI): five sections side by side, one for each drum, in the order of the
 * thumbs, each over its own button. A section is a few lines of light that carry its drum's waveform. At rest it lies low,
 * a wave; played, it stands up into a shape, and never quite becomes either. Which shape is up to the timbre it wears. What
 * is done to the drum is seen on its section and nowhere else. Few things, slow, no flashing.
 *
 * A drum played in time grows, and full, it opens: a level up, and it takes on a timbre (timb_name) that is yours from then
 * on. The same one again is a rank stronger, three at most. Nothing is ever lost.
 *
 * Only the game and the picture: ui.c has the buttons and the sound. */
#pragma once
#include "engine.h"

typedef struct {
    int level;
    float grow[NV];   /* 0..1, full: it opens */
    double last[NV];  /* when it grew last, in steps */
    int rank[NTIMB];  /* the timbres: 0 not found yet */
    int on[NV];       /* what each drum wears, from 1; 0 nothing */
    int plain;        /* the timbres off for now */
} Form;
extern Form form;

void form_new(int level);            /* the level, nothing found */
int form_play(int v, double now, float much); /* played at now (steps): 1 if it opened */
int form_found(void);
int form_worn(int v);                /* live.worn for a drum */
/* t in steps; flash, rows as ui.c has them; tex[v] the textures on each drum (TX_* bits), held a bit a drum, open[v] how
 * long it has been held, 0..1 */
void form_draw(double t, const float flash[NV], const float rows[NV][NROW], const uint32_t col[NV], const int tex[NV], int held,
               const float open[NV]);
#define FORM_X(v) (320 + ((v) - 2) * 120) /* the middle of a drum's section */
/* a current from one place to another, drawn with a drum's sound: a button into what it changes */
void form_wire(float x0, float y0, float x1, float y1, int v, uint32_t c, float light);
#define FORM_Y 306                        /* where they stand */
